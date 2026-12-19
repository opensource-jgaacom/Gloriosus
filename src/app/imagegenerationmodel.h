#pragma once

#include <gloriosus/iimagegeneration.h>

#include <QMutex>
#include <QTimer>
#include <QVariantList>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

#include <memory>

namespace gloriosus {

class IEventSource;

struct GeneratedImageBuffer {
    QImage read(const QString &id) const;

    mutable QMutex mutex;
    QString id;
    QImage image;
};

class ImageGenerationModel final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("The application owns the image generation model")
    Q_PROPERTY(QVariantList models READ models NOTIFY modelsChanged FINAL)
    Q_PROPERTY(QString status READ status NOTIFY changed FINAL)
    Q_PROPERTY(QString error READ error NOTIFY changed FINAL)
    Q_PROPERTY(bool running READ running NOTIFY changed FINAL)
    Q_PROPERTY(bool stopping READ stopping NOTIFY changed FINAL)
    Q_PROPERTY(bool exporting READ exporting NOTIFY changed FINAL)
    Q_PROPERTY(bool unloading READ unloading NOTIFY changed FINAL)
    Q_PROPERTY(bool complete READ complete NOTIFY changed FINAL)
    Q_PROPERTY(QSize sourceSize READ sourceSize NOTIFY changed FINAL)
    Q_PROPERTY(QUrl imageUrl READ imageUrl NOTIFY changed FINAL)
    Q_PROPERTY(double progress READ progress NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList formats READ formats CONSTANT FINAL)
    Q_PROPERTY(int exportSideLimit READ exportSideLimit CONSTANT FINAL)

public:
    ImageGenerationModel(image_generation::Service &service, IEventSource &events);
    QCoro::Task<void> shutdown();

    QVariantList models() const { return models_; }
    QVariantList formats() const { return formats_; }
    QString status() const { return status_; }
    QString error() const { return error_; }
    bool running() const { return running_; }
    bool stopping() const { return running_ && stop_.stop_requested(); }
    bool exporting() const { return exporting_; }
    bool unloading() const { return unloading_; }
    bool complete() const { return !source_.isNull(); }
    QSize sourceSize() const { return source_.size(); }
    QUrl imageUrl() const { return image_url_; }
    double progress() const { return progress_; }
    std::shared_ptr<const GeneratedImageBuffer> imageBuffer() const { return display_; }
    static constexpr int exportSideLimit() { return 16384; }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void start(const QString &model, const QString &prompt, int width, int height, const QString &device);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void unload();
    Q_INVOKABLE bool validExportSize(int width, int height) const;
    Q_INVOKABLE void exportImage(const QUrl &file, const QString &format, int width, int height, int quality);

signals:
    void modelsChanged();
    void changed();

private:
    QCoro::Task<void> loadModels();
    QCoro::Task<void> generate(image_generation::Request request);
    QCoro::Task<void> unloadModel();
    QCoro::Task<void> writeImage(QString path, QByteArray format, QSize size, int quality);
    void updateProgress();
    void display(QImage image);

    image_generation::Service &service_;
    QTimer poll_;
    QVariantList models_;
    QVariantList formats_;
    QString status_;
    QString error_;
    QImage source_;
    QUrl image_url_;
    std::shared_ptr<GeneratedImageBuffer> display_ = std::make_shared<GeneratedImageBuffer>();
    quint64 revision_ = 0;
    double progress_ = -1;
    std::stop_source stop_;
    std::optional<QCoro::Task<void>> refresh_task_;
    std::optional<QCoro::Task<void>> job_;
    bool running_ = false;
    bool exporting_ = false;
    bool unloading_ = false;
    bool refreshing_ = false;
    bool refresh_pending_ = false;
    bool closing_ = false;
};

} // namespace gloriosus
