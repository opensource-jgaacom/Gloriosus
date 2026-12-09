#pragma once

#include <gloriosus/itoolprovider.h>

#include "controlled_http.h"

#include <functional>
#include <memory>

namespace gloriosus::tools {

struct WebSearch {
    QUrl endpoint;
    QByteArray query_parameter;
    QByteArray bearer; ///< Scoped to this endpoint. Never included in approval or model-visible schemas.
    QString instance_id = QStringLiteral("configured-search");
};

/** Backend configuration only. Omit search unless a provider is explicitly configured. */
std::shared_ptr<IToolProvider> controlledWeb(std::optional<WebSearch> search = {}, std::function<bool()> enabled = {},
                                             const ProxySettings *proxies = nullptr);

} // namespace gloriosus::tools
