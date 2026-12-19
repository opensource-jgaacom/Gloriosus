#pragma once

#include <gloriosus/imagegenerationlimits.h>
#include <gloriosus/modelpackage.h>

#include <limits>

namespace gloriosus::image_generation {

struct MemoryDemand {
    quint64 weights;
    quint64 host_staging;
    quint64 resident_and_workspace;
};

/** @brief Approximate the weight loading and image workspace allocations. */
inline std::optional<MemoryDemand> estimate_memory(const ModelPackageLayout &layout, int width, int height)
{
    quint64 bytes = 0;
    quint64 fp8_bytes = 0;
    for (const auto &file : layout.files) {
        if (!file.bytes || *file.bytes > std::numeric_limits<quint64>::max() - bytes)
            return {};
        bytes += *file.bytes;
        const auto path = file.source ? file.source->path : file.relative_path;
        if (path.contains(u"fp8", Qt::CaseInsensitive) && !path.endsWith(u".gguf", Qt::CaseInsensitive))
            fp8_bytes += *file.bytes; // Upstream GGML expands these weights to F16.
    }
    if (!bytes || bytes > std::numeric_limits<quint64>::max() / 4 ||
        width <= 0 || width > max_image_side || height <= 0 || height > max_image_side)
        return {};
    constexpr quint64 mib = 1024 * 1024;
    const auto pixels = quint64(width) * quint64(height);
    // Keep host staging separate for a discrete GPU. The working allowance
    // includes activation and VAE decode buffers with tiled decoding enabled.
    return MemoryDemand{bytes, bytes + 256 * mib, bytes + fp8_bytes + 512 * mib + pixels * 512};
}

} // namespace gloriosus::image_generation
