#pragma once

#include "package.h"

namespace gloriosus::image_generation {

/** @brief Reviewed dependencies from the pinned provider's model guides.
 *
 * Pin repository revisions and LFS SHA-256 digests so an approved plan
 * resolves to the same files after restart. No repository code is executed.
 */
struct KnownComponent {
    const char *entry;
    const char *revision;
    const char *path;
    quint64 bytes;
    const char *sha256;
};

inline const KnownComponent qwen21_encoder{
    "Qwen/Qwen3-VL-8B-Instruct-GGUF", "f982a07559d4a2f6c8744d840bf6fccab30eea96",
    "Qwen3VL-8B-Instruct-Q4_K_M.gguf", 5027784800ULL,
    "67d1659bfe71b89d50b45a4ad1a9e5b997e5bb16ce5da66a6a6167abd569e9e2"
};

inline const KnownComponent qwen21_encoder_q8{
    "Qwen/Qwen3-VL-8B-Instruct-GGUF", "f982a07559d4a2f6c8744d840bf6fccab30eea96",
    "Qwen3VL-8B-Instruct-Q8_0.gguf", 8709519456ULL,
    "0d264b3941185d00a74f75c4245521dae088ff1efc90ab8d1754e83f5844adb0"
};

inline const KnownComponent qwen21_vae{
    "Comfy-Org/Qwen-Image-2.1", "aacf31a6d48e707f352ecba714cee0680da3479b",
    "vae/qwen_image_2.1_vae_bf16.safetensors", 675509688ULL,
    "bb21f7473051e1ac368515dd3f2e15cd44d7a11748ee8823e1ddca3e4876b7c9"
};

inline const KnownComponent clip_l{
    "comfyanonymous/flux_text_encoders", "6af2a98e3f615bdfa612fbd85da93d1ed5f69ef5",
    "clip_l.safetensors", 246144152ULL,
    "660c6f5b1abae9dc498ac2d21e1347d2abdb0cf6c0c0c8576cd796491d9a6cdd"
};

inline const KnownComponent t5xxl{
    "comfyanonymous/flux_text_encoders", "6af2a98e3f615bdfa612fbd85da93d1ed5f69ef5",
    "t5xxl_fp16.safetensors", 9787841024ULL,
    "6e480b09fae049a72d2a8c5fbccb8d3e92febeb233bbe9dfe7256958a9167635"
};

inline const KnownComponent flux_vae{
    "Comfy-Org/Z-Image-Turbo", "6fc90a3b1b653e935a0d175e260736de25b84df5",
    "split_files/vae/ae.safetensors", 335304388ULL,
    "afc8e28272cd15db3919bacdb6918ce9c1ed22e96cb12c4d5ed0fba823529e38"
};

inline const KnownComponent qwen_vae{
    "Comfy-Org/Qwen-Image", "1f12b17be14c89b026c51a91d67c32f84bb047bc",
    "split_files/vae/qwen_image_vae.safetensors", 253806246ULL,
    "a70580f0213e67967ee9c95f05bb400e8fb08307e017a924bf3441223e023d1f"
};

inline const KnownComponent flux2_vae{
    "black-forest-labs/FLUX.2-dev", "e8af80c9dd820ab07ee4171d024f03e5c4b3024b",
    "ae.safetensors", 336211292ULL,
    "868fe7b343cc8f3a19dbcfcafbc3d5f888802be3f89bd81b65b3621a066ce8f3"
};

inline const KnownComponent clip_g{
    "Comfy-Org/stable-diffusion-3.5-fp8", "934251d1e6168bcb45a069abc5bd5cdd5f8fea00",
    "text_encoders/clip_g.safetensors", 1389382176ULL,
    "ec310df2af79c318e24d20511b601a591ca8cd4f1fce1d8dff822a356bcdb1f4"
};

inline const KnownComponent qwen_encoder{
    "mradermacher/Qwen2.5-VL-7B-Instruct-GGUF", "cfa2baa09946b211c107e6e104948987a64dd2c1",
    "Qwen2.5-VL-7B-Instruct.Q4_K_M.gguf", 4683072512ULL,
    "0f00a930ba3108b6861ddadf74d8ebbd82e257c63eba728e62c3e8970f5eed94"
};

inline const KnownComponent mistral_encoder{
    "unsloth/Mistral-Small-3.2-24B-Instruct-2506-GGUF", "b750ec2299225e492f1bd27cab88a0a595fa848f",
    "Mistral-Small-3.2-24B-Instruct-2506-Q4_K_M.gguf", 14333922848ULL,
    "a3cc56310807ed0d145eaf9f018ccda9ae7ad8edb41ec870aa2454b0d4700b3c"
};

inline const KnownComponent klein4_encoder{
    "unsloth/Qwen3-4B-GGUF", "22c9fc8a8c7700b76a1789366280a6a5a1ad1120",
    "Qwen3-4B-Q4_K_M.gguf", 2497281312ULL,
    "f6f851777709861056efcdad3af01da38b31223a3ba26e61a4f8bf3a2195813a"
};

inline const KnownComponent klein9_encoder{
    "unsloth/Qwen3-8B-GGUF", "a6adef130ffb23ddaf1a62fec9dced968c9bc482",
    "Qwen3-8B-Q4_K_M.gguf", 5027784512ULL,
    "120307ba529eb2439d6c430d94104dabd578497bc7bfe7e322b5d9933b449bd4"
};

inline const KnownComponent z_encoder{
    "unsloth/Qwen3-4B-Instruct-2507-GGUF", "a06e946bb6b655725eafa393f4a9745d460374c9",
    "Qwen3-4B-Instruct-2507-Q4_K_M.gguf", 2497281120ULL,
    "3605803b982cb64aead44f6c1b2ae36e3acdb41d8e46c8a94c6533bc4c67e597"
};

inline const KnownComponent anima_encoder{
    "circlestone-labs/Anima", "1bb9a04f43992ebb2ad28bcdb79bf14fc6ddf101",
    "split_files/text_encoders/qwen_3_06b_base.safetensors", 1192135096ULL,
    "cd2a512003e2f9f3cd3c32a9c3573f820bb28c940f73c57b1ddaa983d9223eba"
};

inline std::vector<const KnownComponent *> known_components(const Architecture &arch, const QString &role)
{
    if (role == u"llm") {
        if (arch.runtime_name == "Qwen Image 2.1" || arch.key == u"image-nucleus")
            return {&qwen21_encoder, &qwen21_encoder_q8};
        if (arch.runtime_name == "Qwen Image" || arch.key == u"image-longcat")
            return {&qwen_encoder};
        if (arch.runtime_name == "Z-Image" || arch.key == u"image-z-l2p")
            return {&z_encoder};
        if (arch.runtime_name == "Flux.2")
            return {&mistral_encoder};
        if (arch.key == u"image-flux2-klein-4b" || arch.key == u"image-flux2-klein-base-4b")
            return {&klein4_encoder};
        if (arch.key == u"image-flux2-klein-9b" || arch.key == u"image-flux2-klein-base-9b")
            return {&klein9_encoder};
        if (arch.runtime_name == "Anima")
            return {&anima_encoder};
    }
    if (role == u"vae") {
        if (arch.runtime_name == "Qwen Image 2.1")
            return {&qwen21_vae};
        if (arch.runtime_name == "Qwen Image" || arch.runtime_name == "Anima" || arch.key == u"image-nucleus")
            return {&qwen_vae};
        if (arch.vaes.contains(QStringLiteral("flux2-ae")))
            return {&flux2_vae};
        if (arch.vaes.contains(QStringLiteral("ae")))
            return {&flux_vae};
    }
    if (arch.runtime_name == "Flux" || arch.runtime_name == "SD3.x" || arch.key == u"image-pixart" ||
        arch.runtime_name == "Chroma" || arch.runtime_name == "Chroma Radiance") {
        if (role == u"clip-l")
            return {&clip_l};
        if (role == u"clip-g")
            return {&clip_g};
        if (role == u"t5-xxl")
            return {&t5xxl};
    }
    return {};
}

} // namespace gloriosus::image_generation
