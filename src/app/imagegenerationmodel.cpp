#include "imagegenerationmodel.h"

#include <gloriosus/ieventsource.h>
#include <gloriosus/logging.h>

#include <QBuffer>
#include <QFileInfo>
#include <QImageIOHandler>
#include <QImageWriter>
#include <QSaveFile>
#include <QtConcurrentRun>
#include <QCoroFuture>

#include <algorithm>

namespace gloriosus {

ImageGenerationModel::ImageGenerationModel(image_generation::Service &service, IEventSource &events)
    : service_(service)
{
    auto formats = QImageWriter::supportedImageFormats();
    std::sort(formats.begin(), formats.end());
    if (formats.removeOne("png"))
        formats.prepend("png");
    for (const auto &format : formats) {
        QBuffer buffer;
        buffer.open(QIODevice::WriteOnly);
        QImageWriter writer(&buffer, format);
        formats_.append(QVariantMap{{"key", QString::fromLatin1(format)},
            {"label", QString::fromLatin1(format.toUpper())},
            {"quality", writer.supportsOption(QImageIOHandler::Quality)}});
    }
    poll_.setInterval(100);
    connect(&poll_, &QTimer::timeout, this, &ImageGenerationModel::updateProgress);
    connect(&events, &IEventSource::eventReceived, this, [this](const BackendEvent &event) {
        if (std::holds_alternative<BackendEvent::InstalledPackagesChanged>(event.payload))
            refresh();
    });
}

void ImageGenerationModel::refresh()
{
    if (closing_)
        return;
    if (refreshing_) {
        refresh_pending_ = true;
        return;
    }
    refresh_task_ = loadModels();
}

QCoro::Task<void> ImageGenerationModel::loadModels()
{
    refreshing_ = true;
    do {
        refresh_pending_ = false;
        try {
            const auto models = co_await service_.models();
            if (closing_)
                break;
            QVariantList rows;
            for (const auto &model : models) {
                rows.append(QVariantMap{{"key", model.id.value.toString(QUuid::WithoutBraces)},
                    {"label", model.name}, {"error", model.unavailable}, {"width", model.defaults.width()},
                    {"height", model.defaults.height()}, {"minimum", model.minimum}, {"maximum", model.maximum},
                    {"step", model.alignment}, {"devices", model.devices}, {"device", model.default_device}});
            }
            if (rows != models_) {
                models_ = std::move(rows);
                emit modelsChanged();
            }
        } catch (const std::exception &) {
            error_ = tr("Could not read the installed image models.");
            emit changed();
        }
    } while (refresh_pending_ && !closing_);
    refreshing_ = false;
}

void ImageGenerationModel::start(const QString &model, const QString &prompt, int width, int height,
    const QString &device)
{
    if (closing_ || running_ || exporting_ || unloading_)
        return;
    job_ = generate({{QUuid(model)}, prompt, {width, height}, device});
}

QCoro::Task<void> ImageGenerationModel::generate(image_generation::Request request)
{
    stop_ = std::stop_source{};
    running_ = true;
    source_ = {};
    display({});
    error_.clear();
    status_ = tr("Loading model…");
    progress_ = -1;
    emit changed();
    poll_.start();
    image_generation::Result result;
    try {
        result = co_await service_.generate(std::move(request), stop_.get_token());
    } catch (const std::bad_alloc &) {
        result.error = tr("Image generation ran out of memory.");
    } catch (const std::exception &) {
        LFLOG_DEBUG << "Local image execution did not complete";
        result.error = tr("Could not complete the image generation job.");
    }
    poll_.stop();
    if (stop_.stop_requested())
        result = {.cancelled = true};
    running_ = false;
    progress_ = -1;
    error_ = std::move(result.error);
    source_ = std::move(result.image);
    display(source_);
    status_ = result.cancelled ? tr("Cancelled") : complete() ? tr("Complete") : QString{};
    emit changed();
}

void ImageGenerationModel::cancel()
{
    if (running_ && stop_.request_stop()) {
        status_ = tr("Stopping…");
        emit changed();
    }
}

void ImageGenerationModel::unload()
{
    if (!closing_ && !running_ && !exporting_ && !unloading_)
        job_ = unloadModel();
}

QCoro::Task<void> ImageGenerationModel::unloadModel()
{
    unloading_ = true;
    error_.clear();
    status_ = tr("Unloading model…");
    emit changed();
    try {
        co_await service_.unload();
        status_ = tr("Image model unloaded");
    } catch (const std::exception &) {
        error_ = tr("Could not unload the image model.");
    }
    unloading_ = false;
    emit changed();
}

void ImageGenerationModel::updateProgress()
{
    if (!running_ || stopping())
        return;
    const auto value = service_.progress();
    switch (value.stage) {
    case image_generation::Progress::Stage::Loading: status_ = tr("Loading model…"); break;
    case image_generation::Progress::Stage::Preparing: status_ = tr("Preparing…"); break;
    case image_generation::Progress::Stage::Sampling: status_ = tr("Sampling…"); break;
    case image_generation::Progress::Stage::Decoding: status_ = tr("Decoding…"); break;
    }
    progress_ = value.total > 0 ? std::clamp(double(value.completed) / double(value.total), 0.0, 1.0) : -1;
    if (!value.preview.isNull())
        display(value.preview);
    emit changed();
}

void ImageGenerationModel::display(QImage image)
{
    const QMutexLocker lock(&display_->mutex);
    if (!image.isNull() && image.cacheKey() == display_->image.cacheKey())
        return;
    display_->image = std::move(image);
    display_->id = QString::number(++revision_);
    image_url_ = display_->image.isNull() ? QUrl{} : QUrl(QStringLiteral("image://generated/") + display_->id);
}

QImage GeneratedImageBuffer::read(const QString &requested_id) const
{
    const QMutexLocker lock(&mutex);
    return id == requested_id ? image : QImage{};
}

bool ImageGenerationModel::validExportSize(int width, int height) const
{
    return width > 0 && height > 0 && width <= exportSideLimit() && height <= exportSideLimit() &&
        qint64(width) * height <= 32'000'000;
}

void ImageGenerationModel::exportImage(const QUrl &file, const QString &format, int width, int height, int quality)
{
    if (closing_ || running_ || exporting_ || unloading_ || !complete())
        return;
    const auto name = format.toLatin1();
    const auto path = file.toLocalFile();
    const auto suffix = QFileInfo(path).suffix().toLower();
    const bool matching = suffix == format ||
        ((format == u"jpeg" || format == u"jpg") && (suffix == u"jpeg" || suffix == u"jpg")) ||
        ((format == u"tiff" || format == u"tif") && (suffix == u"tiff" || suffix == u"tif"));
    if (!file.isLocalFile() || !QFileInfo(path).isAbsolute() ||
        !QImageWriter::supportedImageFormats().contains(name) ||
        !validExportSize(width, height) || quality < -1 || quality > 100) {
        error_ = tr("Choose a supported image format, valid dimensions and a local filename.");
    } else if (!matching) {
        error_ = tr("Use the .%1 filename extension for the selected format.").arg(format);
    } else {
        job_ = writeImage(std::move(path), name, {width, height}, quality);
        return;
    }
    emit changed();
}

QCoro::Task<void> ImageGenerationModel::writeImage(QString path, QByteArray format, QSize size, int quality)
{
    exporting_ = true;
    error_.clear();
    status_ = tr("Exporting…");
    emit changed();
    try {
        const auto future = QtConcurrent::run([source = source_, path, format, size, quality]() -> QString {
            const auto pixels = size == source.size() ? source :
                source.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            if (pixels.isNull())
                return tr("Could not allocate the resized image.");
            QSaveFile file(path);
            if (!file.open(QIODevice::WriteOnly))
                return tr("Could not open the export destination. %1").arg(file.errorString());
            QImageWriter writer(&file, format);
            if (quality >= 0 && writer.supportsOption(QImageIOHandler::Quality))
                writer.setQuality(quality);
            if (!writer.write(pixels))
                return tr("Could not encode the image. %1").arg(writer.errorString());
            if (!file.commit())
                return tr("Could not save the image. %1").arg(file.errorString());
            return {};
        });
        error_ = co_await future;
    } catch (const std::exception &) {
        error_ = tr("Could not allocate or save the exported image.");
    }
    status_ = error_.isEmpty() ? tr("Image exported") : QString{};
    exporting_ = false;
    emit changed();
}

QCoro::Task<void> ImageGenerationModel::shutdown()
{
    closing_ = true;
    cancel();
    if (job_)
        co_await *job_;
    if (refresh_task_)
        co_await *refresh_task_;
    co_await service_.unload();
}

} // namespace gloriosus
