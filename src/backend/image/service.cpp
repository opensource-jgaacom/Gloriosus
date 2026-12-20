#include "service.h"

#include "package.h"
#include "fit_memory.h"
#include "weight_metadata.h"
#include "../execution/execution_registry.h"
#include "../models/package_store.h"

#include <gloriosus/localinferenceadmission.h>
#include <gloriosus/logging.h>

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QScopeGuard>
#include <QThreadPool>
#include <QTimer>
#include <QtConcurrentRun>
#include <QCoroFuture>

#include <atomic>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <thread>

#ifdef GLORIOSUS_LOCAL_IMAGE
#include <stable-diffusion.h>
#include <ggml-backend.h>
#endif

namespace gloriosus::image_generation {
namespace {

QString label(const char *text)
{
    return QCoreApplication::translate("ImageGeneration", text);
}

struct LayoutAssessment {
    ModelPackageStatus status = ModelPackageStatus::Ready;
    QString reason;
};

LayoutAssessment assess_layout(const ModelPackageLayout &layout)
{
    using Status = ModelPackageStatus;
    if (layout.architecture == u"image-unsupported")
        return {Status::UnsupportedArchitecture, label("This installed image package has no supported architecture recorded. Reassess it in the Model Hub.")};
    const auto *arch = architecture(layout.architecture);
    if (!arch)
        return {Status::UnknownArchitecture,
            label("The diffusion weights were found, but their text-to-image architecture is unknown.")};
    const bool indexed = layout.format == u"safetensors-index";
    if (layout.format != u"gguf" && layout.format != u"safetensors" && !indexed)
        return {Status::UnsupportedLayout, label("The image provider cannot load this package format.")};
    if (layout.runtime_requirement == ModelPackageLayout::RuntimeRequirement::ExternalModification)
        return {Status::UnsupportedLayout, label("This package requires a modified runtime.")};
    const auto checkpoints = std::ranges::count(layout.files, QStringLiteral("weights"), &ModelPackageFile::role);
    const auto denoisers = std::ranges::count(layout.files, QStringLiteral("denoiser"), &ModelPackageFile::role);
    if (checkpoints + denoisers != 1 || (checkpoints && !arch->checkpoint))
        return {Status::UnsupportedLayout, label("The image provider requires one checkpoint or standalone denoiser.")};
    const auto roles = required_components(*arch, checkpoints != 0);
    for (const auto &role : roles) {
        if (std::ranges::count(layout.files, role, &ModelPackageFile::role) != 1) {
            const auto component = role == u"llm" ? arch->encoders.value(0, role) : role;
            return {Status::ComponentsRequired,
                label("%1 requires a compatible %2 component. Check the repository files or choose a complete variant.")
                    .arg(QString::fromLatin1(arch->runtime_name), component)};
        }
    }
    const auto shards = std::ranges::count(layout.files, QStringLiteral("weight-shard"), &ModelPackageFile::role);
    if ((indexed != (shards > 0)) || layout.files.size() != size_t(roles.size() + shards) + 1)
        return {Status::UnsupportedLayout, label("The image provider does not support this combination of components.")};
    return {};
}

constexpr qsizetype max_index_bytes = 4 * 1024 * 1024;

bool valid_shard_index(const ModelPackageLayout &layout, const QByteArray &data)
{
    if (data.isEmpty() || data.size() > max_index_bytes)
        return false;
    const auto map = QJsonDocument::fromJson(data).object().value("weight_map").toObject();
    const auto directory = QFileInfo(layout.files.front().relative_path).path();
    QSet<QString> shards;
    for (const auto &file : layout.files) {
        if (file.role == u"weight-shard" && QFileInfo(file.relative_path).path() == directory)
            shards.insert(QFileInfo(file.relative_path).fileName());
    }
    QSet<QString> used;
    for (auto it = map.begin(); it != map.end(); ++it) {
        const auto shard = it.value().toString();
        if (!shards.contains(shard))
            return false;
        used.insert(shard);
    }
    return !used.empty() && used == shards;
}

using Publish = std::function<void(Progress)>;

class Provider {
public:
    virtual ~Provider() = default;
    virtual ModelFitRuntime info() const = 0;
    virtual Result generate(const Request &, const ModelFitPackage &, const ExecutionContext &, const Publish &) = 0;
    virtual bool modelLoaded() const = 0;
    virtual void unload() = 0;
};

#ifdef GLORIOSUS_LOCAL_IMAGE
QImage copy_frame(const sd_tensor_t *tensor)
{
    if (!tensor || sd_tensor_type(tensor) != SD_TENSOR_U8 || sd_tensor_rank(tensor) != 3)
        return {};
    const auto channels = sd_tensor_dim(tensor, 0);
    const auto width = sd_tensor_dim(tensor, 1);
    const auto height = sd_tensor_dim(tensor, 2);
    if ((channels != 3 && channels != 4) || width < 1 || height < 1 || width > max_image_side || height > max_image_side ||
        width * height > max_image_pixels || size_t(width * height * channels) != sd_tensor_byte_size(tensor) || !sd_tensor_data(tensor))
        return {};
    return QImage(static_cast<const uchar *>(sd_tensor_data(tensor)), int(width), int(height), width * channels,
        channels == 3 ? QImage::Format_RGB888 : QImage::Format_RGBA8888).copy();
}

class Diffusion final : public Provider {
public:
    ModelFitRuntime info() const override
    {
        // The shared GGML target registers the configured static backends.
        ModelFitRuntime result{"stable-diffusion", "Stable Diffusion"};
        int preferred_priority = 0;
        for (size_t i = 0; i < ggml_backend_dev_count(); ++i) {
            auto device = ggml_backend_dev_get(i);
            const auto type = ggml_backend_dev_type(device);
            if (type != GGML_BACKEND_DEVICE_TYPE_CPU && type != GGML_BACKEND_DEVICE_TYPE_GPU &&
                type != GGML_BACKEND_DEVICE_TYPE_IGPU)
                continue;
            const auto registry = ggml_backend_dev_backend_reg(device);
            if (registry && QByteArrayView(ggml_backend_reg_name(registry)) == "RPC")
                continue;
            size_t free = 0, total = 0;
            ggml_backend_dev_memory(device, &free, &total);
            const auto name = QString::fromUtf8(ggml_backend_dev_name(device));
            result.devices.push_back({name, name, type == GGML_BACKEND_DEVICE_TYPE_IGPU,
                type != GGML_BACKEND_DEVICE_TYPE_CPU && total ? std::optional<quint64>{total} : std::nullopt,
                type == GGML_BACKEND_DEVICE_TYPE_CPU});
            if (type == GGML_BACKEND_DEVICE_TYPE_CPU && total)
                result.ram_bytes = total;
            const int priority = type == GGML_BACKEND_DEVICE_TYPE_GPU ? 3 :
                type == GGML_BACKEND_DEVICE_TYPE_IGPU ? 2 : 1;
            if (priority > preferred_priority) {
                preferred_priority = priority;
                result.default_device = name;
            }
        }
        return result;
    }

