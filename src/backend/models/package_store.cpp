#include "package_store.h"
#include "package_provenance.h"
#include "../image/service.h"
#include "../image/weight_metadata.h"
#include "hugging_face_repository.h"
#include "package_transfer.h"
#include "download_queue.h"
#include "catalog_values.h"
#include <gloriosus/ieventsource.h>
#include <gloriosus/imodelservice.h>

#include "../storage/database_task.h"
#include <gloriosus/logging.h>

#ifdef GLORIOSUS_LOCAL_LLAMA
#include "gguf_discovery.h"
#include "llama_fit.h"
#endif

#include <QDir>
#include <QDataStream>
#include <QCryptographicHash>
#include <QtConcurrentRun>
#include <QCoroFuture>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QPointer>
#include <deque>

namespace gloriosus::packages {
namespace {

using storage::Access;
using storage::Database;
using storage::Statement;
using storage::database_task;

QString encode_references(const References &references)
{
    QJsonArray files;
    for (const auto &file : references.files) {
        QJsonObject entry{{"version", 2}, {"path", file.path}, {"role", file.component.role},
            {"member", file.component.relative_path}};
        if (!file.component.artifact_sha256.isEmpty())
            entry.insert("sha256", QString::fromLatin1(file.component.artifact_sha256.toHex()));
        if (file.component.bytes)
            entry.insert("bytes", QString::number(*file.component.bytes));
        if (file.component.source)
            entry.insert("source", encode_source(*file.component.source));
        files.append(entry);
    }
    return QString::fromUtf8(QJsonDocument(files).toJson(QJsonDocument::Compact));
}

Registration read_package(const Statement &row)
{
    Registration entry;
    auto &package = entry.package;
    package.id = {QUuid::fromString(row.text(0))};
    package.name = row.text(1);
    package.layout.format = row.text(2);
    package.layout.architecture = row.text(3);
    package.layout.quantization = row.text(4);
    package.origin = static_cast<InstalledModelPackage::Origin>(row.integer(5));
    if (!row.isNull(6)) {
        package.source = ModelPackageId{{{QUuid::fromString(row.text(6))}, row.text(7)},
            row.text(8), row.text(9)};
    }
    entry.references = decode_references(row.text(10));
    if (!row.isNull(11))
        entry.directory = row.text(11);
    entry.fingerprint = row.text(12);
    entry.file_identity = row.text(13);
    entry.reference_revision = row.integer64(14);
    if (!row.isNull(15))
        package.custom_name = row.text(15);
    if (!row.text(16).isEmpty())
        package.evidence = catalog::decode_descriptor({}, row.text(16));
    if (!row.text(17).isEmpty())
        package.observation = catalog::decode_descriptor({}, row.text(17));
    entry.observation_key = row.text(18);
    for (const auto &file : entry.references.files)
        package.layout.files.push_back(file.component);
    if (package.name.isEmpty() && !entry.references.files.empty())
        package.name = QFileInfo(entry.references.files.front().component.relative_path).completeBaseName();
    return entry;
}

constexpr auto package_columns = R"sql(
    SELECT id, name, format, architecture, quantization, origin, source_repository,
        source_entry, source_revision, source_variant, components, directory, fingerprint,
        file_identity, reference_revision, custom_name, evidence, observation, observation_key FROM installed_package
)sql";

bool inside(const QString &directory, const QString &file)
{
    return !directory.isEmpty() && file.startsWith(directory + u'/');
}

} // namespace

QString key(InstalledPackageId id)
{
    return id.value.toString(QUuid::WithoutBraces);
}

References decode_references(const QString &json)
{
    References result;
    for (const auto &value : QJsonDocument::fromJson(json.toUtf8()).array()) {
        const auto item = value.toObject();
        FileReference file;
        file.path = item.value("path").toString();
        file.component.role = item.value("role").toString();
        file.component.relative_path = item.contains("member")
            ? item.value("member").toString() : QFileInfo(file.path).fileName();
        file.component.source = decode_source(item.value("source"));
        file.component.artifact_sha256 = QByteArray::fromHex(item.value("sha256").toString().toLatin1());
        bool has_size = false;
        const auto size = item.value("bytes").toString().toULongLong(&has_size);
        if (has_size)
            file.component.bytes = size;
        result.files.push_back(std::move(file));
    }
    return result;
}

