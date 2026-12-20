#pragma once

#include "modelpackage.h"
#include "imagegenerationlimits.h"

#include <QCoroTask>
#include <QImage>
#include <QSize>
#include <stop_token>

namespace gloriosus::image_generation {

inline constexpr int max_sampling_steps = 100;

struct Model {
    InstalledPackageId id;
    QString name;
    QSize defaults;
    int minimum = 0;
    int maximum = 0;
    int alignment = 1;
    QString unavailable;
    QStringList devices;
    QString default_device;
    int default_steps = 0;
    bool fixed_steps = false;

    bool supportsSize(QSize size) const
    {
        const auto valid = [this](int side) {
            return side >= minimum && side <= maximum && side % alignment == 0;
        };
        if (qint64(size.width()) * size.height() > max_image_pixels)
            return false;
        if ((size == QSize(1920, 1080) || size == QSize(1080, 1920)) && alignment == 16)
            return valid(1920) && valid(1088);
        return valid(size.width()) && valid(size.height());
    }
};

struct Request {
    InstalledPackageId model;
    QString prompt;
    QSize size;
    QString device;
    int steps = 0; ///< Zero uses the selected model default.
};

struct Progress {
    enum class Stage { Loading, Preparing, Sampling, Decoding };
    Stage stage = Stage::Loading;
    qint64 completed = 0;
    qint64 total = 0;
    QImage preview;
};

struct Result {
    QImage image;
    QString error;
    bool cancelled = false;
};

/** Local-only executions. Model references and provider contexts belong to the service. */
class Service {
public:
    virtual ~Service() = default;
    virtual QCoro::Task<std::vector<Model>> models() = 0;
    virtual QCoro::Task<Result> generate(Request request, std::stop_token stop) = 0;
    virtual Progress progress() const = 0;
    virtual bool modelLoaded() const = 0;
    virtual QCoro::Task<void> unload() = 0;
};

} // namespace gloriosus::image_generation