    Result generate(const Request &request, const ModelFitPackage &package,
        const ExecutionContext &execution, const Publish &publish) override
    {
        if (execution.cancellation.stop_requested())
            return {.cancelled = true};

        // Components, including the decoder, load lazily during generation.
        // Already-resident chat contexts do not need admission to keep running.
        std::unique_lock load_lock(local_model_load_memory, std::defer_lock);
        while (!load_lock.try_lock_for(std::chrono::milliseconds(20))) {
            if (execution.cancellation.stop_requested())
                return {.cancelled = true};
        }
        if (execution.cancellation.stop_requested())
            return {.cancelled = true};

        QStringList paths;
        QList<QDateTime> modified;
        QList<qint64> sizes;
        for (const auto &path : package.local_paths) {
            const QFileInfo file(path);
            if (!file.isFile() || !file.isReadable() || file.size() <= 0 || file.canonicalFilePath().isEmpty()) {
                unload();
                return {.error = label("The required %1 file is missing or unreadable. Restore it or reinstall the model.")
                    .arg(package.layout.files[size_t(paths.size())].role)};
            }
            paths.append(file.canonicalFilePath());
            modified.append(file.lastModified());
            sizes.append(file.size());
        }

        if (package.layout.format == u"safetensors-index") {
            QFile index(paths.front());
            if (!index.open(QIODevice::ReadOnly) ||
                !valid_shard_index(package.layout, index.read(max_index_bytes + 1)))
                return {.error = label("The weight index does not match the installed shards. Reinstall the package.")};
        }

        // This provider alone owns the cached context. Retain one model/device combination.
        if (!context_ || model_ != request.model || device_ != request.device ||
            paths_ != paths || modified_ != modified || sizes_ != sizes) {
            unload();
            // The upstream debug log can include generated scripts containing prompts.
            sd_set_log_callback([](sd_log_level_t, const char *, void *) {}, nullptr, false);
            auto options = Options(sd_ctx_opt_create(), sd_opt_free);
            if (!options)
                return failure(SD_STATUS_OUT_OF_MEMORY);
            if (auto status = sd_opt_set_string(options.get(), "backend", request.device.toUtf8().constData());
                status != SD_STATUS_OK)
                return failure(status);
            for (qsizetype i = 0; i < paths.size(); ++i) {
                const auto role = package.layout.files[size_t(i)].role;
                if (role == u"weight-shard")
                    continue; // Resolved from the validated index under the file allowlist.
                const auto component = std::ranges::find(components, role, &Component::role);
                if (component == components.end())
                    return {.error = label("Unrecognized image model component.")};
                const auto status = sd_opt_set_string(options.get(), component->option, paths[i].toUtf8().constData());
                if (status != SD_STATUS_OK)
                    return failure(status);
            }
            sd_ctx_t *raw = nullptr;
            if (auto status = sd_ctx_create(options.get(), &raw); status != SD_STATUS_OK)
                return failure(status);
            paths_ = std::move(paths);
            modified_ = std::move(modified);
            sizes_ = std::move(sizes);
            context_.reset(raw);
            const auto status = sd_ctx_set_file_access_callback(raw, [](const char *path, sd_dgl_file_access_t access,
                void *data) noexcept {
                if (access != SD_DGL_FILE_READ_MODEL || !path)
                    return false;
                try {
                    const auto canonical = QFileInfo(QString::fromUtf8(path)).canonicalFilePath();
                    return static_cast<const QStringList *>(data)->contains(canonical);
                } catch (...) {
                    return false;
                }
            }, &paths_);
            if (status != SD_STATUS_OK) {
                unload();
                return failure(status);
            }
            const auto &expected = architecture(package.layout.architecture)->runtime_name;
            const QByteArrayView detected(sd_get_model_version_name(raw));
            if (detected != expected || !sd_ctx_supports_image_generation(raw)) {
                unload();
                return {.error = detected == "Unknown"
                    ? label("Could not read the image checkpoint. Check the weights and required components.")
                    : label("The image checkpoint does not match the supported model family in its catalog entry.")};
            }
            device_ = request.device;
            model_ = request.model;
            loaded_.store(true, std::memory_order_relaxed);
        }

        auto options = Options(sd_img_gen_opt_create(), sd_opt_free);
        if (!options)
            return failure(SD_STATUS_OUT_OF_MEMORY);
        auto render_size = request.size;
        if (architecture(package.layout.architecture)->alignment == 16) {
            if (render_size.width() == 1080)
                render_size.setWidth(1088);
            if (render_size.height() == 1080)
                render_size.setHeight(1088);
        }
        for (const auto status : {
            sd_opt_set_string(options.get(), "prompt", request.prompt.toUtf8().constData()),
            sd_opt_set_int(options.get(), "width", render_size.width()),
            sd_opt_set_int(options.get(), "height", render_size.height()),
            sd_opt_set_int(options.get(), "seed", -1),
            sd_opt_set_bool(options.get(), "vae_tiling.enabled", true)
        }) {
            if (status != SD_STATUS_OK)
                return failure(status);
        }

        const auto &arch = *architecture(package.layout.architecture);
        const int steps = request.steps ? request.steps : arch.steps;
        for (const auto status : {
            sd_opt_set_string(options.get(), "sample.method", arch.sampler),
            sd_opt_set_int(options.get(), "sample.steps", steps),
            sd_opt_set_float(options.get(), "sample.guidance.txt_cfg", arch.cfg),
            sd_opt_set_float(options.get(), "sample.guidance.distilled_guidance", arch.guidance)
        }) {
            if (status != SD_STATUS_OK)
                return failure(status);
        }
        if (arch.custom_schedule) {
            // Fixed sigma schedule published with Qwen Image 2.1 Turbo.
            constexpr float sigmas[]{1.f, .978453f, .95418f, .926626f, .89508f,
                .845148f, .704534f, .414568f, 0.f};
            const auto status = sd_opt_set_floats(options.get(), "sample.sigmas", sigmas, std::size(sigmas));
            if (status != SD_STATUS_OK)
                return failure(status);
        }

        auto *ctx = context_.get();
        struct CallbackData {
            sd_ctx_t *ctx;
            const ExecutionContext &execution;
            const Publish &publish;
        } data{ctx, execution, publish};
        const int preview_interval = steps <= 8 ? 2 : 8;
        const sd_progress_options_t progress_options{false, {"vae", preview_interval, true, false}};
        auto status = sd_ctx_set_progress_callback(ctx, [](const sd_generation_progress_t *event,
            void *opaque) noexcept {
            const auto &data = *static_cast<const CallbackData *>(opaque);
            if (data.execution.cancellation.stop_requested()) {
                sd_cancel_generation(data.ctx, SD_CANCEL_ALL);
                return;
            }
            try {
                Progress value;
                const QByteArrayView stage(event->stage);
                if (stage == "sampling") {
                    value.stage = Progress::Stage::Sampling;
                    if (const auto *sampling = static_cast<const sd_sampling_progress_t *>(event->stage_data);
                        sampling && sampling->denoised.frame_count > 0 && sampling->denoised.frames)
                        value.preview = copy_frame(sampling->denoised.frames[0]);
                } else if (stage == "vae_decode") {
                    value.stage = Progress::Stage::Decoding;
                } else if (stage == "preparing") {
                    value.stage = Progress::Stage::Preparing;
                } else if (stage != "loading") {
                    return;
                }
                value.completed = event->completed;
                value.total = event->total;
                data.publish(std::move(value));
            } catch (...) {
                // Allocation failure in a preview does not invalidate the completed image.
            }
        }, &data, &progress_options);
        if (status != SD_STATUS_OK)
            return failure(status);
        const auto clear = qScopeGuard([ctx] { sd_ctx_set_progress_callback(ctx, nullptr, nullptr, nullptr); });

        // The C API may lock its context during a model probe. Deliver stop
        // from a separate thread so the registry and UI never wait on that lock.
        std::mutex cancel_mutex;
        std::condition_variable_any cancel_ready;
        std::stop_callback notify(execution.cancellation, [&] {
            const std::lock_guard lock(cancel_mutex);
            cancel_ready.notify_one();
        });
        const std::jthread cancel([&](std::stop_token idle) {
            std::unique_lock lock(cancel_mutex);
            if (cancel_ready.wait(lock, idle, [&] { return execution.cancellation.stop_requested(); })) {
                lock.unlock();
                sd_cancel_generation(ctx, SD_CANCEL_ALL);
            }
        });
        if (execution.cancellation.stop_requested())
            return {.cancelled = true};
        sd_result_t *raw = nullptr;
        status = sd_generate_image(ctx, options.get(), &raw);
        const std::unique_ptr<sd_result_t, decltype(&sd_result_free)> result(raw, sd_result_free);
        if (execution.cancellation.stop_requested() || status == SD_STATUS_CANCELLED)
            return {.cancelled = true};
        if (status != SD_STATUS_OK)
            return failure(status);
        auto image = copy_frame(sd_result_get_image(result.get(), 0));
        if (image.isNull() || image.size() != render_size)
            return {.error = label("The image provider returned an invalid image or could not allocate its pixels.")};
        if (render_size != request.size) {
            image = image.copy((render_size.width() - request.size.width()) / 2,
                (render_size.height() - request.size.height()) / 2, request.size.width(), request.size.height());
            if (image.isNull())
                return failure(SD_STATUS_OUT_OF_MEMORY);
        }
        return {.image = std::move(image)};
    }

