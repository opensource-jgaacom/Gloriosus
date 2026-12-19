#pragma once

#include <gloriosus/modelpackage.h>

#include <QCryptographicHash>
#include <QStringList>

#include <algorithm>

namespace gloriosus::packages {

/** @brief Expand compatible choices into bounded, immutable installation plans. */
inline std::vector<ModelPackage> component_plans(ModelPackage primary,
    const std::vector<std::vector<ModelPackageFile>> &choices)
{
    constexpr size_t max_plans = 16;
    std::vector<ModelPackage> plans{std::move(primary)};
    for (const auto &alternatives : choices) {
        if (alternatives.empty())
            continue;
        std::vector<ModelPackage> expanded;
        // Preserve the best choice for earlier roles when limiting combinations.
        for (const auto &plan : plans) {
            for (const auto &component : alternatives) {
                if (expanded.size() >= max_plans)
                    break;
                auto next = plan;
                next.layout.files.push_back(component);
                expanded.push_back(std::move(next));
            }
        }
        plans = std::move(expanded);
    }
    for (auto &plan : plans) {
        if (plan.layout.files.size() <= 1)
            continue;
        QCryptographicHash identity(QCryptographicHash::Sha256);
        QStringList selected;
        for (size_t i = 1; i < plan.layout.files.size(); ++i) {
            const auto &file = plan.layout.files[i];
            identity.addData(file.role.toUtf8());
            identity.addData(QByteArrayView("\0", 1));
            identity.addData(file.relative_path.toUtf8());
            identity.addData(QByteArrayView("\0", 1));
            if (file.source) {
                identity.addData(file.source->entry.toUtf8());
                identity.addData(QByteArrayView("\0", 1));
                identity.addData(file.source->revision.toUtf8());
                identity.addData(QByteArrayView("\0", 1));
                identity.addData(file.source->path.toUtf8());
                identity.addData(QByteArrayView("\0", 1));
                identity.addData(file.source->sha256);
            }
            selected << (file.source ? file.source->path : file.relative_path).section(u'/', -1);
        }
        plan.id.variant += u'#' + QString::fromLatin1(identity.result().toHex().left(24));
        plan.name += QStringLiteral(" · ") + selected.join(QStringLiteral(" + "));
    }
    return plans;
}

} // namespace gloriosus::packages
