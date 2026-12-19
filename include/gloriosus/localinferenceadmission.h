#pragma once

#include <mutex>

namespace gloriosus {

// Held on inference workers during substantial model loads so their memory
// preflights account for models that were admitted by another local engine.
inline std::timed_mutex local_model_load_memory;

} // namespace gloriosus