    bool modelLoaded() const override
    {
        return loaded_.load(std::memory_order_relaxed);
    }

    void unload() override
    {
        context_.reset();
        loaded_.store(false, std::memory_order_relaxed);
        paths_.clear();
        modified_.clear();
        sizes_.clear();
        device_.clear();
        model_ = {};
    }

private:
    using Options = std::unique_ptr<sd_opt_t, decltype(&sd_opt_free)>;

    static Result failure(sd_status_t status)
    {
        LFLOG_DEBUG << "Local image provider returned status " << int(status);
        switch (status) {
        case SD_STATUS_OUT_OF_MEMORY:
            return {.error = label("Image generation ran out of memory. Use smaller dimensions or free model memory.")};
        case SD_STATUS_INVALID_ARGUMENT:
        case SD_STATUS_OUT_OF_RANGE:
        case SD_STATUS_UNSUPPORTED:
            return {.error = label("The image provider rejected the model or generation settings.")};
        case SD_STATUS_LOAD_FAILED:
            return {.error = label("Could not load the image model. Check its weights, required components and available memory.")};
        default:
            return {.error = label("Image generation failed. Check the model components and available device memory.")};
        }
    }

    QStringList paths_;
    QList<QDateTime> modified_;
    QList<qint64> sizes_;
    InstalledPackageId model_;
    QString device_;
    std::unique_ptr<sd_ctx_t, decltype(&sd_ctx_free)> context_{nullptr, sd_ctx_free};
    std::atomic_bool loaded_ = false;
};
#endif

class ImageService final : public Service {
public:
    ImageService(QString database, execution::Registry &executions)
        : store_(std::move(database)), executions_(executions)
    {
        worker_.setMaxThreadCount(1);
        worker_.setExpiryTimeout(-1);
#ifdef GLORIOSUS_LOCAL_IMAGE
        provider_ = std::make_unique<Diffusion>();
#endif
    }

