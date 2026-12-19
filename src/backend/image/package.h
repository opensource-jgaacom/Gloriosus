#pragma once

#include <gloriosus/modelpackage.h>

#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
#include <vector>

namespace gloriosus::image_generation {

/** @brief A component accepted by the pinned stable-diffusion.cpp loader. */
struct Component {
    QString role;
    const char *option;
};

inline const std::vector<Component> components{
    {"weights", "model_path"}, {"denoiser", "diffusion_model_path"},
    {"clip-l", "clip_l_path"}, {"clip-g", "clip_g_path"}, {"t5-xxl", "t5xxl_path"},
    {"llm", "llm_path"}, {"vae", "vae_path"}
};

/** @brief Text-to-image layouts and defaults for the bundled provider. */
struct Architecture {
    QString key;
    QByteArray runtime_name;
    QStringList aliases;
    QStringList dependencies;
    QStringList encoders;
    QStringList vaes;
    int side = 1024;
    int alignment = 16;
    int steps = 20;
    double cfg = 4;
    double guidance = 3.5;
    bool checkpoint = false;
    bool custom_schedule = false;
    const char *sampler = "euler";
};

// Specific variants precede their more general family aliases.
inline const std::vector<Architecture> architectures{
    {"image-sd1", "SD 1.x", {"stable-diffusion-v1", "stable-diffusion-1", "sd-v1", "sd1.5", "sd15"},
        {"clip-l", "vae"}, {}, {}, 512, 8, 20, 7, 3.5, true},
    {"image-sd2", "SD 2.x", {"stable-diffusion-v2", "stable-diffusion-2", "sd-v2", "sd2.1"},
        {"clip-g", "vae"}, {}, {}, 512, 8, 20, 7, 3.5, true},
    {"image-sdxl", "SDXL", {"stable-diffusion-xl", "sdxl", "sd-xl"},
        {"clip-l", "clip-g", "vae"}, {}, {"sdxl-vae"}, 1024, 8, 25, 5, 3.5, true},
    {"image-sd3", "SD3.x", {"stable-diffusion-3", "sd3", "sd-3", "sd3pipeline", "sd3transformer2dmodel"},
        {"clip-l", "clip-g", "t5-xxl", "vae"}, {}, {"sd3-vae"}, 1024, 16, 28, 4.5, 3.5, true},
    {"image-flux-schnell", "Flux", {"flux.1-schnell", "flux1-schnell"},
        {"clip-l", "t5-xxl", "vae"}, {}, {"ae", "flux-vae"}, 1024, 16, 4, 1, 1},
    {"image-flux-dev", "Flux", {"flux.1", "flux1", "fluxpipeline", "fluxtransformer2dmodel", "flux"},
        {"clip-l", "t5-xxl", "vae"}, {}, {"ae", "flux-vae"}, 1024, 16, 20, 1},
    {"image-flux2-klein-base-4b", "Flux.2 klein", {"flux.2-klein-base-4b", "flux2-klein-base-4b"},
        {"llm", "vae"}, {"qwen3-4b", "qwen-3-4b"}, {"flux2-ae"}, 1024, 16, 20, 4, 1},
    {"image-flux2-klein-base-9b", "Flux.2 klein", {"flux.2-klein-base-9b", "flux2-klein-base-9b"},
        {"llm", "vae"}, {"qwen3-8b", "qwen-3-8b"}, {"flux2-ae"}, 1024, 16, 20, 4, 1},
    {"image-flux2-klein-4b", "Flux.2 klein", {"flux.2-klein-4b", "flux.2-klein-base-4b", "flux2-klein-4b", "flux2-klein-base-4b"},
        {"llm", "vae"}, {"qwen3-4b", "qwen-3-4b"}, {"flux2-ae"}, 1024, 16, 4, 1, 1},
    {"image-flux2-klein-9b", "Flux.2 klein", {"flux.2-klein-9b", "flux.2-klein-base-9b", "flux2-klein-9b", "flux2-klein-base-9b"},
        {"llm", "vae"}, {"qwen3-8b", "qwen-3-8b"}, {"flux2-ae"}, 1024, 16, 4, 1, 1},
    {"image-flux2", "Flux.2", {"flux.2-dev", "flux2-dev"},
        {"llm", "vae"}, {"mistral-small-3.2-24b"}, {"flux2-ae"}, 1024, 16, 20, 1},
    {"image-qwen-2.1-turbo", "Qwen Image 2.1", {"qwen-image-2.1-turbo"},
        {"llm", "vae"}, {"qwen3-vl-8b", "qwen3vl-8b", "qwen-3-vl-8b"}, {"qwen-image-2.1-vae"},
        1024, 16, 8, 1, 3.5, false, true},
    {"image-qwen-2.1", "Qwen Image 2.1", {"qwen-image-2.1", "qwen-image-2-1", "qwen-image2.1", "qwen-image21"},
        {"llm", "vae"}, {"qwen3-vl-8b", "qwen3vl-8b", "qwen-3-vl-8b"}, {"qwen-image-2.1-vae"}, 1024, 16, 28, 6},
    {"image-qwen", "Qwen Image", {"qwen-image", "qwenimagepipeline", "qwenimagetransformer2dmodel"},
        {"llm", "vae"}, {"qwen2.5-vl-7b", "qwen-2.5-vl-7b"}, {"qwen-image-vae"}, 1024, 16, 24, 2.5},
    {"image-z-turbo", "Z-Image", {"z-image-turbo", "zimage-turbo"},
        {"llm", "vae"}, {"qwen3-4b", "qwen-3-4b"}, {"ae", "z-image-vae"}, 1024, 16, 8, 1},
    {"image-z", "Z-Image", {"z-image", "zimagepipeline", "zimagetransformer2dmodel"},
        {"llm", "vae"}, {"qwen3-4b", "qwen-3-4b"}, {"ae", "z-image-vae"}, 1024, 16, 28, 5},
    {"image-sdxl-ssd1b", "SDXL (SSD1B)", {"ssd-1b", "ssd1b"},
        {"clip-l", "clip-g", "vae"}, {}, {"sdxl-vae"}, 1024, 8, 25, 5, 3.5, true},
    {"image-sdxl-vega", "SDXL (Vega)", {"sdxl-vega", "vega-rt"},
        {"clip-l", "clip-g", "vae"}, {}, {"sdxl-vae"}, 1024, 8, 25, 5, 3.5, true},
    {"image-pixart", "PixArt", {"pixart", "pixartalpha", "pixartsigma"},
        {"t5-xxl", "vae"}, {}, {"pixart-vae"}, 1024, 16, 20, 4.5},
    {"image-longcat", "Longcat-Image", {"longcat-image"},
        {"llm", "vae"}, {"qwen2.5-vl-7b", "qwen-2.5-vl-7b"}, {"ae", "flux-vae"}, 1024, 16, 24, 5},
    {"image-chroma-radiance", "Chroma Radiance", {"chroma1-radiance", "chroma-radiance"},
        {"t5-xxl"}, {}, {}},
    {"image-z-l2p", "Z-Image L2P", {"z-image-l2p", "zhen-nan/l2p"},
        {"llm"}, {"qwen3-4b", "qwen-3-4b"}, {}, 1024, 16, 30, 2},
    {"image-flux3-klein", "Flux.3 Image Klein", {"flux-3-image-klein", "flux.3-image-klein"},
        {"llm", "vae"}, {"qwen3-vl-4b", "qwen3vl-4b"}, {"flux2-ae", "ae"}, 1024, 16, 16, 1},
    {"image-krea2", "Krea2", {"krea-2", "krea2"},
        {"llm", "vae"}, {"qwen3-vl-4b", "qwen3vl-4b"}, {"wan-2.1-vae"}, 1024, 16, 24, 4.5},
    {"image-ovis", "Ovis Image", {"ovis-image"},
        {"llm", "vae"}, {"ovis2.5", "ovis-2.5"}, {"ae", "flux-vae"}, 1024, 16, 24, 5},
    {"image-ernie-turbo", "Ernie Image", {"ernie-image-turbo"},
        {"llm", "vae"}, {"ministral-3-3b"}, {"flux2-ae"}, 1024, 16, 8, 1},
    {"image-ernie", "Ernie Image", {"ernie-image"},
        {"llm", "vae"}, {"ministral-3-3b"}, {"flux2-ae"}, 1024, 16, 24, 5},
    {"image-nucleus", "Nucleus-Image", {"nucleus-image"},
        {"llm", "vae"}, {"qwen3-vl-8b", "qwen3vl-8b"}, {"qwen-image-vae"}, 1024, 16, 24, 4.5},
    {"image-chroma", "Chroma", {"chroma"}, {"t5-xxl", "vae"}, {}, {"ae", "flux-vae"}},
    {"image-anima", "Anima", {"anima"}, {"llm", "vae"},
        {"qwen3-0.6b-base", "qwen-3-06b-base"}, {"qwen-image-vae"}, 1024, 16, 25, 6}
};

inline const Architecture *architecture(const QString &key)
{
    const auto found = std::ranges::find(architectures, key, &Architecture::key);
    return found == architectures.end() ? nullptr : &*found;
}

inline QStringList required_components(const Architecture &arch, bool checkpoint)
{
    if (!checkpoint)
        return arch.dependencies;
    if (arch.runtime_name == "SD3.x")
        return {"clip-l", "clip-g", "t5-xxl"};
    return {};
}

inline QString normalized(QString text)
{
    return text.toLower().replace(u'_', u'-');
}

inline bool contains_alias(const QString &text, const QString &alias)
{
    for (qsizetype at = text.indexOf(alias); at >= 0; at = text.indexOf(alias, at + 1)) {
        const auto end = at + alias.size();
        if ((!at || !text[at - 1].isLetterOrNumber()) &&
            (end == text.size() || !text[end].isLetterOrNumber()))
            return true;
    }
    return false;
}

inline const Architecture *identify(const QString &evidence)
{
    const auto text = normalized(evidence);
    const Architecture *best = nullptr;
    qsizetype length = 0;
    for (const auto &candidate : architectures) {
        for (const auto &alias : candidate.aliases) {
            if (alias.size() > length && (alias == u"flux" ? text == alias : contains_alias(text, alias))) {
                best = &candidate;
                length = alias.size();
            }
        }
    }
    return best;
}

inline bool supported_weight_format(const QString &path, const QString &format)
{
    if (format == u"gguf")
        return true;
    if (format != u"safetensors")
        return false;
    const auto name = normalized(path);
    // The application builds against upstream GGML. The pinned provider's
    // convrot and tensorwise variants require its patched GGML backend.
    return !name.contains(u"convrot") && !name.contains(u"int8-tensorwise") &&
        !name.contains(u"w4a8") && !name.contains(u"torchao") &&
        !name.contains(u"-bnb") && !name.contains(u"nvfp4");
}

inline QString component_role(const QString &path, const Architecture *arch)
{
    const auto text = normalized(path);
    const auto name = text.section(u'/', -1, -1).section(u'.', 0, -2);
    static const QRegularExpression auxiliary{
        QStringLiteral("(?:^|[/._ -])(lora|loras|adapter|adapters|controlnet|mmproj|projector|"
                       "tokenizer|refiner|inpaint|kontext|layered|upscaler|taesd|clip-vision|"
                       "prompt-enhancer|pe-t2i|pe-i2i|safety-checker|feature-extractor|embedding|embeddings)(?:$|[/._ -])")};
    if (auxiliary.match(text).hasMatch() || name == u"chatrlabs-omni-turbo-4step-fp32")
        return "auxiliary";
    if (arch && (name == u"model" || name == u"diffusion-pytorch-model")) {
        // Canonical Diffusers member names are meaningful within the pipeline
        // directory of an already identified repository.
        const auto directory = text.section(u'/', 0, -2).section(u'/', -1);
        if (directory == u"vae")
            return "vae";
        if (directory == u"text-encoder" && arch->dependencies.contains(QStringLiteral("clip-l")))
            return "clip-l";
        if (directory == u"text-encoder-2" && arch->runtime_name == "SDXL")
            return "clip-g";
        if (directory == u"text-encoder-2" && arch->runtime_name == "Flux")
            return "t5-xxl";
    }
    if (name.startsWith(u"clip-l"))
        return "clip-l";
    if (name.startsWith(u"clip-g"))
        return "clip-g";
    if (name.startsWith(u"t5xxl") || name.startsWith(u"t5-xxl"))
        return "t5-xxl";
    if (arch) {
        for (const auto &alias : arch->encoders)
            if (contains_alias(name, alias))
                return "llm";
        for (const auto &alias : arch->vaes)
            if (contains_alias(name, alias))
                return "vae";
    }
    static const QRegularExpression component_dir{QStringLiteral("(?:^|/)(?:text-encoders?|text-encoder-[0-9]+|vae|clip|tokenizers?)/")};
    if (component_dir.match(text).hasMatch() || name.contains(u"vae") ||
        name.startsWith(u"clip") || name.startsWith(u"t5") ||
        name.startsWith(u"qwen2") || name.startsWith(u"qwen3") || name.startsWith(u"mistral") ||
        name.startsWith(u"ministral") || name.startsWith(u"gemma") || name.startsWith(u"gpt-oss"))
        return "auxiliary";
    if (text.startsWith(u"transformer/") || text.contains(u"/transformer/") ||
        text.startsWith(u"unet/") || text.contains(u"/unet/") ||
        text.startsWith(u"diffusion-models/") || text.contains(u"/diffusion-models/") ||
        name.startsWith(u"diffusion-pytorch-model"))
        return "denoiser";
    return arch && !arch->checkpoint ? QStringLiteral("denoiser") : QStringLiteral("weights");
}

} // namespace gloriosus::image_generation