bool References::available() const
{
    return !files.empty() && std::ranges::all_of(files, [](const FileReference &entry) {
        if (!QFileInfo(entry.path).isFile())
            return false;
        QFile file(entry.path);
        return file.open(QIODevice::ReadOnly);
    });
}

std::optional<Registration> read(Database &db, InstalledPackageId id)
{
    const auto sql = QByteArray(package_columns) + " WHERE id = ?";
    auto row = db.prepare(sql.constData(), key(id));
    if (!row.next())
        return std::nullopt;
    return read_package(row);
}

void insert(Database &db, const Registration &entry)
{
    const auto &package = entry.package;
    const auto &source = package.source;
    db.write(R"sql(
        INSERT INTO installed_package(id, name, format, architecture, quantization, origin,
            source_repository, source_entry, source_revision, source_variant, components,
            directory, fingerprint, file_identity)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
    )sql", key(package.id), package.name, package.layout.format, package.layout.architecture,
        package.layout.quantization, int(package.origin),
        source ? std::optional{source->model.repository.value.toString(QUuid::WithoutBraces)} : std::nullopt,
        source ? std::optional{source->model.entry} : std::nullopt,
        source ? std::optional{source->revision} : std::nullopt,
        source ? std::optional{source->variant} : std::nullopt, encode_references(entry.references),
        entry.directory.isEmpty() ? std::nullopt : std::optional{entry.directory},
        entry.fingerprint, entry.file_identity);
}

void replace_references(Database &db, const Registration &entry)
{
    db.write(R"sql(
        UPDATE installed_package SET components = ?, fingerprint = ?, file_identity = ?,
            reference_revision = reference_revision + 1
        WHERE id = ?
    )sql", encode_references(entry.references), entry.fingerprint, entry.file_identity, key(entry.package.id));
}

Store::Store(QString database_path)
    : database_path_{std::move(database_path)},
      root_{QFileInfo(database_path_).absoluteDir().filePath(QStringLiteral("model-packages"))}
{
}

QString observationKey(const Registration &entry)
{
    QByteArray encoded;
    QDataStream stream(&encoded, QIODevice::WriteOnly);
    stream << quint32{1} << entry.reference_revision;
    for (const auto &file : entry.references.files) {
        const QFileInfo info(file.path);
        stream << info.canonicalFilePath() << info.size()
               << info.lastModified().toMSecsSinceEpoch()
               << info.metadataChangeTime().toMSecsSinceEpoch();
    }
    return QString::fromLatin1(QCryptographicHash::hash(encoded, QCryptographicHash::Sha256).toHex());
}

