#include "service.h"

#include "package.h"
#include "../execution/execution_registry.h"
#include "../models/package_store.h"

#include <gloriosus/localinferenceadmission.h>
#include <gloriosus/logging.h>

#include <QCoreApplication>
#include <QFileInfo>
#include <QScopeGuard>
#include <QThreadPool>
#include <QTimer>
#include <QtConcurrentRun>
#include <QCoroFuture>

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

QString layout_error(const ModelPackageLayout &layout)
{
    const auto roles = required_roles(layout.architecture);
    if (roles.empty() || (layout.format != u"gguf" && layout.format != u"safetensors"))
        return label("This image model family or package format is unsupported.");
    for (const auto &role : roles) {
        if (std::ranges::count(layout.files, role, &ModelPackageFile::role) != 1)
            return label("Missing or ambiguous required model component: %1").arg(role);
    }
    if (layout.files.size() != size_t(roles.size()) ||
        layout.runtime_requirement == ModelPackageLayout::RuntimeRequirement::ExternalModification)
        return label("This image model requires an unsupported package layout or runtime modification.");
    return {};
}

using Publish = std::function<void(Progress)>;

class Provider {
public:
    virtual ~Provider() = default;
    virtual ModelFitRuntime info() const = 0;
    virtual Result generate(const Request &, const ModelFitPackage &, const ExecutionContext &, const Publish &) = 0;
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
    if ((channels != 3 && channels != 4) || width < 1 || height < 1 || width > 1536 || height > 1536 ||
        size_t(width * height * channels) != sd_tensor_byte_size(tensor) || !sd_tensor_data(tensor))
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
                total ? std::optional<quint64>{total} : std::nullopt});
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
                return {.error = label("A required image model file is missing or unreadable.")};
            }
            paths.append(file.canonicalFilePath());
            modified.append(file.lastModified());
            sizes.append(file.size());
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
                const char *key = role == u"weights" ? "model_path" :
                    role == u"denoiser" ? "diffusion_model_path" : role == u"clip-l" ? "clip_l_path" :
                    role == u"t5-xxl" ? "t5xxl_path" : "vae_path";
                const auto status = sd_opt_set_string(options.get(), key, paths[i].toUtf8().constData());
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
            const auto &family = package.layout.architecture;
            const auto expected = is_flux(family) ? QByteArrayView("Flux") :
                family == u"image-sd1" ? QByteArrayView("SD 1.x") :
                family == u"image-sd2" ? QByteArrayView("SD 2.x") : QByteArrayView("SDXL");
            const QByteArrayView detected(sd_get_model_version_name(raw));
            if (detected != expected) {
                unload();
                return {.error = detected == "Unknown"
                    ? label("Could not read the image checkpoint. Check the weights and required components.")
                    : label("The image checkpoint does not match the supported model family in its catalog entry.")};
            }
            device_ = request.device;
            model_ = request.model;
        }

        auto options = Options(sd_img_gen_opt_create(), sd_opt_free);
        if (!options)
            return failure(SD_STATUS_OUT_OF_MEMORY);
        for (const auto status : {
            sd_opt_set_string(options.get(), "prompt", request.prompt.toUtf8().constData()),
            sd_opt_set_int(options.get(), "width", request.size.width()),
            sd_opt_set_int(options.get(), "height", request.size.height()),
            sd_opt_set_int(options.get(), "seed", -1),
            sd_opt_set_bool(options.get(), "vae_tiling.enabled", true)
        }) {
            if (status != SD_STATUS_OK)
                return failure(status);
        }

        if (is_flux(package.layout.architecture)) {
            const bool schnell = package.layout.architecture == u"image-flux-schnell";
            for (const auto status : {
                sd_opt_set_int(options.get(), "sample.steps", schnell ? 4 : 20),
                sd_opt_set_float(options.get(), "sample.guidance.txt_cfg", 1.0),
                sd_opt_set_float(options.get(), "sample.guidance.distilled_guidance", schnell ? 1.0 : 3.5)
            }) {
                if (status != SD_STATUS_OK)
                    return failure(status);
            }
        }

        auto *ctx = context_.get();
        struct CallbackData {
            sd_ctx_t *ctx;
            const ExecutionContext &execution;
            const Publish &publish;
        } data{ctx, execution, publish};
        const int preview_interval = package.layout.architecture == u"image-flux-schnell" ? 2 : 8;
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
        if (image.isNull() || image.size() != request.size)
            return {.error = label("The image provider returned an invalid image or could not allocate its pixels.")};
        return {.image = std::move(image)};
    }

    void unload() override
    {
        context_.reset();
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
            Model model{package.id, package.name};
            const int side = family == u"image-sd1" || family == u"image-sd2" ? 512 : 1024;
            model.defaults = {side, side};
            model.minimum = 256;
            model.maximum = side == 512 ? 1024 : 1536;
            model.alignment = is_flux(family) ? 16 : 8;
            model.unavailable = layout_error(package.layout);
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
        const auto valid_side = [&model](int size) {
            return size >= model->minimum && size <= model->maximum && size % model->alignment == 0;
        };
        if (request.prompt.trimmed().isEmpty() || request.prompt.toUtf8().size() > 32768 ||
            request.prompt.contains(QChar::Null) || !valid_side(request.size.width()) ||
            !valid_side(request.size.height()) || !model->devices.contains(request.device))
            co_return Result{.error = label("Check the prompt, generation dimensions and device.")};

        const auto package = co_await store_.resolveFit(request.model);
        if (stop.stop_requested())
            co_return Result{.cancelled = true};
        if (!package || package->local_paths.size() != qsizetype(package->layout.files.size()))
            co_return Result{.error = label("The image model or its required components are missing.")};
        if (const auto error = layout_error(package->layout); !error.isEmpty())
            co_return Result{.error = error};

        const ModelId id{{QUuid(QStringLiteral("{fa38377b-c3c5-430d-8a5e-bcadb2dfaf84}"))},
            request.model.value.toString(QUuid::WithoutBraces)};
        execution::Policy policy;
        policy.models = {id};
        policy.purpose = execution::Purpose::Image;
        policy.storage = StoragePolicy::MemoryOnly;
        policy.suppress_content_logging = true;
        policy.budget.duration = std::chrono::hours(1);
        policy.budget.response_bytes = 16 * 1024 * 1024;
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
        return {{"image-generation", label("Image generation"), {"gguf", "safetensors"}}};
    }
    QCoro::Task<ModelFitRuntime> info() const override
    {
        const auto future = QtConcurrent::run([] { return Diffusion{}.info(); });
        auto result = co_await future;
        result.discovery_purposes = discoveryPurposes();
        co_return result;
    }
    QCoro::Task<ModelFitEstimate> estimateFit(ModelFitPackage package, ModelFitRequest request,
        std::stop_token stop) override
    {
        ModelFitEstimate result;
        result.device = request.device;
        result.compatibility_reason = layout_error(package.layout);
        if (stop.stop_requested())
            co_return result;
        if (!result.compatibility_reason.isEmpty()) {
            result.compatibility = Support::Unsupported;
            co_return result;
        }
        // The manifest describes a supported layout. Runtime compatibility is
        // established only after probing the installed checkpoint.
        quint64 bytes = 0;
        for (const auto &file : package.layout.files) {
            if (!file.bytes || *file.bytes > std::numeric_limits<quint64>::max() - bytes) {
                bytes = 0;
                break;
            }
            bytes += *file.bytes;
        }
        if (bytes) {
            result.ram.known_bytes = bytes;
            result.vram.known_bytes = bytes;
        }
        result.memory_reason = label("Includes all component file sizes. Peak memory depends on the device, image size and other loaded models.");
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
