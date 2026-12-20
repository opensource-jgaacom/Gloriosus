#pragma once

#include <gloriosus/iimagegeneration.h>

#include <QHash>
#include <QMutex>
#include <QTemporaryDir>
#include <QVariantMap>
#include <QTimer>
#include <QVariantList>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

#include <memory>

class QSettings;

namespace gloriosus {

class ModelHubModel;

class IEventSource;

struct GeneratedImageBuffer {
    QImage read(const QString &id) const;

    mutable QMutex mutex;
    QString id;
    QImage image;
    QHash<QString, QImage> thumbnails;
    QHash<QString, QString> thumbnail_paths;
};

class ImageGenerationModel final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("The application owns the image generation model")
    Q_PROPERTY(QVariantList projects READ projects NOTIFY projectChanged FINAL)
    Q_PROPERTY(QString projectId READ projectId NOTIFY projectChanged FINAL)
    Q_PROPERTY(QVariantMap config READ config NOTIFY configChanged FINAL)
    Q_PROPERTY(QVariantList images READ images NOTIFY projectChanged FINAL)
    Q_PROPERTY(int selectedImage READ selectedImage NOTIFY projectChanged FINAL)
    Q_PROPERTY(bool privateProject READ privateProject NOTIFY projectChanged FINAL)
    Q_PROPERTY(bool projectBusy READ projectBusy NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList models READ models NOTIFY modelsChanged FINAL)
    Q_PROPERTY(QString status READ status NOTIFY changed FINAL)
    Q_PROPERTY(QString error READ error NOTIFY changed FINAL)
    Q_PROPERTY(bool running READ running NOTIFY changed FINAL)
    Q_PROPERTY(bool stopping READ stopping NOTIFY changed FINAL)
    Q_PROPERTY(bool exporting READ exporting NOTIFY changed FINAL)
    Q_PROPERTY(bool unloading READ unloading NOTIFY changed FINAL)
    Q_PROPERTY(bool modelLoaded READ modelLoaded NOTIFY changed FINAL)
    Q_PROPERTY(bool complete READ complete NOTIFY changed FINAL)
    Q_PROPERTY(QSize sourceSize READ sourceSize NOTIFY changed FINAL)
    Q_PROPERTY(QUrl imageUrl READ imageUrl NOTIFY changed FINAL)
    Q_PROPERTY(double progress READ progress NOTIFY changed FINAL)
    Q_PROPERTY(QVariantList formats READ formats NOTIFY preferencesChanged FINAL)
    Q_PROPERTY(QVariantList writableFormats READ writableFormats CONSTANT FINAL)
    Q_PROPERTY(QStringList enabledFormats READ enabledFormats NOTIFY preferencesChanged FINAL)
    Q_PROPERTY(QString defaultFormat READ defaultFormat WRITE setDefaultFormat NOTIFY preferencesChanged FINAL)
    Q_PROPERTY(QVariantList sizes READ sizes CONSTANT FINAL)
    Q_PROPERTY(QString defaultSize READ defaultSize WRITE setDefaultSize NOTIFY preferencesChanged FINAL)
    Q_PROPERTY(int defaultSteps READ defaultSteps WRITE setDefaultSteps NOTIFY preferencesChanged FINAL)
    Q_PROPERTY(int maxSteps READ maxSteps CONSTANT FINAL)
    Q_PROPERTY(int exportPixelLimit READ exportPixelLimit CONSTANT FINAL)
    Q_PROPERTY(int exportSideLimit READ exportSideLimit CONSTANT FINAL)

public:
    void useModelDisplayNames(ModelHubModel &hub);
    ImageGenerationModel(image_generation::Service &service, IEventSource &events, QSettings &settings, QString projectRoot);
    QCoro::Task<void> shutdown();