QCoro::Task<std::vector<InstalledModelPackage>> Store::installedPackages() const
{
    auto registrations = co_await database_task(database_path_, "list installed packages", Access::Read, [](Database &db) {
        const auto sql = QByteArray(package_columns) + " ORDER BY name COLLATE NOCASE, id";
        auto rows = db.prepare(sql.constData());
        std::vector<Registration> result;
        while (rows.next())
            result.push_back(read_package(rows));
        return result;
    });

    struct Observation {
        InstalledPackageId id;
        qint64 revision;
        QString previous_key;
        QString key;
        QString descriptor;
    };
    const auto scan = QtConcurrent::run([registrations = std::move(registrations)]() mutable {
        std::vector<InstalledModelPackage> packages;
        std::vector<Observation> observations;
        for (auto &entry : registrations) {
            auto &package = entry.package;
            package.available = entry.references.available();
            if (!package.available)
                package.observation = {};
            else {
                const auto fingerprint = observationKey(entry);
                if (fingerprint != entry.observation_key) {
                    package.observation = {};
                    try {
#ifdef GLORIOSUS_LOCAL_LLAMA
                        if (package.layout.format == u"gguf" && !package.layout.architecture.startsWith(u"image-")) {
                            LocalModelConfig model;
                            model.id.model = key(package.id);
                            for (const auto &file : entry.references.files) {
                                if (file.component.role == u"weights")
                                    model.files.append(file.path);
                                else if (file.component.role == u"projector")
                                    model.projector = file.path;
                            }
                            if (!model.files.isEmpty())
                                package.observation = local_llama::observe_model(std::move(model), {});
                        }
#endif
                        if (package.layout.architecture.startsWith(u"image-")) {
                            const auto primary = std::ranges::find_if(entry.references.files, [](const auto &file) {
                                return file.component.role == u"weights" || file.component.role == u"denoiser";
                            });
                            if (primary != entry.references.files.end()) {
                                QFile file(primary->path);
                                if (file.open(QIODevice::ReadOnly)) {
                                    const auto metadata = image_generation::inspect_weights(file.read(1024 * 1024));
                                    if (metadata.architecture && !metadata.encoder) {
                                        OperationDescriptor operation;
                                        operation.operation = Operation::Generate;
                                        operation.combinations.push_back({{Modality::Text}, {}, {Modality::Image}});
                                        package.observation.operations.push_back(std::move(operation));
                                    }
                                }
                            }
                        }
                        if (package.layout.architecture.contains(u"whisper", Qt::CaseInsensitive) &&
                            entry.references.files.size() == 1) {
                            QFile file(entry.references.files.front().path);
                            if (file.open(QIODevice::ReadOnly) && file.read(4) == QByteArrayLiteral("lmgg")) {
                                OperationDescriptor operation;
                                operation.operation = Operation::Transcribe;
                                operation.combinations.push_back({{Modality::Audio}, {}, {Modality::Text}});
                                package.observation.operations.push_back(std::move(operation));
                                package.observation.metadata.insert("speech_header_verified", true);
                            }
                        }
                    } catch (const std::exception &) {
                        LFLOG_DEBUG << "Could not inspect local package metadata for " << key(package.id).toStdString();
                    }
                    package.observation.name.clear();
                    observations.push_back({package.id, entry.reference_revision, entry.observation_key,
                        fingerprint, catalog::encode(package.observation)});
                }
            }
            packages.push_back(std::move(package));
        }
        return std::pair{std::move(packages), std::move(observations)};
    });
    auto [packages, observations] = co_await scan;
    if (!observations.empty())
        co_await database_task(database_path_, "cache local model observations", Access::Write,
            [observations = std::move(observations)](Database &db) {
                for (const auto &item : observations)
                    db.write(R"sql(
                        UPDATE installed_package SET observation = ?, observation_key = ?
                        WHERE id = ? AND reference_revision = ? AND observation_key = ?
                    )sql", item.descriptor, item.key, key(item.id), item.revision, item.previous_key);
            });
    co_return std::move(packages);
}

QCoro::Task<std::optional<ModelId>> Store::rename(InstalledPackageId id, QString name) const
{
    name = name.trimmed();
    if (name.size() > 256 || !name.isValidUtf16() || name.contains(QChar::Null))
        throw std::invalid_argument{"Invalid custom model name."};
    co_return co_await database_task(database_path_, "name installed model variant", Access::Write,
        [id, name](Database &db) -> std::optional<ModelId> {
            db.write("UPDATE installed_package SET custom_name = ? WHERE id = ?", name, key(id));
            if (!db.changes())
                throw std::invalid_argument{"The installed model is no longer available."};
            auto binding = db.prepare("SELECT provider_id, model_id FROM local_model WHERE package_id = ?", key(id));
            if (binding.next())
                return ModelId{{QUuid{binding.text(0)}}, binding.text(1)};
            return std::nullopt;
        });
}

QCoro::Task<void> Store::removeExternal(InstalledPackageId id, IModelService *models) const
{
    const auto binding = co_await database_task(database_path_, "find external registration", Access::Read,
        [id](Database &db) -> std::optional<ModelId> {
            const auto entry = read(db, id);
            if (!entry || entry->package.origin == InstalledModelPackage::Origin::ManagedDownload)
                throw std::invalid_argument{"Select an external registration."};
            auto row = db.prepare("SELECT provider_id, model_id FROM local_model WHERE package_id = ?", key(id));
            if (row.next())
                return ModelId{{QUuid{row.text(0)}}, row.text(1)};
            return std::nullopt;
        });
    if (binding) {
        if (!models)
            throw std::runtime_error{"The bound model service is unavailable."};
        co_await models->removeExternalModel(*binding, id);
    } else {
        co_await database_task(database_path_, "remove external registration", Access::Write, [id](Database &db) {
            db.write(R"sql(
                DELETE FROM installed_package WHERE id = ? AND origin != 2
                    AND NOT EXISTS (SELECT 1 FROM local_model WHERE package_id = ?)
            )sql", key(id), key(id));
            if (!db.changes())
                throw std::invalid_argument{"The external registration changed."};
        });
    }
}