    QCoro::Task<std::vector<Model>> models() override
    {
        const auto packages = co_await store_.installedPackages();
        ModelFitRuntime devices;
        if (provider_ && std::ranges::any_of(packages, [](const auto &package) {
                return package.layout.architecture.startsWith(u"image-");
            })) {
            const auto future = QtConcurrent::run(&worker_, [this] { return provider_->info(); });
            devices = co_await future;
        }
        std::vector<Model> result;
        for (const auto &package : packages) {
            const auto &family = package.layout.architecture;
            if (!family.startsWith(u"image-"))
                continue;
            Model model{package.id, installed_package_label(package, packages)};
            const auto *arch = architecture(family);
            const int side = arch ? arch->side : 1024;
            model.defaults = {side, side};
            model.default_steps = arch ? arch->steps : 0;
            model.fixed_steps = arch && arch->custom_schedule;
            model.minimum = 256;
            model.maximum = max_image_side;
            model.alignment = arch ? arch->alignment : 16;
            model.unavailable = assess_layout(package.layout).reason;
            if (model.unavailable.isEmpty() && !package.available)
                model.unavailable = label("One or more required model files are missing.");
            if (model.unavailable.isEmpty() && devices.devices.empty())
                model.unavailable = label("No local image backend is available in this build.");
            for (const auto &device : devices.devices)
                model.devices.append(device.key);
            model.default_device = devices.default_device;
            result.push_back(std::move(model));
        }
        co_return result;
    }

