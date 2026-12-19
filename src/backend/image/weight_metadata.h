#pragma once

#include "package.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>

#include <iterator>

namespace gloriosus::image_generation {

struct WeightMetadata {
    const Architecture *architecture = nullptr;
    bool encoder = false;
};

/** @brief Read general.architecture from a bounded GGUF prefix without allocating tensors. */
inline QString gguf_architecture(QByteArrayView prefix)
{
    if (!prefix.startsWith("GGUF") || prefix.size() < 24)
        return {};
    qsizetype pos = 4;
    const auto number = [&]<typename T>() -> T {
        if (pos > prefix.size() - qsizetype(sizeof(T))) {
            pos = prefix.size();
            return 0;
        }
        const auto value = qFromLittleEndian<T>(prefix.data() + pos);
        pos += sizeof(T);
        return value;
    };
    const auto version = number.template operator()<quint32>();
    if (version < 2 || version > 3)
        return {};
    number.template operator()<quint64>(); // Tensor count.
    const auto entries = number.template operator()<quint64>();
    const auto string = [&]() {
        const auto length = number.template operator()<quint64>();
        if (length > quint64(prefix.size() - pos)) {
            pos = prefix.size();
            return QByteArrayView{};
        }
        const auto value = prefix.sliced(pos, qsizetype(length));
        pos += qsizetype(length);
        return value;
    };
    constexpr quint8 sizes[]{1, 1, 2, 2, 4, 4, 4, 1, 0, 0, 8, 8, 8};
    for (quint64 index = 0; index < entries && pos < prefix.size(); ++index) {
        const auto key = string();
        auto type = number.template operator()<quint32>();
        if (key == "general.architecture" && type == 8)
            return QString::fromUtf8(string()).left(128);
        quint64 count = 1;
        if (type == 9) {
            type = number.template operator()<quint32>();
            count = number.template operator()<quint64>();
        }
        if (type == 8) {
            for (quint64 item = 0; item < count && pos < prefix.size(); ++item)
                string();
        } else {
            if (type >= std::size(sizes) || sizes[type] == 0 ||
                count > quint64(prefix.size() - pos) / sizes[type])
                return {};
            pos += qsizetype(count * sizes[type]);
        }
    }
    return {};
}

inline WeightMetadata inspect_weights(const QByteArray &prefix)
{
    if (prefix.startsWith("GGUF")) {
        const auto name = gguf_architecture(prefix);
        static const QStringList encoders{"clip", "t5", "t5encoder", "qwen2", "qwen2vl", "qwen3",
            "qwen3vl", "qwen3vlmoe", "qwen35", "qwen35moe", "llama", "mistral3", "mistral",
            "gemma", "gemma2", "gemma3", "gpt-oss"};
        return {identify(name), encoders.contains(name)};
    }
    if (prefix.size() < 9)
        return {};
    const auto size = qFromLittleEndian<quint64>(prefix.constData());
    if (!size || size > quint64(prefix.size() - 8))
        return {};
    const auto header = QJsonDocument::fromJson(prefix.mid(8, qsizetype(size))).object();
    const auto declared = header.value("__metadata__").toObject().value("modelspec.architecture").toString();
    if (const auto *arch = identify(declared))
        return {arch, false};
    for (auto it = header.begin(); it != header.end(); ++it) {
        const auto name = it.key();
        if (name.startsWith(u"joint_blocks.") || name.contains(u".joint_blocks."))
            return {architecture(QStringLiteral("image-sd3")), false};
        if (name == u"txt_in.text_norm.weight" || name.endsWith(u".txt_in.text_norm.weight"))
            return {architecture(QStringLiteral("image-qwen-2.1")), false};
    }
    return {};
}

} // namespace gloriosus::image_generation
