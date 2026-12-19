#pragma once

#include <gloriosus/modelpackage.h>

#include <QJsonObject>

namespace gloriosus::packages {

inline QJsonObject encode_source(const ModelPackageFile::Source &source)
{
    return {{"entry", source.entry}, {"revision", source.revision}, {"path", source.path},
        {"sha256", QString::fromLatin1(source.sha256.toHex())}};
}

inline std::optional<ModelPackageFile::Source> decode_source(const QJsonValue &value)
{
    if (!value.isObject())
        return {};
    const auto source = value.toObject();
    return ModelPackageFile::Source{source.value("entry").toString(), source.value("revision").toString(),
        source.value("path").toString(), QByteArray::fromHex(source.value("sha256").toString().toLatin1())};
}

} // namespace gloriosus::packages