QCoro::Task<QMultiHash<QByteArray, QString>> Store::reusableArtifacts() const
{
    const auto installed = QDir(root_).filePath(QStringLiteral("installed"));
    co_return co_await database_task(database_path_, "read reusable model artifacts", Access::Read,
        [installed](Database &db) {
            QMultiHash<QByteArray, QString> artifacts;
            auto entries = db.prepare(R"sql(
                SELECT json_extract(f.value, '$.sha256'), json_extract(f.value, '$.path')
                FROM installed_package p, json_each(p.components) f
                WHERE p.origin = ?
                    AND json_type(f.value, '$.sha256') = 'text'
                    AND json_type(f.value, '$.path') = 'text'
            )sql", int(InstalledModelPackage::Origin::ManagedDownload));
            while (entries.next()) {
                const auto encoded = entries.text(0).toLatin1();
                const auto digest = QByteArray::fromHex(encoded);
                const auto path = entries.text(1);
                if (digest.size() == 32 && digest.toHex() == encoded.toLower() &&
                    inside(installed, path) && artifacts.count(digest) < 8)
                    artifacts.insert(digest, path.mid(installed.size() + 1));
            }
            return artifacts;
        });
}

QCoro::Task<std::optional<References>> Store::resolve(InstalledPackageId id) const
{
    co_return co_await database_task(database_path_, "resolve installed package", Access::Read,
        [id](Database &db) -> std::optional<References> {
            auto entry = read(db, id);
            if (!entry || !entry->references.available())
                return std::nullopt;
            return std::move(entry->references);
        });
}

QCoro::Task<std::optional<ModelFitPackage>> Store::resolveFit(InstalledPackageId id) const
{
    co_return co_await database_task(database_path_, "resolve installed package for fit", Access::Read,
        [id](Database &db) -> std::optional<ModelFitPackage> {
            auto entry = read(db, id);
            if (!entry)
                return std::nullopt;
            ModelFitPackage result{std::move(entry->package.layout), id, {}};
            for (const auto &file : entry->references.files)
                result.local_paths.append(file.path);
            return result;
        });
}