    QCoro::Task<Result> generate(Request request, std::stop_token stop) override
    {
        if (running_)
            co_return Result{.error = label("An image job is already running.")};
        running_ = true;
        const auto finish = qScopeGuard([this] {
            const std::lock_guard lock(progress_mutex_);
            progress_ = {};
            running_ = false;
        });
        const auto catalog = co_await models();
        if (stop.stop_requested())
            co_return Result{.cancelled = true};
        const auto model = std::ranges::find(catalog, request.model, &Model::id);
        if (model == catalog.end())
            co_return Result{.error = label("Select an installed image model.")};
        if (!model->unavailable.isEmpty())
            co_return Result{.error = model->unavailable};
        if (request.device.isEmpty())
            request.device = model->default_device;
        if (request.steps < 0 || request.steps > max_sampling_steps ||
            (model->fixed_steps && request.steps && request.steps != model->default_steps))
            co_return Result{.error = label("This model does not support the requested sampling step count.")};
        if (request.prompt.trimmed().isEmpty() || request.prompt.toUtf8().size() > 32768 ||
            request.prompt.contains(QChar::Null) || !model->supportsSize(request.size) ||
            !model->devices.contains(request.device))
            co_return Result{.error = label("Check the prompt, generation dimensions and device.")};

        const auto package = co_await store_.resolveFit(request.model);
        if (stop.stop_requested())
            co_return Result{.cancelled = true};
        if (!package || package->local_paths.size() != qsizetype(package->layout.files.size()))
            co_return Result{.error = label("The image model or its required components are missing.")};
        if (const auto error = assess_layout(package->layout).reason; !error.isEmpty())
            co_return Result{.error = error};

        const ModelId id{{QUuid(QStringLiteral("{fa38377b-c3c5-430d-8a5e-bcadb2dfaf84}"))},
            request.model.value.toString(QUuid::WithoutBraces)};
        execution::Policy policy;
        policy.models = {id};
        policy.purpose = execution::Purpose::Image;
        policy.storage = StoragePolicy::MemoryOnly;
        policy.suppress_content_logging = true;
        policy.budget.duration = std::chrono::hours(1);
        policy.budget.response_bytes = max_image_response_bytes;
        const auto execution_id = executions_.registerExecution(std::move(policy));
        const auto retire = qScopeGuard([this, execution_id] { executions_.retire(execution_id); });
        auto lease = executions_.acquire(execution_id, id);
        lease.charge(InferenceId{QUuid::createUuid()}, 1);
        const ExecutionContext context{execution_id, lease.cancellation(), lease.deadline()};
        QTimer cancellation_poll;
        QObject::connect(&cancellation_poll, &QTimer::timeout, &cancellation_poll,
            [this, execution_id, stop, deadline = *context.deadline] {
                if (stop.stop_requested() || std::chrono::steady_clock::now() >= deadline)
                    executions_.cancel(execution_id);
            });
        cancellation_poll.start(40);
        const auto outcome = QtConcurrent::run(&worker_, [this, &request, &package, context] {
            try {
                auto result = provider_->generate(request, *package, context, [this](Progress value) {
                    const std::lock_guard lock(progress_mutex_);
                    if (value.preview.isNull())
                        value.preview = progress_.preview;
                    progress_ = std::move(value);
                });
                if (!result.error.isEmpty())
                    provider_->unload();
                return result;
            } catch (const std::exception &) {
                provider_->unload();
                throw;
            }
        });
        auto result = co_await outcome;
        if (stop.stop_requested())
            co_return Result{.cancelled = true};
        if (context.cancellation.stop_requested())
            co_return Result{.error = label("Image generation reached its execution time limit.")};
        co_return result;
    }