    QVariantList projects() const;
    QString projectId() const { return active_; }
    QVariantMap config() const;
    QVariantList images() const;
    int selectedImage() const;
    bool privateProject() const;
    bool projectBusy() const { return project_io_ || running_ || exporting_ || unloading_; }
    Q_INVOKABLE void createProject(bool saved);
    Q_INVOKABLE void selectProject(const QString &id);
    Q_INVOKABLE void copyProject(const QString &id) const;
    Q_INVOKABLE void deleteProject(const QString &id);
    Q_INVOKABLE void saveCurrentProject();
    Q_INVOKABLE void renameProject(const QString &name);
    Q_INVOKABLE void setConfig(const QString &key, const QVariant &value);
    Q_INVOKABLE void selectImage(int index);
    Q_INVOKABLE void openSelectedImage(bool privateConfirmed);

    QVariantList models() const;
    QVariantList formats() const;
    QVariantList writableFormats() const { return writable_formats_; }
    QStringList enabledFormats() const { return enabled_formats_; }
    QString defaultFormat() const { return default_format_; }
    QVariantList sizes() const { return sizes_; }
    QString defaultSize() const { return default_size_; }
    int defaultSteps() const { return default_steps_; }
    static constexpr int maxSteps() { return image_generation::max_sampling_steps; }
    Q_INVOKABLE void setEnabledFormats(const QStringList &formats);
    void setDefaultFormat(const QString &format);
    void setDefaultSize(const QString &size);
    void setDefaultSteps(int steps);
    QString status() const { return status_; }
    QString error() const { return error_; }
    bool running() const { return running_; }
    bool stopping() const { return running_ && stop_.stop_requested(); }
    bool exporting() const { return exporting_; }
    bool unloading() const { return unloading_; }
    bool modelLoaded() const { return service_.modelLoaded(); }
    bool complete() const { return !source_.isNull(); }
    QSize sourceSize() const { return source_.size(); }
    QUrl imageUrl() const { return image_url_; }
    double progress() const { return progress_; }
    std::shared_ptr<const GeneratedImageBuffer> imageBuffer() const { return display_; }
    static constexpr int exportPixelLimit() { return 32'000'000; }
    static constexpr int exportSideLimit() { return 16384; }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void start(const QString &model, const QString &prompt, int width, int height, const QString &device, int steps);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void unload();
    Q_INVOKABLE bool validExportSize(int width, int height) const;
    Q_INVOKABLE void exportImage(const QUrl &file, const QString &format, int width, int height, int quality);

signals:
    void modelsChanged();
    void projectChanged();
    void configChanged();
    void preferencesChanged();
    void imageSaved();
    void changed();

private:
    ModelHubModel *model_names_ = nullptr;
    struct Frame {
        QString id;
        QImage pending; ///< Private pixels or a saved image awaiting a disk commit.
        QImage thumbnail;
    };
    struct Project {
        QString name;
        bool saved = false;
        QVariantMap config;
        std::vector<Frame> frames;
        int selected = -1;
        bool dirty = false;
    };

    QCoro::Task<void> loadProjects();
    QCoro::Task<void> saveProject(QString id);
    QCoro::Task<void> removeProject(QString id);
    QCoro::Task<void> loadSelection(QString path);
    QCoro::Task<void> openImage(QString path, QImage pixels);
    void showSelection();
    void updateThumbnails();
    void markDirty(Project &project);
    QString imagePath(const QString &project, const QString &frame) const;

    QCoro::Task<void> loadModels();
    QCoro::Task<void> generate(image_generation::Request request);
    QCoro::Task<void> unloadModel();
    QCoro::Task<void> writeImage(QString path, QByteArray format, QSize size, int quality);
    void updateProgress();
    void display(QImage image);

    image_generation::Service &service_;
    QTimer poll_;
    QTimer autosave_;
    QString project_root_;
    std::unique_ptr<QTemporaryDir> viewer_files_;
    QHash<QString, Project> projects_;
    QStringList project_order_;
    QString active_;
    bool project_io_ = false;
    QVariantList models_;
    QSettings &settings_;
    QVariantList writable_formats_;
    QVariantList sizes_;
    QStringList enabled_formats_;
    QString default_format_;
    QString default_size_;
    int default_steps_ = 0;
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
