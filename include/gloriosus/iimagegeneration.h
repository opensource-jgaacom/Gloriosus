#pragma once

#include "modelpackage.h"

#include <QCoroTask>
#include <QImage>
#include <QSize>
#include <stop_token>

namespace gloriosus::image_generation {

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
};

struct Request {
    InstalledPackageId model;
    QString prompt;
    QSize size;
    QString device;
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
    virtual QCoro::Task<void> unload() = 0;
};

} // namespace gloriosus::image_generation