    Progress progress() const override
    {
        const std::lock_guard lock(progress_mutex_);
        return progress_;
    }

    bool modelLoaded() const override
    {
        return provider_ && provider_->modelLoaded();
    }

    QCoro::Task<void> unload() override
    {
        if (running_ || !provider_)
            co_return;
        const auto future = QtConcurrent::run(&worker_, [this] { provider_->unload(); });
        co_await future;
    }

private:
    packages::Store store_;
    execution::Registry &executions_;
    std::unique_ptr<Provider> provider_;
    mutable std::mutex progress_mutex_;
    Progress progress_;
    QThreadPool worker_;
    bool running_ = false;
};

#ifdef GLORIOSUS_LOCAL_IMAGE
class ImageFit final : public ILocalModelRuntime {
public:
    QString key() const override { return "stable-diffusion"; }
    std::vector<ModelDiscoveryPurpose> discoveryPurposes() const override
    {
        return {{"image-generation", label("Image generation"), {"gguf", "safetensors", "safetensors-index"}}};
    }
    QCoro::Task<ModelFitRuntime> info() const override
    {
        const auto future = QtConcurrent::run([] { return Diffusion{}.info(); });
        auto result = co_await future;
        result.discovery_purposes = discoveryPurposes();
        const QJsonObject pixels{{"type", "integer"}, {"minimum", 256}, {"maximum", max_image_side}};
        result.workload_parameters = {
            {"width", label("Width (pixels)"), {}, pixels, {}, {}, Support::Supported},
            {"height", label("Height (pixels)"), {}, pixels, {}, {}, Support::Supported}
        };
        co_return result;
    }
    QCoro::Task<ModelFitEstimate> estimateFit(ModelFitPackage package, ModelFitRequest request,
        std::stop_token stop) override
    {
        ModelFitEstimate result;
        result.device = request.device;
        const auto layout = assess_layout(package.layout);
        result.compatibility_reason = layout.reason;
        result.package_status = layout.status;
        if (stop.stop_requested() || result.installation_blocked())
            co_return result;
        const auto &arch = *architecture(package.layout.architecture);
        if (request.inspect_remote && package.read_prefix) {
            const bool indexed = package.layout.format == u"safetensors-index";
            const auto &primary = package.layout.files.front();
            const auto prefix = co_await package.read_prefix(primary, indexed ? max_index_bytes : 1024 * 1024, stop);
            if (stop.stop_requested())
                co_return result;
            if (indexed && !valid_shard_index(package.layout, prefix)) {
                result.package_status = ModelPackageStatus::UnsupportedLayout;
                result.inspection_retryable = prefix.isEmpty();
                result.compatibility_reason = label("Could not verify that the safetensors index references the listed shards.");
                co_return result;
            }
            if (!indexed) {
                const auto metadata = inspect_weights(prefix);
                if (metadata.encoder || (metadata.architecture && metadata.architecture->runtime_name != arch.runtime_name)) {
                    result.package_status = metadata.encoder ? ModelPackageStatus::UnsupportedLayout
                        : ModelPackageStatus::UnknownArchitecture;
                    result.compatibility_reason = metadata.encoder
                        ? label("The selected weight file identifies itself as a text encoder.")
                        : label("The weight file and repository metadata disagree about the image architecture.");
                    co_return result;
                }
            }
        }
        result.compatibility = Support::Supported;
        result.compatibility_reason = label("The provider supports the catalog layout. The files are verified at load time.");

        constexpr quint64 mib = 1024 * 1024;
        const auto maximum = max_image_side;
        const auto width = std::clamp(request.workload.value("width").toInt(arch.side), 256, maximum);
        const auto height = std::clamp(request.workload.value("height").toInt(arch.side), 256, maximum);
        const auto demand = estimate_memory(package.layout, width, height);
        if (!demand)
            co_return result;
        const auto future = QtConcurrent::run([] { return Diffusion{}.info(); });
        const auto hardware = co_await future;
        if (stop.stop_requested())
            co_return result;
        result.device = request.device.isEmpty() ? hardware.default_device : request.device;
        result.workload = {{"width", width}, {"height", height}};
        const auto classify = [](quint64 demand, std::optional<quint64> capacity, quint64 reserve) {
            ModelMemoryFit fit;
            fit.required_bytes = demand;
            if (capacity) {
                const auto budget = *capacity - std::min(*capacity, reserve);
                fit.budget_bytes = budget;
                fit.status = demand > budget ? ModelFitStatus::Exceeds
                    : demand > budget - budget / 5 ? ModelFitStatus::Tight : ModelFitStatus::Fits;
            }
            return fit;
        };
        result.ram = classify(demand->host_staging + demand->resident_and_workspace, hardware.ram_bytes, 2048 * mib);
        const auto gpu = std::ranges::find(hardware.devices, result.device, &ModelFitRuntime::Device::key);
        if (gpu != hardware.devices.end() && !gpu->cpu) {
            result.vram = classify(demand->resident_and_workspace, gpu->vram_bytes, 512 * mib);
            result.gpu_host_ram = classify(demand->host_staging, hardware.ram_bytes, 2048 * mib);
            if (gpu->shared_memory)
                result.gpu_shared_memory = classify(demand->host_staging + demand->resident_and_workspace, hardware.ram_bytes, 2048 * mib);
        }
        result.memory_reason = label("Approximate peak memory based on all selected weights, transient loading, image dimensions and tiled decoding. Precision conversion and backend buffers can change actual usage.");
        co_return result;
    }
};
#endif

} // namespace

std::unique_ptr<Service> make_service(QString database, execution::Registry &executions)
{
    return std::make_unique<ImageService>(std::move(database), executions);
}

std::unique_ptr<ILocalModelRuntime> make_fit_runtime()
{
#ifdef GLORIOSUS_LOCAL_IMAGE
    return std::make_unique<ImageFit>();
#else
    return {};
#endif
}

} // namespace gloriosus::image_generation
