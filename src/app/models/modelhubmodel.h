#pragma once

#include <gloriosus/imodelhub.h>

#include <QAbstractListModel>
#include <QSet>
#include <QTimer>
#include <QVariantMap>
#include <array>
#include <list>
#include <functional>

class QSettings;

namespace gloriosus {

class ModelCatalog;

class IEventSource;

class ModelHubModel final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(QVariantList repositories READ repositories NOTIFY repositoriesChanged)
    Q_PROPERTY(QString repository READ repository NOTIFY repositoryChanged)
    Q_PROPERTY(QVariantList purposes READ purposes NOTIFY runtimesChanged)
    Q_PROPERTY(QString purpose READ purpose NOTIFY purposeChanged)
    Q_PROPERTY(QString defaultFormat READ defaultFormat CONSTANT)
    Q_PROPERTY(QVariantMap defaultRules READ defaultRules CONSTANT)
    Q_PROPERTY(QVariantMap searchOptions READ searchOptions NOTIFY searchOptionsChanged)
    Q_PROPERTY(QVariantMap searchStatus READ searchStatus NOTIFY searchChanged)
    Q_PROPERTY(QVariantMap detail READ detail NOTIFY detailChanged)
    Q_PROPERTY(QVariantList variants READ variants NOTIFY detailChanged)
    Q_PROPERTY(QString selectedKey READ selectedKey NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedVariant READ selectedVariant NOTIFY detailChanged)
    Q_PROPERTY(QString recommendedVariant READ recommendedVariant NOTIFY detailChanged)
    Q_PROPERTY(QVariantList runtimes READ runtimes NOTIFY runtimesChanged)
    Q_PROPERTY(QString runtime READ runtime NOTIFY runtimeChanged)
    Q_PROPERTY(QString device READ device NOTIFY workloadChanged)
    Q_PROPERTY(QVariantMap workload READ workload NOTIFY workloadChanged)
    Q_PROPERTY(bool showUnsuitable READ showUnsuitable WRITE setShowUnsuitable NOTIFY visibilityChanged)
    Q_PROPERTY(int tab READ tab NOTIFY tabChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(QVariantMap displayNames READ displayNames NOTIFY displayNamesChanged)

public:
    enum Tab { Discover, Installed, Downloads };
    Q_ENUM(Tab)

    using Launcher = std::function<bool(const QUrl &)>;
    ModelHubModel(IModelHub &hub, IEventSource &events, Launcher launcher = {});
    ~ModelHubModel() override;
    QCoro::Task<void> shutdown();

    void configureDisplayNames(ModelCatalog &catalog, QSettings &settings);
    QVariantMap displayNames() const { return display_names_; }
    QString modelDisplayName(const QString &id, const QString &fallback) const;
    QString modelDisplayName(const ModelPackageId &id, const QString &fallback) const;
    QVariantList namedChoices(QVariantList rows, const char *role = "label") const;
    Q_INVOKABLE QVariantMap installedName(const QString &id) const;
    Q_INVOKABLE bool saveDisplayName(const QString &id, const QString &name);

    int rowCount(const QModelIndex &parent = {}) const override;
    bool canFetchMore(const QModelIndex &parent = {}) const override;
    void fetchMore(const QModelIndex &parent = {}) override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QVariantList repositories() const;
    QString repository() const { return repository_; }
    QString defaultFormat() const { return {}; }
    QVariantList purposes() const;
    QString purpose() const { return purpose_; }
    QVariantMap defaultRules() const;
    QVariantMap searchOptions() const;
    QVariantMap searchStatus() const;
    QVariantMap detail() const;
    QVariantList variants() const;
    QString selectedKey() const { return selections_[tab_]; }
    QString selectedVariant() const;
    QString recommendedVariant() const;
    QVariantList runtimes() const;
    QString runtime() const { return fit_request_.runtime; }
    QString device() const { return fit_request_.device; }
    QVariantMap workload() const { return fit_request_.workload.toVariantMap(); }
    bool showUnsuitable() const { return show_unsuitable_; }
    void setShowUnsuitable(bool show);
    int tab() const { return tab_; }
    QString error() const { return error_; }

    Q_INVOKABLE void setActive(bool active);
    Q_INVOKABLE void setTab(int tab);
    Q_INVOKABLE void setPurpose(const QString &value);
    Q_INVOKABLE void setRepository(const QString &key);
    Q_INVOKABLE QString parameterRangeError(const QString &minimum, const QString &maximum) const;
    static std::optional<quint64> discoveryParameterMaximum(std::optional<quint64> ram,
        std::optional<quint64> discrete_vram);
    Q_INVOKABLE void resetDiscovery();
    Q_INVOKABLE void prepareDownload(const QString &entry, const QString &variant);
    Q_INVOKABLE void chooseVariant(const QString &entry, const QString &variant);
    Q_INVOKABLE void search(const QVariantMap &filters);
    Q_INVOKABLE void retrySearch();
    Q_INVOKABLE void loadMore();
    Q_INVOKABLE void preview(const QString &entry, bool wanted);
    Q_INVOKABLE void openBrowser(const QString &entry);
    Q_INVOKABLE void copyModelCard(const QString &entry, const QString &variant);
    Q_INVOKABLE void followPackage(const QString &entry, const QString &variant);
    Q_INVOKABLE void select(const QString &key);
    Q_INVOKABLE void selectVariant(const QString &key);
    Q_INVOKABLE void verifyFit();
    Q_INVOKABLE void setRuntime(const QString &key);
    Q_INVOKABLE void setDevice(const QString &key);
    Q_INVOKABLE void setWorkload(const QString &key, const QVariant &value);
    Q_INVOKABLE void install(const QString &entry, const QString &revision, const QString &variant,
        bool riskAcknowledged = false, const QString &customName = {});
    Q_INVOKABLE void controlCardDownload(const QString &target, const QString &action);
    Q_INVOKABLE void deleteDownload(const QString &packageKey);
    Q_INVOKABLE void controlDownload(const QString &action);

signals:
    void downloadPrepared(const QVariantMap &package);
    void displayNamesChanged();
    void repositoriesChanged();
    void repositoryChanged();
    void purposeChanged();
    void searchOptionsChanged();
    void searchChanged();
    void selectionChanged();
    void detailChanged();
    void runtimesChanged();
    void runtimeChanged();
    void workloadChanged();
    void visibilityChanged();
    void tabChanged();
    void errorChanged();

private:
    using FitTarget = std::variant<ModelPackageId, InstalledPackageId>;
    enum Role { KeyRole = Qt::UserRole + 1, LabelRole, SubtitleRole, CardRole };

    const ModelRepositoryInfo *currentRepository() const;
    const ModelFitRuntime *currentRuntime() const;
    const InstalledModelPackage *selectedInstalled() const;
    void controlJob(const ModelDownloadStatus *job, const QString &action);
    const ModelDownloadStatus *selectedDownload() const;
    const ModelPackage *packageForKey(const QString &key) const;
    void track(QCoro::Task<void> task);
    void setError(QString text);
    void displayError(QString text);
    void updateRows();
    void updateDisplayNames();
    QString packageDisplayName(const InstalledModelPackage &package) const;
    QSettings *name_settings_ = nullptr;
    ModelCatalog *catalog_ = nullptr;
    QVariantMap custom_names_;
    QVariantMap display_names_;
    QVariantList deployments_;
    void requestPage();
    void refillIfNeeded();
    void refreshSelection();
    void invalidateFit();
    ModelFitRequest discoveryFitRequest() const;
    FitTarget fitTarget(const ModelPackageId &id) const;
    void startFit();
    bool unsuitable(const QString &key) const;
    void invalidateSnapshots(bool installed, bool downloads);
    QCoro::Task<void> loadRepositories();
    QCoro::Task<void> loadRuntimes();
    QCoro::Task<void> refreshSnapshots();
    QCoro::Task<void> fetchSearch(ModelRepositoryId repository, ModelSearchQuery query, std::stop_token stop);
    QCoro::Task<void> fetchDetails(RepositoryModelId model, std::stop_token stop);
    QCoro::Task<void> assess(QString variant, FitTarget target, ModelFitRequest request, std::stop_token stop);
    QCoro::Task<void> enqueue(ModelPackageId package, ModelFitRequest request, bool riskAcknowledged, QString custom_name);
    QCoro::Task<void> renamePackage(InstalledPackageId id, QString name);
    QCoro::Task<void> removeExternal(InstalledPackageId id);
    QCoro::Task<void> removeDownload(InstalledPackageId package, QString jobKey);
    QCoro::Task<void> control(ModelDownloadId job, QString action);

    struct Preview {
        std::optional<RepositoryModelDetails> details;
        QHash<QString, ModelFitEstimate> fits;
        QString error;
    };
    std::optional<quint64> automaticParameterMaximum() const;
    void refreshParameterDefault();
    QString quickFit(const RepositoryModel &row, std::optional<quint64> package_size = {}) const;
    QVariantMap presentation(const RepositoryModel &row) const;
    QVariantMap libraryPresentation(const ModelDescriptor &published, const ModelDescriptor &local,
        const std::optional<ModelPackageId> &source, const QString &architecture,
        const std::optional<ModelDescriptor> &deployment = {}) const;
    QString downloadDisplayName(const ModelDownloadStatus &job) const;
    QVariantMap card(const RepositoryModel &row) const;
    QVariantMap packageAction(const ModelPackage &package) const;
    QUrl page(const QString &entry) const;
    QUrl packagePage(const RepositoryModelId &model) const;
    Launcher launcher_;
    QVariantMap filters_{{"rules", defaultRules()}, {"format", defaultFormat()}};
    QHash<QString, Preview> previews_;
    QSet<QString> wanted_;
    IModelHub &hub_;
    QTimer snapshot_timer_;
    std::list<QCoro::Task<void>> tasks_;
    std::stop_source search_stop_, detail_stop_, fit_stop_;
    std::vector<ModelRepositoryInfo> repositories_;
    std::vector<ModelFitRuntime> runtimes_;
    std::vector<RepositoryModel> results_;
    std::vector<InstalledModelPackage> installed_;
    std::vector<ModelDownloadStatus> downloads_;
    QList<QVariantMap> rows_;
    std::optional<RepositoryModelDetails> details_;
    QHash<QString, ModelFitEstimate> fits_;
    QSet<QString> unsuitable_entries_;
    void filterPackages(RepositoryModelDetails &details, const RepositoryModelId &model) const;
    std::array<QString, 3> selections_;
    QHash<QString, QString> chosen_variants_;
    QString chosenVariant(const RepositoryModelDetails &details) const;
    QCoro::Task<void> resolveDownload(RepositoryModelId model, QString variant, std::stop_token stop);
    void presentDownload(const RepositoryModel &row, const QString &variant);
    QString repository_, cursor_, error_, search_error_, detail_error_, snapshot_error_;
    ModelSearchQuery query_;
    ModelRepositoryId query_repository_;
    QSet<QString> seen_cursors_;
    QSet<QString> seen_results_;
    qsizetype examined_ = 0;
    bool query_loaded_ = false, filtered_batch_ = false, repeated_cursor_ = false;
    std::optional<quint64> default_parameter_maximum_;
    int automatic_refills_ = 0;
    QString purpose_;
    ModelFitRequest fit_request_;
    Tab tab_ = Discover;
    bool active_ = false, closing_ = false, repositories_loaded_ = false, runtimes_loaded_ = false;
    bool search_busy_ = false, detail_busy_ = false, fit_busy_ = false, fit_complete_ = false;
    bool partial_ = false, show_unsuitable_ = false, action_busy_ = false;
    bool snapshot_busy_ = false, installed_dirty_ = true, downloads_dirty_ = true;
    bool installed_loading_ = true, downloads_loading_ = true, installed_fit_dirty_ = false;
};

} // namespace gloriosus