QCoro::Task<InstalledPackageId> Store::publishManaged(ModelPackage package, QString install_directory,
    bool specialist, QString custom_name, ModelDescriptor evidence) const
{
    co_return co_await database_task(database_path_, "publish managed package", Access::Write,
        [package = std::move(package), install_directory = std::move(install_directory), root = root_, specialist,
         custom_name = std::move(custom_name), evidence = std::move(evidence)](Database &db) {
            if (!safePackageMember(install_directory) || package.layout.format.isEmpty() || package.layout.files.empty())
                throw std::invalid_argument{"Invalid managed package layout."};
            const auto profile = QFileInfo(QFileInfo(root).absolutePath()).canonicalFilePath();
            const auto base = specialist ? profile : QDir(profile).filePath(QFileInfo(root).fileName());
            if (profile.isEmpty() || QFileInfo(base).canonicalFilePath() != base ||
                (specialist && install_directory != u"whisper" && install_directory != u"cleanup-models"))
                throw std::invalid_argument{"Invalid managed package install folder."};
            const auto expected = QDir(base).filePath(install_directory);
            const auto directory = QFileInfo(expected).canonicalFilePath();
            if (!inside(base, directory) || directory != expected || !QFileInfo(directory).isDir())
                throw std::invalid_argument{"The completed package directory is outside the profile store."};

            Registration entry;
            entry.package = {{QUuid::createUuid()}, evidence.name.isEmpty() ? package.name : evidence.name,
                InstalledModelPackage::Origin::ManagedDownload,
                package.id.model.repository.isValid() ? std::optional{package.id} : std::nullopt,
                std::move(package.layout)};
            QSet<QString> paths;
            for (const auto &member : entry.package.layout.files) {
                if (!safePackageMember(member.relative_path) || member.role.isEmpty())
                    throw std::invalid_argument{"Invalid managed package component."};
                const auto path = QDir(directory).filePath(member.relative_path);
                const QFileInfo info(path);
                const auto canonical = info.canonicalFilePath();
                if (!inside(directory, canonical) || canonical != path || paths.contains(canonical) ||
                    (member.bytes && *member.bytes != static_cast<quint64>(info.size())))
                    throw std::invalid_argument{"Invalid managed package component reference."};
                paths.insert(canonical);
                entry.references.files.push_back({member, path});
            }
            if (!entry.references.available())
                throw std::invalid_argument{"The completed package is missing a required file."};

            // Replaying the same completed installation returns its original ID.
            auto existing = db.prepare(R"sql(
                SELECT id FROM installed_package WHERE origin = 2 AND components = ? AND format = ?
                    AND source_repository IS ? AND source_entry IS ? AND source_revision IS ? AND source_variant IS ?
                ORDER BY id LIMIT 1
            )sql", encode_references(entry.references), entry.package.layout.format,
                entry.package.source ? std::optional{package.id.model.repository.value.toString(QUuid::WithoutBraces)} : std::nullopt,
                entry.package.source ? std::optional{package.id.model.entry} : std::nullopt,
                entry.package.source ? std::optional{package.id.revision} : std::nullopt,
                entry.package.source ? std::optional{package.id.variant} : std::nullopt);
            if (existing.next())
                return InstalledPackageId{QUuid::fromString(existing.text(0))};
            if (specialist && entry.references.files.size() == 1) {
                // Older Voice releases registered the verified cleanup file by
                // path. Preserve its package ID and any provider binding.
                auto legacy = db.prepare(R"sql(
                    SELECT id FROM installed_package WHERE origin = 2 AND source_repository IS NULL
                        AND format = ? AND json_array_length(components) = 1
                        AND json_extract(components, '$[0].path') = ?
                    ORDER BY id LIMIT 1
                )sql", entry.package.layout.format, entry.references.files[0].path);
                if (legacy.next()) {
                    auto id = legacy.text(0);
                    db.write(R"sql(
                        UPDATE installed_package SET components = ?, source_repository = ?, source_entry = ?,
                            source_revision = ?, source_variant = ?, quantization = ?,
                            reference_revision = reference_revision + 1 WHERE id = ?
                    )sql", encode_references(entry.references),
                        package.id.model.repository.value.toString(QUuid::WithoutBraces), package.id.model.entry,
                        package.id.revision, package.id.variant, entry.package.layout.quantization, id);
                    return InstalledPackageId{QUuid::fromString(id)};
                }
            }
            insert(db, entry);
            db.write("UPDATE installed_package SET custom_name = ?, evidence = ? WHERE id = ?",
                custom_name, catalog::encode(evidence), key(entry.package.id));
            return entry.package.id;
        });
}

} // namespace gloriosus::packages

namespace gloriosus {
namespace {

class ModelHub final : public IModelHub {
public:
    ModelHub(QString path, std::vector<std::unique_ptr<IModelRepository>> adapters,
        IEventSource *events, IModelService *models, std::vector<std::unique_ptr<ILocalModelRuntime>> runtimes)
        : store_{path}, events_{events}, models_{models}, download_queue_{std::move(path),
              [this](ModelRepositoryId id) { return repository(id); }, events, models}
    {
        for (auto &adapter : adapters) {
            if (!adapter)
                throw std::invalid_argument{"Missing model repository adapter."};
            const auto id = adapter->info().id;
            if (!id.isValid() || std::ranges::any_of(adapters_, [id](const auto &entry) {
                    return entry.first == id;
                }))
                throw std::invalid_argument{"Invalid or duplicate model repository ID."};
            adapters_.emplace_back(id, std::move(adapter));
        }
        for (auto &runtime : runtimes) {
            if (!runtime)
                throw std::invalid_argument{"Missing model fit adapter."};
            auto key = runtime->key();
            if (key.isEmpty() || std::ranges::any_of(runtimes_, [&key](const auto &entry) {
                    return entry.first == key;
                }))
                throw std::invalid_argument{"Invalid or duplicate model fit runtime key."};
            runtimes_.emplace_back(std::move(key), std::move(runtime));
        }
    }

