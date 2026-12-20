#include "imagegenerationmodel.h"
#include "models/modelhubmodel.h"
#include "models/statusmessages.h"

#include <gloriosus/ieventsource.h>
#include <gloriosus/logging.h>

#include <QBuffer>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFileInfo>
#include <QImageIOHandler>
#include <QImageWriter>
#include <QSaveFile>
#include <QSettings>
#include <QtConcurrentRun>
#include <QCoroFuture>

#include <algorithm>

namespace gloriosus {

namespace {

QString format_key(QString key)
{
    key = key.toLower();
    if (key == u"jpg")
        return QStringLiteral("jpeg");
    if (key == u"tif")
        return QStringLiteral("tiff");
    return key;
}

QString markdown_text(const QString &text)
{
    QString escaped;
    for (const auto character : text.simplified()) {
        if (QStringView(u"\\`*_{}[]<>#|~&").contains(character))
            escaped += u'\\';
        escaped += character;
    }
    return escaped;
}

} // namespace

QVariantList ImageGenerationModel::models() const
{
    return model_names_ ? model_names_->namedChoices(models_) : models_;
}

void ImageGenerationModel::useModelDisplayNames(ModelHubModel &hub)
{
    model_names_ = &hub;
    connect(&hub, &ModelHubModel::displayNamesChanged, this, [this] {
        emit modelsChanged();
    });
}

ImageGenerationModel::ImageGenerationModel(image_generation::Service &service, IEventSource &events, QSettings &settings, QString projectRoot)
    : service_(service), project_root_(std::move(projectRoot)), settings_(settings)
{
    auto formats = QImageWriter::supportedImageFormats();
    std::sort(formats.begin(), formats.end());
    if (formats.removeOne("png"))
        formats.prepend("png");
    QStringList seen;
    for (const auto &format : formats) {
        const auto key = format_key(QString::fromLatin1(format));
        if (seen.contains(key))
            continue;
        seen.append(key);
        QBuffer buffer;
        buffer.open(QIODevice::WriteOnly);
        QImageWriter writer(&buffer, format);
        writable_formats_.append(QVariantMap{{"key", key}, {"label", key.toUpper()},
            {"encoder", format}, {"quality", writer.supportsOption(QImageIOHandler::Quality)}});
    }
    default_format_ = format_key(settings_.value("images/defaultFormat", "png").toString());
    setEnabledFormats(settings_.value("images/enabledFormats", QStringList{"png", "jpeg", "webp"}).toStringList());

    sizes_ = {QVariantMap{{"key", ""}, {"label", tr("Model default")}}};
    const auto preset = [this](const QString &key, const QString &name, int width, int height) {
        sizes_.append(QVariantMap{{"key", key}, {"label", tr("%1 · %2 × %3").arg(name).arg(width).arg(height)},
            {"width", width}, {"height", height}});
    };
    preset("avatar", tr("Avatar"), 256, 256);
    preset("small-square", tr("Small square"), 512, 512);
    preset("square", tr("Square"), 1024, 1024);
    preset("mobile-portrait", tr("Mobile portrait"), 576, 1024);
    preset("widescreen", tr("Widescreen"), 1024, 576);
    preset("wide-banner", tr("Wide banner"), 1152, 384);
    setDefaultSize(settings_.value("images/defaultSize").toString());
    setDefaultSteps(settings_.value("images/defaultSteps", 0).toInt());

    preset("720p", tr("720p landscape"), 1280, 720);
    preset("720p-portrait", tr("720p portrait"), 720, 1280);
    preset("full-hd", tr("Full HD landscape"), 1920, 1080);
    preset("full-hd-portrait", tr("Full HD portrait"), 1080, 1920);
    preset("uhd", tr("4K UHD landscape"), 3840, 2160);
    preset("uhd-portrait", tr("4K UHD portrait"), 2160, 3840);
    autosave_.setInterval(500);
    connect(&autosave_, &QTimer::timeout, this, [this] {
        if (closing_ || projectBusy())
            return;
        for (const auto &id : project_order_) {
            if (projects_.constFind(id)->dirty) {
                job_ = saveProject(id);
                return;
            }
        }
        autosave_.stop();
    });
    job_ = loadProjects();

    poll_.setInterval(100);
    connect(&poll_, &QTimer::timeout, this, &ImageGenerationModel::updateProgress);
    connect(&events, &IEventSource::eventReceived, this, [this](const BackendEvent &event) {
        if (std::holds_alternative<BackendEvent::InstalledPackagesChanged>(event.payload))
            refresh();
    });
}

QVariantList ImageGenerationModel::formats() const
{
    QVariantList result;
    for (const auto &entry : writable_formats_)
        if (enabled_formats_.contains(entry.toMap().value("key").toString()))
            result.append(entry);
    return result;
}

void ImageGenerationModel::setEnabledFormats(const QStringList &formats)
{
    QStringList keys;
    for (const auto &format : formats)
        keys.append(format_key(format));
    enabled_formats_.clear();
    for (const auto &entry : writable_formats_) {
        const auto key = entry.toMap().value("key").toString();
        if (keys.contains(key))
            enabled_formats_.append(key);
    }
    if (enabled_formats_.isEmpty() && !writable_formats_.isEmpty())
        enabled_formats_.append(writable_formats_.front().toMap().value("key").toString());
    if (!enabled_formats_.contains(default_format_))
        default_format_ = enabled_formats_.value(0);
    settings_.setValue("images/enabledFormats", enabled_formats_);
    settings_.setValue("images/defaultFormat", default_format_);
    emit preferencesChanged();
}

void ImageGenerationModel::setDefaultFormat(const QString &format)
{
    if (!enabled_formats_.contains(format) || format == default_format_)
        return;
    default_format_ = format;
    settings_.setValue("images/defaultFormat", default_format_);
    emit preferencesChanged();
}

void ImageGenerationModel::setDefaultSize(const QString &size)
{
    if (!std::ranges::any_of(sizes_, [&size](const auto &entry) { return entry.toMap().value("key").toString() == size; }))
        return;
    default_size_ = size;
    settings_.setValue("images/defaultSize", default_size_);
    emit preferencesChanged();
}

void ImageGenerationModel::setDefaultSteps(int steps)
{
    if (steps < 0 || steps > maxSteps())
        return;
    default_steps_ = steps;
    settings_.setValue("images/defaultSteps", default_steps_);
    emit preferencesChanged();
}

QVariantList ImageGenerationModel::projects() const
{
    QVariantList rows;
    for (const auto &id : project_order_) {
        const auto &project = projects_.constFind(id).value();
        rows.append(QVariantMap{{"key", id}, {"label", project.name}, {"saved", project.saved},
            {"icon", project.saved ? "image" : "private-chat"}});
    }
    return rows;
}

QVariantMap ImageGenerationModel::config() const
{
    const auto project = projects_.constFind(active_);
    return project == projects_.cend() ? QVariantMap{} : project->config;
}

QVariantList ImageGenerationModel::images() const
{
    QVariantList rows;
    const auto project = projects_.constFind(active_);
    if (project != projects_.cend())
        for (const auto &frame : project->frames)
            rows.append(QUrl(QStringLiteral("image://generated/thumb-") + frame.id));
    return rows;
}

int ImageGenerationModel::selectedImage() const
{
    const auto project = projects_.constFind(active_);
    return project == projects_.cend() ? -1 : project->selected;
}

bool ImageGenerationModel::privateProject() const
{
    const auto project = projects_.constFind(active_);
    return project == projects_.cend() || !project->saved;
}

QString ImageGenerationModel::imagePath(const QString &project, const QString &frame) const
{
    return QDir(project_root_).filePath(project + u'/' + frame + QStringLiteral(".png"));
}

void ImageGenerationModel::markDirty(Project &project)
{
    if (project.saved) {
        project.dirty = true;
        if (!closing_)
            autosave_.start();
    }
}

void ImageGenerationModel::createProject(bool saved)
{
    if (closing_ || projectBusy())
        return;
    auto name = tr("Unnamed");
    for (int suffix = 2; std::ranges::any_of(projects_, [&name](const auto &p) { return p.name == name; }); ++suffix)
        name = tr("Unnamed %1").arg(suffix);
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    auto &project = projects_[id];
    project.name = name;
    project.saved = saved;
    project.config = {{"size", default_size_}, {"steps", default_steps_}};
    project_order_.append(id);
    markDirty(project);
    selectProject(id);
}

void ImageGenerationModel::selectProject(const QString &id)
{
    if (closing_ || projectBusy() || !projects_.contains(id) || active_ == id)
        return;
    active_ = id;
    emit configChanged();
    status_.clear();
    error_.clear();
    updateThumbnails();
    showSelection();
    emit projectChanged();
}

void ImageGenerationModel::copyProject(const QString &id) const
{
    const auto project = projects_.constFind(id);
    if (closing_ || project == projects_.cend())
        return;

    const auto &config = project->config;
    const auto choices = models();
    const auto model_key = config.value("model").toString();
    const auto model = std::ranges::find_if(choices, [&](const QVariant &entry) {
        const auto row = entry.toMap();
        return model_key.isEmpty() ? row.value("error").toString().isEmpty() : row.value("key").toString() == model_key;
    });
    const auto model_info = model != choices.cend() ? model->toMap() : QVariantMap{};
    const auto model_name = model_info.value("label", model_key).toString();
    const auto size_key = config.value("size", default_size_).toString();
    auto size_choices = model_info.value("sizes").toList();
    if (size_choices.isEmpty())
        size_choices = sizes_;
    const auto size = std::ranges::find_if(size_choices, [&](const QVariant &entry) {
        return entry.toMap().value("key").toString() == size_key;
    });
    const auto size_name = size != size_choices.cend() ? size->toMap().value("label").toString() : size_key;
    auto device = config.value("device").toString();
    if (device.isEmpty())
        device = model_info.value("device").toString();
    const auto fixed_steps = model_info.value("fixedSteps").toBool();
    const auto default_steps = model_info.value("defaultSteps").toInt();
    const auto steps = config.value("steps", default_steps_).toInt();
    const auto step_text = fixed_steps ? tr("%1 (fixed)").arg(default_steps)
        : steps > 0 ? QString::number(steps)
        : default_steps > 0 ? tr("Auto (%1)").arg(default_steps) : tr("Auto");

    auto markdown = QStringLiteral("# ") + markdown_text(project->name) + QStringLiteral("\n\n");
    const auto field = [&](const QString &label, const QString &value) {
        markdown += QStringLiteral("- **%1:** %2\n").arg(label, markdown_text(value));
    };
    field(tr("Model"), model_name.isEmpty() ? tr("Not selected") : model_name);
    field(tr("Size"), size_name.isEmpty() ? tr("Model default") : size_name);
    field(tr("Device"), device.isEmpty() ? tr("Model default") : device);
    field(tr("Steps"), step_text);

    markdown += QStringLiteral("\n## ") + tr("Prompt") + QStringLiteral("\n\n");
    const auto prompt = config.value("prompt").toString();
    if (prompt.isEmpty()) {
        markdown += tr("No prompt set.") + u'\n';
    } else {
        for (const auto &line : prompt.split(u'\n'))
            markdown += QStringLiteral("    ") + line + u'\n';
    }
    QGuiApplication::clipboard()->setText(markdown);
    const auto status = showStatus(StatusMessages::Type::Success, tr("Image project copied to the clipboard."));
}

void ImageGenerationModel::saveCurrentProject()
{
    if (!closing_ && !projectBusy() && !privateProject()) {
        error_.clear();
        job_ = saveProject(active_);
    }
}

void ImageGenerationModel::renameProject(const QString &text)
{
    if (active_.isEmpty() || closing_)
        return;
    const auto name = text.trimmed().left(160);
    error_.clear();
    auto &project = projects_[active_];
    if (name.isEmpty() || (name != project.name && std::ranges::any_of(projects_,
            [&name](const auto &item) { return item.name == name; }))) {
        error_ = tr("Enter a unique image project name.");
    } else if (project.name != name) {
        project.name = name;
        markDirty(project);
    }
    emit projectChanged();
    emit changed();
}

void ImageGenerationModel::setConfig(const QString &key, const QVariant &value)
{
    if (closing_ || active_.isEmpty() || running_)
        return;
    static const QStringList keys{"model", "prompt", "size", "device", "steps"};
    if (!keys.contains(key))
        return;
    auto &project = projects_[active_];
    if (project.config.value(key) == value)
        return;
    project.config.insert(key, value);
    markDirty(project);
    emit configChanged();
}

void ImageGenerationModel::updateThumbnails()
{
    const QMutexLocker lock(&display_->mutex);
    display_->thumbnails.clear();
    display_->thumbnail_paths.clear();
    const auto project = projects_.constFind(active_);
    if (project == projects_.cend())
        return;
    for (const auto &frame : project->frames) {
        const auto key = QStringLiteral("thumb-") + frame.id;
        if (!frame.thumbnail.isNull())
            display_->thumbnails.insert(key, frame.thumbnail);
        else if (frame.pending.isNull())
            display_->thumbnail_paths.insert(key, imagePath(active_, frame.id));
    }
}

void ImageGenerationModel::selectImage(int index)
{
    if (projectBusy() || closing_ || active_.isEmpty())
        return;
    auto &project = projects_[active_];
    if (index < 0 || size_t(index) >= project.frames.size() || index == project.selected)
        return;
    project.selected = index;
    markDirty(project);
    error_.clear();
    showSelection();
    emit projectChanged();
}

void ImageGenerationModel::showSelection()
{
    const auto index = selectedImage();
    if (index >= 0) {
        const auto &frame = projects_.constFind(active_)->frames[size_t(index)];
        if (frame.pending.isNull()) {
            job_ = loadSelection(imagePath(active_, frame.id));
            return;
        }
        source_ = frame.pending;
    } else {
        source_ = {};
    }
    display(source_);
    emit changed();
}

QCoro::Task<void> ImageGenerationModel::loadSelection(QString path)
{
    project_io_ = true;
    source_ = {};
    display({});
    emit changed();
    try {
        const auto future = QtConcurrent::run([path] {
            QImageReader reader(path, "png");
            const auto size = reader.size();
            if (size.isEmpty() || size.width() > image_generation::max_image_side ||
                size.height() > image_generation::max_image_side ||
                qint64(size.width()) * size.height() > image_generation::max_image_pixels || QFileInfo(path).isSymLink())
                return QImage{};
            return reader.read();
        });
        source_ = co_await future;
    } catch (const std::exception &) {
        source_ = {};
    }
    if (source_.isNull())
        error_ = tr("Could not read the selected project image.");
    display(source_);
    project_io_ = false;
    emit changed();
}

QCoro::Task<void> ImageGenerationModel::loadProjects()
{
    project_io_ = true;
    emit changed();
    try {
        const auto future = QtConcurrent::run([root = project_root_] {
            std::vector<std::pair<QString, Project>> result;
            if (QFileInfo(root).isSymLink())
                return result;
            const QDir directory(root);
            for (const auto &id : directory.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
                if (QUuid(id).isNull())
                    continue;
                QFile manifest(directory.filePath(id + QStringLiteral("/project.json")));
                if (QFileInfo(manifest).isSymLink() || !manifest.open(QIODevice::ReadOnly) || manifest.size() > 2 * 1024 * 1024)
                    continue;
                const auto json = QJsonDocument::fromJson(manifest.readAll()).object();
                Project project;
                project.name = json.value("name").toString();
                if (json.value("version").toInt() != 1 || project.name.isEmpty())
                    continue;
                project.saved = true;
                project.config = json.value("config").toObject().toVariantMap();
                for (const auto &value : json.value("images").toArray()) {
                    const auto frame = value.toString();
                    if (!QUuid(frame).isNull())
                        project.frames.push_back({frame, {}});
                }
                project.selected = project.frames.empty() ? -1 :
                    std::clamp(json.value("selected").toInt(int(project.frames.size()) - 1), 0, int(project.frames.size()) - 1);
                result.emplace_back(id, std::move(project));
            }
            return result;
        });
        auto saved = co_await future;
        for (auto &[id, project] : saved) {
            projects_.insert(id, std::move(project));
            project_order_.append(id);
        }
    } catch (const std::exception &) {
        error_ = tr("Could not read the saved image projects.");
    }
    project_io_ = false;
    if (!closing_ && project_order_.isEmpty()) {
        createProject(false);
    } else if (!closing_) {
        active_ = project_order_.front();
        emit configChanged();
        updateThumbnails();
        emit projectChanged();
        const auto &project = projects_.constFind(active_).value();
        if (project.selected >= 0)
            co_await loadSelection(imagePath(active_, project.frames[size_t(project.selected)].id));
    }
    emit changed();
}

QCoro::Task<void> ImageGenerationModel::saveProject(QString id)
{
    auto &project = projects_[id];
    auto snapshot = project;
    project.dirty = false;
    project_io_ = true;
    emit changed();
    bool success = false;
    try {
        const auto future = QtConcurrent::run([root = project_root_, id, snapshot = std::move(snapshot)] {
            const auto location = QDir(root).filePath(id);
            if (QFileInfo(root).isSymLink() || QFileInfo(location).isSymLink() || !QDir().mkpath(location))
                return false;
            const QDir directory(location);
            QJsonArray frames;
            for (const auto &frame : snapshot.frames) {
                if (!frame.pending.isNull()) {
                    QSaveFile file(directory.filePath(frame.id + QStringLiteral(".png")));
                    if (!file.open(QIODevice::WriteOnly) || !QImageWriter(&file, "png").write(frame.pending) || !file.commit())
                        return false;
                }
                frames.append(frame.id);
            }
            const auto json = QJsonDocument(QJsonObject{{"version", 1}, {"name", snapshot.name},
                {"config", QJsonObject::fromVariantMap(snapshot.config)}, {"images", frames}, {"selected", snapshot.selected}})
                .toJson(QJsonDocument::Compact);
            if (json.size() > 2 * 1024 * 1024)
                return false;
            QSaveFile manifest(directory.filePath(QStringLiteral("project.json")));
            return manifest.open(QIODevice::WriteOnly) && manifest.write(json) == json.size() && manifest.commit();
        });
        success = co_await future;
    } catch (const std::exception &) {
        success = false;
    }
    auto &current = projects_[id];
    if (success) {
        for (auto &frame : current.frames)
            frame.pending = {};
        if (id == active_)
            updateThumbnails();
    } else {
        autosave_.stop();
        current.dirty = true;
        error_ = tr("Could not save the image project. Its images are still available in this session.");
    }
    project_io_ = false;
    emit changed();
}

void ImageGenerationModel::deleteProject(const QString &id)
{
    if (!closing_ && !projectBusy() && projects_.contains(id))
        job_ = removeProject(id);
}

QCoro::Task<void> ImageGenerationModel::removeProject(QString id)
{
    if (projects_.constFind(id)->saved) {
        project_io_ = true;
        emit changed();
        bool removed = false;
        try {
            const auto future = QtConcurrent::run([root = project_root_, id] {
                const auto path = QDir(root).filePath(id);
                return !QFileInfo(root).isSymLink() && !QFileInfo(path).isSymLink() &&
                    (!QFileInfo::exists(path) || QDir(path).removeRecursively());
            });
            removed = co_await future;
        } catch (const std::exception &) {
        }
        project_io_ = false;
        if (!removed) {
            error_ = tr("Could not delete the saved image project.");
            emit changed();
            co_return;
        }
    }
    projects_.remove(id);
    project_order_.removeOne(id);
    const bool switched = active_ == id;
    if (switched) {
        active_.clear();
        status_.clear();
        error_.clear();
        source_ = {};
        display({});
        updateThumbnails();
        if (!project_order_.isEmpty() && !closing_) {
            active_ = project_order_.front();
            error_.clear();
            status_.clear();
            updateThumbnails();
            const auto &project = projects_.constFind(active_).value();
            if (project.selected >= 0) {
                const auto &frame = project.frames[size_t(project.selected)];
                if (frame.pending.isNull())
                    co_await loadSelection(imagePath(active_, frame.id));
                else {
                    source_ = frame.pending;
                    display(source_);
                }
            }
        }
    }
    if (switched)
        emit configChanged();
    emit projectChanged();
    emit changed();
}

void ImageGenerationModel::openSelectedImage(bool privateConfirmed)
{
    if (closing_ || projectBusy() || !complete() || (privateProject() && !privateConfirmed))
        return;
    const auto &project = projects_.constFind(active_).value();
    const auto &frame = project.frames[size_t(project.selected)];
    job_ = frame.pending.isNull() ? openImage(imagePath(active_, frame.id), {}) : openImage({}, source_);
}

QCoro::Task<void> ImageGenerationModel::openImage(QString path, QImage pixels)
{
    project_io_ = true;
    error_.clear();
    emit changed();
    bool ready = true;
    if (!pixels.isNull()) {
        if (!viewer_files_)
            viewer_files_ = std::make_unique<QTemporaryDir>(QDir::temp().filePath(QStringLiteral("gloriosus-images-XXXXXX")));
        ready = viewer_files_->isValid();
        if (ready) {
            path = viewer_files_->filePath(QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".png"));
            try {
                const auto future = QtConcurrent::run([path, pixels] {
                    QSaveFile file(path);
                    return file.open(QIODevice::WriteOnly) && QImageWriter(&file, "png").write(pixels) && file.commit();
                });
                ready = co_await future;
            } catch (const std::exception &) {
                ready = false;
            }
        }
    }
    if (!closing_ && (!ready || !QFileInfo(path).isFile() || QFileInfo(path).isSymLink() ||
        !QDesktopServices::openUrl(QUrl::fromLocalFile(path))))
        error_ = tr("Could not open the selected image in the default viewer.");
    project_io_ = false;
    emit changed();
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
                QVariantList sizes;
                for (const auto &entry : sizes_) {
                    auto preset = entry.toMap();
                    if (preset.value("key").toString().isEmpty()) {
                        preset.insert("width", model.defaults.width());
                        preset.insert("height", model.defaults.height());
                        preset.insert("label", tr("Model default · %1 × %2").arg(model.defaults.width()).arg(model.defaults.height()));
                    }
                    if (model.supportsSize({preset.value("width").toInt(), preset.value("height").toInt()}))
                        sizes.append(preset);
                }
                rows.append(QVariantMap{{"key", model.id.value.toString(QUuid::WithoutBraces)},
                    {"label", model.name}, {"error", model.unavailable}, {"width", model.defaults.width()},
                    {"height", model.defaults.height()}, {"minimum", model.minimum}, {"maximum", model.maximum},
                    {"sizes", sizes}, {"defaultSteps", model.default_steps}, {"fixedSteps", model.fixed_steps}, {"devices", model.devices}, {"device", model.default_device}});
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
    const QString &device, int steps)
{
    if (closing_ || projectBusy())
        return;
    if (active_.isEmpty())
        return;
    job_ = generate({{QUuid(model)}, prompt, {width, height}, device, steps});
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
    auto &project = projects_[active_];
    if (!result.image.isNull()) {
        auto thumbnail = result.image.scaled(192, 128, Qt::KeepAspectRatio);
        project.frames.push_back({QUuid::createUuid().toString(QUuid::WithoutBraces),
            std::move(result.image), std::move(thumbnail)});
        project.selected = int(project.frames.size()) - 1;
        markDirty(project);
    }
    const bool generated = !result.cancelled && error_.isEmpty() && !project.frames.empty();
    status_ = result.cancelled ? tr("Cancelled") : generated ? tr("Complete") : QString{};
    // Restore the previously selected image when a regeneration fails.
    updateThumbnails();
    emit projectChanged();
    if (project.selected >= 0 && project.frames[size_t(project.selected)].pending.isNull())
        co_await loadSelection(imagePath(active_, project.frames[size_t(project.selected)].id));
    else {
        source_ = project.selected < 0 ? QImage{} : project.frames[size_t(project.selected)].pending;
        display(source_);
        emit changed();
    }
    if (!closing_ && projects_.constFind(active_)->dirty)
        co_await saveProject(active_);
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
    if (!closing_ && !projectBusy() && modelLoaded())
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
    QString path;
    {
        const QMutexLocker lock(&mutex);
        if (id == requested_id)
            return image;
        if (const auto found = thumbnails.constFind(requested_id); found != thumbnails.cend())
            return found.value();
        path = thumbnail_paths.value(requested_id);
    }
    if (path.isEmpty() || QFileInfo(path).isSymLink())
        return {};
    QImageReader reader(path, "png");
    const auto size = reader.size();
    if (size.isEmpty() || size.width() > image_generation::max_image_side || size.height() > image_generation::max_image_side ||
        qint64(size.width()) * size.height() > image_generation::max_image_pixels)
        return {};
    reader.setScaledSize(size.scaled(192, 128, Qt::KeepAspectRatio));
    return reader.read();
}

