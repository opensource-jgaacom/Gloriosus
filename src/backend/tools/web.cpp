#include "web.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QRegularExpression>
#include <QStringDecoder>

#include <stdexcept>

namespace gloriosus::tools {
namespace {

QString origin(const QUrl &url)
{
    QUrl result;
    result.setScheme(url.scheme());
    result.setHost(url.host());
    result.setPort(url.port());
    return result.toString(QUrl::FullyEncoded);
}

class Web final : public IToolProvider {
public:
    Web(std::optional<WebSearch> search, std::function<bool()> enabled, const ProxySettings *proxies)
        : search_{std::move(search)}, enabled_{std::move(enabled)}, proxies_{proxies}
    {
        if (!search_)
            return;
        static const QRegularExpression parameter{QStringLiteral(R"(\A[A-Za-z][A-Za-z0-9_-]{0,31}\z)")};
        static const QRegularExpression token{QStringLiteral(R"(\A[A-Za-z0-9_.~+/=-]{1,2048}\z)")};
        search_->endpoint = publicUrl(search_->endpoint.toString(QUrl::FullyEncoded));
        if (search_->endpoint.hasQuery() || !parameter.match(QString::fromLatin1(search_->query_parameter)).hasMatch() ||
            (!search_->bearer.isEmpty() && !token.match(QString::fromLatin1(search_->bearer)).hasMatch()))
            throw std::invalid_argument{"Invalid web search configuration."};
    }

    QCoro::Task<std::vector<ToolDescriptor>> discover(ExecutionContext) override
    {
        if (enabled_ && !enabled_())
            co_return std::vector<ToolDescriptor>{};
        co_return builtInTools();
    }

    std::vector<ToolDescriptor> builtInTools() const override
    {
        std::vector<ToolDescriptor> tools{descriptor("fetch", "Fetch UTF-8 text or JSON from a public HTTPS URL.", "url", 2048,
            QCoreApplication::translate("BuiltInTools", "Asks a public website for plain text or data. The site receives the requested address, including any information in the link."))};
        if (search_) {
            auto tool = descriptor("search", "Search using the configured service and return its UTF-8 JSON response.", "query", 512,
                QCoreApplication::translate("BuiltInTools", "Sends search words to the chosen search service and brings back its results. The service can see those words."));
            tool.revision = searchRevision();
            tools.push_back(std::move(tool));
        }
        return tools;
    }

    QCoro::Task<ToolTarget> prepareTarget(const ToolId &id, const QJsonObject &args,
                                          ExecutionContext context) const override
    {
        const auto url = endpoint(id, args);
        const auto route = co_await selectRoute(id, url, context);
        co_return targetFor(url, route);
    }

    QCoro::Task<ToolResult> invoke(ToolId id, QString revision, ToolTarget target, ToolInvocation invocation,
                                  ExecutionContext context) override
    {
        const auto call = invocation.call.callId;
        const bool search = id.name == "search";
        if ((enabled_ && !enabled_()) || (search && !search_) ||
            revision != (search ? searchRevision() : QStringLiteral("1")))
            co_return ToolResult{{call, {}, true}, ToolResult::Status::Denied};

        const auto url = endpoint(id, invocation.call.arguments);
        const auto route = co_await selectRoute(id, url, context);
        if (target != targetFor(url, route))
            co_return ToolResult{{call, {}, true}, ToolResult::Status::Denied};

        const auto check = [&]() -> QCoro::Task<void> {
            // Local DNS or platform discovery can suspend. Check again at the
            // transport boundary, before any destination data is sent.
            if (!route.remote_dns && (co_await selectRoute(id, url, context)).binding != target.route_binding)
                throw std::runtime_error{"The network route changed."};
            if (enabled_ && !enabled_())
                throw std::runtime_error{"The web tool was disabled."};
        };
        const auto output = co_await controlledHttps(url, route,
            search ? HttpPurpose::ScopedService : HttpPurpose::PublicFetch,
            search ? search_->bearer : QByteArray{}, context, check);
        QStringDecoder decoder{QStringDecoder::Utf8};
        const QString text = decoder.decode(output.body);
        if (decoder.hasError())
            throw std::runtime_error{"The web response was not UTF-8."};
        const QJsonObject result{{"content_type", QString::fromLatin1(output.media_type)}, {"text", text}};
        co_return ToolResult{{call, {StructuredContent{result}}, false}, ToolResult::Status::Completed};
    }

private:
    static ToolTarget targetFor(const QUrl &url, const ProxyRoute &route)
    {
        return {origin(url), QStringLiteral("GET ") + url.toString(QUrl::FullyEncoded),
            route.description, route.binding, route.kind};
    }

    QCoro::Task<ProxyRoute> selectRoute(const ToolId &id, const QUrl &url, ExecutionContext context) const
    {
        const bool search = id.name == "search";
        ProxyRoute route;
        if (proxies_) {
            const auto scope = search ? ProxyScope::SearchInstance : ProxyScope::Fetch;
            const auto instance = search ? search_->instance_id : QString{};
            route = co_await proxies_->resolve(scope, instance, url, context);
        } else {
            route = co_await systemProxyRoute(url, context);
        }
        validateDestination(url, route, search ? HttpPurpose::ScopedService : HttpPurpose::PublicFetch);
        co_return route;
    }

    static ToolDescriptor descriptor(const char *id, const char *description, const char *field, int max,
                                     QString user_description)
    {
        return {{QStringLiteral("native.web"), QString::fromLatin1(id)}, QString::fromLatin1(description),
            {{"type", "object"}, {"additionalProperties", false}, {"required", QJsonArray{field}},
             {"properties", QJsonObject{{field, QJsonObject{{"type", "string"}, {"minLength", 1}, {"maxLength", max}}}}}},
            QStringLiteral("1"), static_cast<quint32>(ToolEffect::NetworkAccess), std::move(user_description)};
    }

    QUrl endpoint(const ToolId &id, const QJsonObject &args) const
    {
        if (id.name == "fetch")
            return publicUrl(args.value("url").toString());
        if (id.name != "search" || !search_)
            throw std::invalid_argument{"The web tool is unavailable."};
        return publicUrl(QString::fromLatin1(search_->endpoint.toEncoded() + '?' + search_->query_parameter + '=' +
                                             QUrl::toPercentEncoding(args.value("query").toString())));
    }

    QString searchRevision() const
    {
        const auto config = search_->endpoint.toEncoded() + '\n' + search_->query_parameter;
        return QStringLiteral("1-") + QString::fromLatin1(
            QCryptographicHash::hash(config, QCryptographicHash::Sha256).toHex());
    }

    std::optional<WebSearch> search_;
    std::function<bool()> enabled_;
    const ProxySettings *proxies_;
};

} // namespace

std::shared_ptr<IToolProvider> controlledWeb(std::optional<WebSearch> search, std::function<bool()> enabled,
                                             const ProxySettings *proxies)
{
    return std::make_shared<Web>(std::move(search), std::move(enabled), proxies);
}

} // namespace gloriosus::tools