    QCoro::Task<std::vector<InstalledModelPackage>> installedPackages() override
    {
        auto packages = co_await store_.installedPackages();
        if (models_ && !packages.empty()) {
            const auto providers = co_await models_->providers();
            for (const auto &provider : providers) {
                if (provider.type != QLatin1String(embedded_llama_type))
                    continue;
                const auto records = co_await models_->modelRecords(provider.id);
                for (const auto &record : records) {
                    const InstalledPackageId id{QUuid{record.effective.metadata.value("installed_package").toString()}};
                    const auto package = std::ranges::find(packages, id, &InstalledModelPackage::id);
                    if (package != packages.end())
                        package->deployment = record.effective;
                }
            }
        }
        co_return std::move(packages);
    }

    QCoro::Task<std::vector<ModelRepositoryInfo>> repositories() override
    {
        std::vector<ModelRepositoryInfo> result;
        result.reserve(adapters_.size());
        for (const auto &entry : adapters_)
            result.push_back(entry.second->info());
        co_return result;
    }
    QCoro::Task<std::vector<ModelDownloadStatus>> downloads() override { return download_queue_.snapshots(); }
    QCoro::Task<void> restoreDownloads() override { return download_queue_.restore(); }
    QCoro::Task<void> shutdownDownloads() override { return download_queue_.shutdown(); }
    QCoro::Task<std::vector<ModelFitRuntime>> fitRuntimes() override
    {
        std::vector<ModelFitRuntime> result;
        result.reserve(runtimes_.size());
        for (const auto &entry : runtimes_) {
            auto info = co_await entry.second->info();
            info.discovery_purposes = entry.second->discoveryPurposes();
            result.push_back(std::move(info));
        }
        co_return result;
    }

