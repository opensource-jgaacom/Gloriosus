#pragma once

#include <gloriosus/iimagegeneration.h>
#include <gloriosus/ilocalmodelruntime.h>

#include <memory>

namespace gloriosus::execution { class Registry; }

namespace gloriosus::image_generation {

std::unique_ptr<Service> make_service(QString database, execution::Registry &executions);
std::unique_ptr<ILocalModelRuntime> make_fit_runtime();

} // namespace gloriosus::image_generation