bool ImageGenerationModel::validExportSize(int width, int height) const
{
    return width > 0 && height > 0 && width <= exportSideLimit() && height <= exportSideLimit() &&
        qint64(width) * height <= exportPixelLimit();
}

void ImageGenerationModel::exportImage(const QUrl &file, const QString &format, int width, int height, int quality)
{
    if (closing_ || projectBusy() || !complete())
        return;
    QByteArray name;
    for (const auto &entry : formats()) {
        const auto row = entry.toMap();
        if (row.value("key").toString() == format)
            name = row.value("encoder").toByteArray();
    }
    const auto path = file.toLocalFile();
    const bool matching = format_key(QFileInfo(path).suffix()) == format;
    if (!file.isLocalFile() || !QFileInfo(path).isAbsolute() ||
        name.isEmpty() || !QImageWriter::supportedImageFormats().contains(name) ||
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
    status_ = tr("Saving…");
    emit changed();
    try {
        const auto future = QtConcurrent::run([source = source_, path, format, size, quality]() -> QString {
            const auto pixels = size == source.size() ? source :
                source.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            if (pixels.isNull())
                return tr("Could not allocate the resized image.");
            QSaveFile file(path);
            if (!file.open(QIODevice::WriteOnly))
                return tr("Could not open the save destination. %1").arg(file.errorString());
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
        error_ = tr("Could not allocate or save the image.");
    }
    status_ = error_.isEmpty() ? tr("Image saved") : QString{};
    exporting_ = false;
    emit changed();
    if (error_.isEmpty())
        emit imageSaved();
}

QCoro::Task<void> ImageGenerationModel::shutdown()
{
    closing_ = true;
    autosave_.stop();
    cancel();
    if (job_)
        co_await *job_;
    if (refresh_task_)
        co_await *refresh_task_;
    for (const auto &id : project_order_)
        if (projects_.constFind(id)->dirty)
            co_await saveProject(id);
    co_await service_.unload();
}

} // namespace gloriosus