    QCoro::Task<RepositoryModelPage> search(ModelRepositoryId id, ModelSearchQuery query,
        std::stop_token cancellation) override
    {
        const auto adapter = repository(id);
        if (!query.purpose.isEmpty()) {
            bool found = false;
            for (const auto &runtime : runtimes_) {
                const auto purposes = runtime.second->discoveryPurposes();
                const auto purpose = std::ranges::find(purposes, query.purpose, &ModelDiscoveryPurpose::key);
                if (purpose != purposes.end()) {
                    query.discovery_formats = purpose->formats;
                    found = true;
                    break;
                }
            }
            if (!found)
                throw std::invalid_argument{"Unsupported model discovery purpose."};
            LFLOG_DEBUG << "Model Hub searching runtime purpose " << qHash(query.purpose);
        }
        co_return co_await adapter->search(std::move(query), cancellation);
    }
    QCoro::Task<RepositoryModelDetails> details(RepositoryModelId id, std::stop_token cancellation) override
    {
        const auto adapter = repository(id.repository);
        auto result = co_await adapter->details(id, cancellation);
        if (!cancellation.stop_requested() && result.model.id == id) {
            // Concurrent previews must not evict each other's variants. Keep
            // recent manifests grouped by repository entry. Downloads still
            // resolve their exact manifest independently.
            auto packages = result.packages;
            std::erase_if(packages, [&id, &result](const auto &package) {
                return package.id.model != id || package.id.revision != result.revision || result.revision.isEmpty();
            });
            std::erase_if(fit_packages_, [&id](const auto &group) { return group.model.id == id; });
            if (!packages.empty())
                fit_packages_.push_front({result.model, std::move(packages), result.revision, {}, {}});
            if (fit_packages_.size() > 32)
                fit_packages_.pop_back();
        }
        co_return result;
    }
    QCoro::Task<ModelDownloadId> enqueueDownload(ModelPackageId package) override
    {
        return download_queue_.enqueue(std::move(package));
    }
    QCoro::Task<ModelDownloadId> enqueueDiscoveryDownload(ModelPackageId package,
        ModelFitRequest, bool) override
    {
        return enqueueNamedDownload(std::move(package), {});
    }
    QCoro::Task<ModelDownloadId> enqueueNamedDownload(ModelPackageId package, QString name) override
    {
        const auto adapter = repository(package.model.repository);
        auto manifest = co_await adapter->resolveDownload(package, {});
        if (manifest.package.id != package)
            throw std::invalid_argument{"The revision or package changed before installation."};
        const RepositoryModel *published = manifest.evidence && manifest.evidence->id == package.model
            ? &*manifest.evidence : nullptr;
        if (!published) {
            for (const auto &group : fit_packages_) {
                if (group.model.id == package.model && group.revision == package.revision) {
                    published = &group.model;
                    break;
                }
            }
        }
        ModelDescriptor evidence;
        evidence.name = (published && !published->name.isEmpty() ? published->name : manifest.package.name).left(256);
        evidence.name.remove(QChar::Null);
        if (!evidence.name.isValidUtf16())
            evidence.name.clear();
        evidence.metadata.insert("repository_name", adapter->info().name.left(128));
        if (published) {
            evidence.operations = published->advertised_operations;
            evidence.metadata.insert("advertised_operation_source", int(published->advertised_operation_source));
            evidence.metadata.insert("advertised_feature_source", int(published->advertised_feature_source));
            evidence.metadata.insert("architecture_source", int(published->architecture_source));
            if (published->architecture != ModelArchitecture::Unknown)
                evidence.metadata.insert("mixture_of_experts", published->architecture == ModelArchitecture::MixtureOfExperts);
        }
        const auto &layout = manifest.package.layout;
        if (layout.architecture.startsWith(u"image-"))
            evidence.metadata.insert("package_runtime", QStringLiteral("image"));
        else if (layout.architecture.contains(u"whisper", Qt::CaseInsensitive))
            evidence.metadata.insert("package_runtime", QStringLiteral("whisper"));
        else if (layout.format == u"gguf")
            evidence.metadata.insert("package_runtime", QStringLiteral("llama"));
        const auto reusable = co_await store_.reusableArtifacts();
        try {
            packages::validateDownloadAdmission(QFileInfo(store_.root()).absolutePath(), manifest,
                adapter->downloadPolicy(), reusable);
        } catch (const packages::TransferError &error) {
            LFLOG_DEBUG << "Model Hub download admission rejected: " << error.what();
            throw;
        }
        co_return co_await download_queue_.enqueue(std::move(package), std::move(name), std::move(evidence));
    }
    QCoro::Task<void> pauseDownload(ModelDownloadId job) override
    {
        return download_queue_.control(job, ModelDownloadStatus::State::Paused);
    }
    QCoro::Task<void> resumeDownload(ModelDownloadId job) override
    {
        return download_queue_.control(job, ModelDownloadStatus::State::Queued);
    }
    QCoro::Task<void> renameInstalledPackage(InstalledPackageId id, QString name) override
    {
        const auto binding = co_await store_.rename(id, std::move(name));
        if (events_) {
            emit events_->eventReceived(BackendEvent{BackendEvent::InstalledPackagesChanged{id}});
            if (binding)
                emit events_->eventReceived(BackendEvent{BackendEvent::ModelsChanged{binding->provider, *binding}});
        }
    }
    QCoro::Task<void> removeExternalPackage(InstalledPackageId id) override
    {
        co_await store_.removeExternal(id, models_);
        if (events_)
            emit events_->eventReceived(BackendEvent{BackendEvent::InstalledPackagesChanged{id}});
    }
    QCoro::Task<void> deleteDownloadAttempt(ModelDownloadId job) override
    {
        return download_queue_.removeAttempt(job);
    }
    QCoro::Task<void> deleteDownload(InstalledPackageId package) override
    {
        return download_queue_.remove(package);
    }
    QCoro::Task<void> cancelDownload(ModelDownloadId job) override
    {
        return download_queue_.control(job, ModelDownloadStatus::State::Cancelled);
    }
    QCoro::Task<ModelFitEstimate> estimateFit(std::variant<ModelPackageId, InstalledPackageId> package,
        ModelFitRequest request, std::stop_token cancellation) override
    {
        if (cancellation.stop_requested())
            throw std::runtime_error{"Model fit assessment was cancelled."};
        const auto runtime = request.runtime.isEmpty() ? runtimes_.begin() :
            std::ranges::find_if(runtimes_, [&request](const auto &entry) { return entry.first == request.runtime; });
        if (runtime == runtimes_.end()) {
            ModelFitEstimate result;
            result.ram.status = result.vram.status = ModelFitStatus::Unavailable;
            co_return result;
        }

        std::optional<ModelFitPackage> input;
        if (const auto *remote = std::get_if<ModelPackageId>(&package)) {
            for (const auto &group : fit_packages_) {
                const auto found = std::ranges::find(group.packages, *remote, &ModelPackage::id);
                if (found != group.packages.end()) {
                    input = ModelFitPackage{found->layout, {}, {}};
                    break;
                }
            }
            if (!input) {
                const auto adapter = repository(remote->model.repository);
                auto manifest = co_await adapter->resolveDownload(*remote, cancellation);
                if (manifest.package.id != *remote)
                    throw std::invalid_argument{"Model fit metadata does not match the requested revision and variant."};
                input = ModelFitPackage{std::move(manifest.package.layout), {}, {}};
            }
            const auto adapter = repository(remote->model.repository);
            input->read_prefix = [adapter, id = *remote](ModelPackageFile file, qsizetype limit,
                                     std::stop_token stop) {
                return adapter->artifactPrefix(id, std::move(file), limit, stop);
            };
        } else {
            input = co_await store_.resolveFit(std::get<InstalledPackageId>(package));
        }
        if (cancellation.stop_requested())
            throw std::runtime_error{"Model fit assessment was cancelled."};
        if (!input)
            co_return ModelFitEstimate{};
        co_return co_await runtime->second->estimateFit(std::move(*input), std::move(request), cancellation);
    }

private:
    std::shared_ptr<IModelRepository> repository(ModelRepositoryId id) const
    {
        const auto entry = std::ranges::find_if(adapters_, [id](const auto &candidate) {
            return candidate.first == id;
        });
        if (entry == adapters_.end()) {
            LFLOG_ERROR << "Unknown model repository " << id.value.toString().toStdString();
            throw std::invalid_argument{"Unknown model repository."};
        }
        return entry->second;
    }

