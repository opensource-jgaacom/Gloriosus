#pragma once

#include <QtTypes>

namespace gloriosus::image_generation {

inline constexpr int max_image_side = 3840;
inline constexpr qint64 max_image_pixels = qint64(3840) * 2160;
inline constexpr qsizetype max_image_response_bytes = max_image_pixels * 4;

} // namespace gloriosus::image_generation
