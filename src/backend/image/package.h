#pragma once

#include <gloriosus/modelpackage.h>

namespace gloriosus::image_generation {

inline const QStringList flux_components{"denoiser", "clip-l", "t5-xxl", "vae"};

inline bool is_checkpoint(const QString &family)
{
    return family == u"image-sd1" || family == u"image-sd2" || family == u"image-sdxl";
}

inline bool is_flux(const QString &family)
{
    return family == u"image-flux-dev" || family == u"image-flux-schnell";
}

inline QStringList required_roles(const QString &family)
{
    if (is_checkpoint(family))
        return {"weights"};
    if (is_flux(family))
        return flux_components;
    return {};
}

} // namespace gloriosus::image_generation