    packages::Store store_;
    QPointer<IEventSource> events_;
    IModelService *models_;
    std::vector<std::pair<ModelRepositoryId, std::shared_ptr<IModelRepository>>> adapters_;
    std::vector<std::pair<QString, std::unique_ptr<ILocalModelRuntime>>> runtimes_;
    packages::DownloadQueue download_queue_;
    std::deque<RepositoryModelDetails> fit_packages_;
};

} // namespace

std::unique_ptr<IModelHub> make_model_hub(QString database_path, IEventSource *events, IModelService *models)
{
    std::vector<std::unique_ptr<IModelRepository>> adapters;
    adapters.push_back(repositories::make_hugging_face_repository());
    std::vector<std::unique_ptr<ILocalModelRuntime>> runtimes;
#ifdef GLORIOSUS_LOCAL_LLAMA
    runtimes.push_back(local_llama::make_fit_runtime(
        [path = database_path](std::optional<InstalledPackageId> id) -> QCoro::Task<local_llama::FitLoadDefaults> {
            co_return co_await storage::database_task(path, "read llama.cpp fit options", storage::Access::Read,
                [id](storage::Database &db) {
                    local_llama::FitLoadDefaults result;
                    auto row = db.prepare(R"sql(
                        SELECT p.enabled, p.options, l.options
                        FROM provider_config p
                        LEFT JOIN local_model l ON l.provider_id = p.id AND l.package_id = ?
                        WHERE p.type = 'local-llama'
                    )sql", id ? std::optional{packages::key(*id)} : std::nullopt);
                    if (row.next()) {
                        result.enabled = row.integer(0) != 0;
                        result.provider = catalog::decode_options(row.text(1));
                        if (!row.isNull(2))
                            result.model = catalog::decode_options(row.text(2));
                    }
                    return result;
                });
        }));
#endif
    if (auto image = image_generation::make_fit_runtime())
        runtimes.push_back(std::move(image));
    return make_model_hub(std::move(database_path), std::move(adapters), events, models, std::move(runtimes));
}

std::unique_ptr<IModelHub> make_model_hub(QString database_path,
    std::vector<std::unique_ptr<IModelRepository>> adapters, IEventSource *events, IModelService *models,
    std::vector<std::unique_ptr<ILocalModelRuntime>> runtimes)
{
    return std::make_unique<ModelHub>(std::move(database_path), std::move(adapters), events, models, std::move(runtimes));
}

} // namespace gloriosus
