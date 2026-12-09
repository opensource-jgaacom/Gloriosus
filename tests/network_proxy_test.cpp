#include "tools/controlled_http.h"
#include "tools/gateway.h"
#include "tools/web.h"

#include <gloriosus/ieventsource.h>
#include <gloriosus/logging.h>

#include <QCoreApplication>
#include <QFile>
#include <QHostInfo>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QCoroTimer>

#include <iostream>
#include <sstream>
#include <stdexcept>
#ifdef Q_OS_LINUX
#include <atomic>
#include <cstring>
#include <dlfcn.h>
#include <netdb.h>

namespace {
std::atomic<int> local_destination_lookups = 0;
}

extern "C" int getaddrinfo(const char *node, const char *service, const addrinfo *hints, addrinfo **result)
{
    const auto real = reinterpret_cast<decltype(&getaddrinfo)>(dlsym(RTLD_NEXT, "getaddrinfo"));
    if (node && std::strcmp(node, "private-target.invalid.") == 0)
        return real("127.0.0.1", service, hints, result);
    if (node && std::strstr(node, ".invalid")) {
        ++local_destination_lookups;
        return EAI_NONAME;
    }
    return real(node, service, hints, result);
}
#endif

namespace {

using namespace gloriosus;
using namespace gloriosus::tools;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

const QUrl destination{"https://proxy-target.invalid/"};
const QByteArray username{"proxy-user"};
const QByteArray password{"proxy-password"};
const QByteArray origin_secret{"origin-secret"};
// Throwaway, self-signed TLS fixture for these test-only addresses.
const QSslCertificate &testCertificate()
{
    static const QSslCertificate certificate{QByteArray{R"PEM(-----BEGIN CERTIFICATE-----
MIIBfTCCASOgAwIBAgIUJ+CpaG97YW8tdI8LM+A9O2n2g6MwCgYIKoZIzj0EAwIw
HzEdMBsGA1UEAwwUcHJveHktdGFyZ2V0LmludmFsaWQwHhcNMjAwMTAxMDAwMDAw
WhcNNDkxMjMxMDAwMDAwWjAfMR0wGwYDVQQDDBRwcm94eS10YXJnZXQuaW52YWxp
ZDBZMBMGByqGSM49AgEGCCqGSM49AwEHA0IABGDz1Rt+ewVjGYRNB8RIcvq/d6VT
qiYnPiGxdfDQ03F4wbykt+gcODiDmIZAMNr474qLV2EckzfSJQxpjAvzwTKjPTA7
MBIGA1UdEwEB/wQIMAYBAf8CAQAwJQYDVR0RBB4wHIIUcHJveHktdGFyZ2V0Lmlu
dmFsaWSHBAgICAgwCgYIKoZIzj0EAwIDSAAwRQIgNqRbLw94wNtQ5pvt6PfZY70u
zYrgASRm4xfnKR+IF88CIQDU70BJFwSQdvhWvbHdHxOp1QZdlA2O4qYB3v4ecGwf
Tw==
-----END CERTIFICATE-----
)PEM"}};
    return certificate;
}

const QSslKey &testKey()
{
    static const QSslKey private_key{QByteArray{R"PEM(-----BEGIN PRIVATE KEY-----
MIGHAgEAMBMGByqGSM49AgEGCCqGSM49AwEHBG0wawIBAQQgpEMk4mtKu6fwdUI5
n3oWMtgpXVyYt1Vfj+fA676onZKhRANCAARg89UbfnsFYxmETQfESHL6v3elU6om
Jz4hsXXw0NNxeMG8pLfoHDg4g5iGQDDa+O+Ki1dhHJM30iUMaYwL88Ey
-----END PRIVATE KEY-----
)PEM"}, QSsl::Ec};
    return private_key;
}

void expect(bool value, const char *description)
{
    if (!value)
        throw std::runtime_error{description};
}

class ProxyFixture final : public QTcpServer {
public:
    ProxyFixture(ProxyMode mode, bool auth) : mode_{mode}, auth_{auth}
    {
        expect(listen(QHostAddress::LocalHost), "Could not start the fake proxy.");
    }

    ProxyPreference preference(bool remote_dns = true) const
    {
        return {mode_, "127.0.0.1", serverPort(), remote_dns,
            auth_ ? QString::fromLatin1(username) : QString{},
            auth_ ? QString::fromLatin1(password) : QString{}, {}};
    }

    QByteArray connect_target;
    QByteArray proxy_request;
    QByteArray origin_request;
    int address_type = 0;
    int connections = 0;
    int origin_requests = 0;
    bool authenticated = false;
    bool stall = false;
    bool reject = false;
    bool redirect = false;
    bool reject_head = false;

private:
    enum class Step { Greeting, Credentials, Connect };

    void incomingConnection(qintptr descriptor) override
    {
        auto *socket = new QSslSocket{this};
        if (!socket->setSocketDescriptor(descriptor)) {
            socket->deleteLater();
            return;
        }
        ++connections;
        connect(socket, &QSslSocket::disconnected, socket, &QObject::deleteLater);
        connect(socket, &QSslSocket::readyRead, this, [this, socket, step = Step::Greeting,
                buffer = QByteArray{}]() mutable {
            if (stall)
                return;
            buffer += socket->readAll();
            if (mode_ == ProxyMode::Http) {
                if (!buffer.endsWith("\r\n\r\n"))
                    return;
                proxy_request = std::exchange(buffer, {});
                const auto lower = proxy_request.toLower();
                const auto token = (username + ':' + password).toBase64();
                authenticated = proxy_request.contains("Basic " + token) && lower.contains("proxy-authorization:");
                if (auth_ && !authenticated) {
                    socket->write("HTTP/1.1 407 Proxy Authentication Required\r\n"
                                  "Proxy-Authenticate: Basic realm=\"test\"\r\nContent-Length: 0\r\n\r\n");
                    return;
                }
                connect_target = proxy_request.split(' ').value(1);
                if (reject) {
                    socket->write("HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\n\r\n");
                    socket->disconnectFromHost();
                    return;
                }
                socket->write("HTTP/1.1 200 Connection Established\r\n\r\n");
                startTls(socket);
                return;
            }

            if (step == Step::Greeting) {
                if (buffer.size() < 2 || buffer.size() < 2 + quint8(buffer.at(1)))
                    return;
                const int count = quint8(buffer.at(1));
                const char method = auth_ ? '\x02' : '\x00';
                if (!buffer.mid(2, count).contains(method)) {
                    socket->write(QByteArray::fromHex("05ff"));
                    socket->disconnectFromHost();
                    return;
                }
                buffer.remove(0, 2 + count);
                socket->write(QByteArray::fromHex(auth_ ? "0502" : "0500"));
                step = auth_ ? Step::Credentials : Step::Connect;
            }
            if (step == Step::Credentials) {
                if (buffer.size() < 3 || buffer.size() < 3 + quint8(buffer.at(1)))
                    return;
                const int user_size = quint8(buffer.at(1));
                const int pass_size = quint8(buffer.at(2 + user_size));
                if (buffer.size() < 3 + user_size + pass_size)
                    return;
                authenticated = buffer.mid(2, user_size) == username &&
                    buffer.mid(3 + user_size, pass_size) == password;
                buffer.remove(0, 3 + user_size + pass_size);
                socket->write(QByteArray::fromHex(authenticated ? "0100" : "0101"));
                if (!authenticated) {
                    socket->disconnectFromHost();
                    return;
                }
                step = Step::Connect;
            }
            if (buffer.size() < 5)
                return;
            address_type = quint8(buffer.at(3));
            const int size = address_type == 3 ? quint8(buffer.at(4)) : (address_type == 1 ? 4 : 16);
            const int offset = address_type == 3 ? 5 : 4;
            if (buffer.size() < offset + size + 2)
                return;
            connect_target = buffer.mid(offset, size);
            socket->write(QByteArray::fromHex(reject ? "05050001000000000000" : "05000001000000000000"));
            if (reject)
                socket->disconnectFromHost();
            else
                startTls(socket);
        });
    }

    void startTls(QSslSocket *socket)
    {
        disconnect(socket, &QSslSocket::readyRead, this, nullptr);
        socket->flush();
        socket->setLocalCertificate(testCertificate());
        socket->setPrivateKey(testKey());
        connect(socket, &QSslSocket::readyRead, this, [this, socket, buffer = QByteArray{}]() mutable {
            buffer += socket->readAll();
            if (!buffer.endsWith("\r\n\r\n"))
                return;
            ++origin_requests;
            origin_request = std::exchange(buffer, {});
            if (redirect)
                socket->write("HTTP/1.1 302 Found\r\nLocation: https://redirect.invalid/\r\nContent-Length: 0\r\n\r\n");
            else if (origin_request.startsWith("HEAD "))
                socket->write(reject_head ? "HTTP/1.1 405 Method Not Allowed\r\nContent-Length: 0\r\n\r\n"
                                         : "HTTP/1.1 204 No Content\r\n\r\n");
            else
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: 2\r\n\r\n{}");
        });
        socket->startServerEncryption();
    }

    ProxyMode mode_;
    bool auth_;
};

ExecutionContext context(std::stop_token stop = {})
{
    return {{}, stop, Clock::now() + 3s};
}

QCoro::Task<bool> fails(QCoro::Task<HttpResponse> request)
{
    try {
        co_await request;
        co_return false;
    } catch (const std::exception &error) {
        const auto message = QByteArray{error.what()};
        expect(!message.contains(username) && !message.contains(password) && !message.contains(origin_secret),
               "Network error exposed credentials.");
        co_return true;
    }
}

QCoro::Task<void> checkApprovals(ProxySettings &saved, ProxyFixture &http)
{
    IEventSource events;
    execution::Registry registry;
    Approvals approvals{events};
    Gateway gateway{registry, approvals, {}};
    const ToolId tool{"native.web", "search"};
    const QUrl endpoint{"https://proxy-target.invalid/search"};
    const auto web = controlledWeb(WebSearch{endpoint, "q", origin_secret}, {}, &saved);
    gateway.addProvider("native.web", web);
    const auto execution = registry.registerExecution({
        .models = {{{QUuid::createUuid()}, QStringLiteral("fixture")}},
        .budget = {.tool_calls = 8, .tool_duration = 3s},
        .conversation = ConversationId{QUuid::createUuid()},
        .tools = {{tool, quint32(ToolEffect::NetworkAccess), {"https://proxy-target.invalid"}, true, false,
                   quint32(NetworkRoute::Http)}}
    });
    const auto inference = InferenceId{QUuid::createUuid()};
    const ExecutionContext tool_context{execution, {}, {}};
    const auto catalog = co_await gateway.advertise(inference, tool_context);
    expect(catalog.size() == 1, "The configured adapter was not advertised.");
    const auto before = http.origin_requests;

    const auto invoke = [&](QString call, QString query) {
        return gateway.invoke({inference, {std::move(call), catalog.front().definition.name, {{"query", query}}}}, tool_context);
    };
    const auto pending = [&]() -> QCoro::Task<ToolApproval> {
        for (int attempt = 0; attempt < 40; ++attempt) {
            const auto decisions = co_await approvals.pending(execution);
            if (!decisions.empty())
                co_return decisions.front();
            QTimer wake;
            wake.setSingleShot(true);
            wake.start(5ms);
            co_await qCoro(wake).waitForTimeout();
        }
        throw std::runtime_error{"The routed request did not ask for approval."};
    };
    saved.save(ProxyScope::Search, {}, http.preference(), false);
    auto stale = invoke("stale", "query-one");
    const auto first = co_await pending();
    expect(first.destination == "https://proxy-target.invalid" && first.payload_disclosure.contains("query-one") &&
        first.route_description.contains("HTTP CONNECT") && !first.route_description.contains(username) &&
        !first.route_binding.contains(password) && !first.payload_disclosure.contains(origin_secret),
        "The approval neither bound the request safely nor redacted credentials.");
    saved.save(ProxyScope::Search, {}, http.preference(), false);
    co_await approvals.resolve(first.id, ApprovalDecision::Once, ApprovalScope::Specific);
    expect((co_await stale).status == ToolResult::Status::Denied && http.origin_requests == before,
           "A changed configuration dispatched after approval.");

    auto approved = invoke("approved", "query-one");
    const auto next = co_await pending();
    expect(first.route_binding != next.route_binding, "The new revision reused the approval binding.");
    bool blocked = false;
    try {
        co_await approvals.resolve(next.id, ApprovalDecision::Chat, ApprovalScope::Tool);
    } catch (const std::exception &) {
        blocked = true;
    }
    expect(blocked, "A routed request could grant tool-wide permission.");
    co_await approvals.resolve(next.id, ApprovalDecision::Chat, ApprovalScope::Specific);
    expect((co_await approved).status == ToolResult::Status::Completed && http.origin_requests == before + 1,
           "The exact approved request did not use the proxy.");
    expect((co_await invoke("remembered", "query-one")).status == ToolResult::Status::Completed,
           "An unchanged exact request did not reuse its grant.");
    auto other = invoke("different-payload", "query-two");
    co_await approvals.resolve((co_await pending()).id, ApprovalDecision::Deny, ApprovalScope::Specific);
    expect((co_await other).status == ToolResult::Status::Denied, "A different query reused the exact grant.");
    saved.save(ProxyScope::Search, {}, {ProxyMode::Direct}, false);
    expect((co_await invoke("policy", "query-one")).status == ToolResult::Status::Denied &&
           http.origin_requests == before + 2, "Route preference overrode backend route policy.");
    gateway.forget(execution);
    registry.retire(execution);
}

QCoro::Task<void> check()
{
    ProxyFixture http{ProxyMode::Http, true};
    ProxyFixture http_plain{ProxyMode::Http, false};
    ProxyFixture socks{ProxyMode::Socks5, true};
    ProxyFixture socks_plain{ProxyMode::Socks5, false};
    const QTemporaryDir directory;
    expect(directory.isValid(), "Could not create the proxy test profile.");
    const auto settings_path = directory.filePath("network-proxy.ini");
    const auto fake_system_proxy = QNetworkProxy{QNetworkProxy::HttpProxy, "127.0.0.1", http.serverPort(),
        QString::fromLatin1(username), QString::fromLatin1(password)};
    ProxySettings saved{settings_path, [fake_system_proxy](const QNetworkProxyQuery &query) -> QList<QNetworkProxy> {
        expect(query.url().path().isEmpty() && !query.url().hasQuery(), "System discovery received URL data.");
        if (query.peerHostName() == "bypass.invalid")
            return {QNetworkProxy{QNetworkProxy::NoProxy}};
        return {fake_system_proxy, QNetworkProxy{QNetworkProxy::NoProxy}};
    }};

    auto url = destination;
    url.setPath("/disclosure");
    url.setQuery("q=private");
    const auto system = co_await saved.resolve(ProxyScope::Global, {}, url, context());
    expect(system.kind == NetworkRoute::Http && system.description.startsWith("System") &&
           system.proxy.port() == http.serverPort(), "Root default did not honor system proxy discovery.");
    const QUrl bypass{"https://bypass.invalid/"};
    expect((co_await saved.resolve(ProxyScope::Fetch, {}, bypass, context())).kind == NetworkRoute::Direct,
           "Inherited system route did not honor the bypass rule.");
    saved.save(ProxyScope::Global, {}, http.preference(), false);
    expect((co_await saved.resolve(ProxyScope::Fetch, {}, bypass, context())).kind == NetworkRoute::Http,
           "An explicit proxy inherited system bypass rules.");
    saved.save(ProxyScope::Fetch, {}, {ProxyMode::Direct}, false);
    expect((co_await saved.resolve(ProxyScope::Fetch, {}, url, context())).kind == NetworkRoute::Direct,
           "Explicit direct did not override the global proxy.");
    saved.save(ProxyScope::Search, {}, socks.preference(), false);
    expect((co_await saved.resolve(ProxyScope::SearchInstance, "primary", url, context())).kind == NetworkRoute::Socks5,
           "An inheriting instance did not use the search service.");
    saved.save(ProxyScope::SearchInstance, "primary", {ProxyMode::System}, false);
    expect((co_await saved.resolve(ProxyScope::SearchInstance, "primary", bypass, context())).kind == NetworkRoute::Direct,
           "Instance override did not take precedence over search and global.");
    {
        ProxySettings reopened{settings_path};
        const auto form = reopened.form(ProxyScope::Global, {});
        expect(form.value("hasCredentials").toBool() && !form.contains("password") && !form.contains("username"),
               "Saved credentials could not be retained privately.");
        expect((co_await reopened.resolve(ProxyScope::SearchInstance, "secondary", url, context())).proxy.password() ==
            QString::fromLatin1(password), "Credentials were not restored with the selected scope.");
    }

#ifdef Q_OS_UNIX
    expect((QFile::permissions(settings_path) & (QFileDevice::ReadGroup | QFileDevice::ReadOther)) == 0,
           "Proxy credentials were saved in a file readable by other users.");
#endif
    const auto direct = co_await saved.resolve(ProxyScope::Fetch, {}, url, context());
#ifdef Q_OS_LINUX
    expect(co_await fails(controlledHttps(QUrl{"https://private-target.invalid/"}, direct,
                                         HttpPurpose::PublicFetch, {}, context())),
           "A direct fetch attempted to connect to a private DNS answer.");
#endif

    const auto http_route = co_await saved.resolve(ProxyScope::Global, {}, url, context());
    const auto socks_route = co_await saved.resolve(ProxyScope::Search, {}, url, context());
    // Untrusted TLS must fail after CONNECT and before any origin request.
    expect(co_await fails(controlledHttps(url, http_route, HttpPurpose::ScopedService, origin_secret, context())) &&
           http.authenticated && http.origin_requests == 0, "Invalid TLS passed verification or CONNECT auth failed.");
    auto trust = QSslConfiguration::defaultConfiguration();
    trust.addCaCertificate(testCertificate());
    QSslConfiguration::setDefaultConfiguration(trust);

    auto through_http = controlledHttps(url, http_route, HttpPurpose::ScopedService, origin_secret, context());
    auto through_socks = controlledHttps(url, socks_route, HttpPurpose::ScopedService, origin_secret, context());
    expect((co_await through_http).body == "{}" && (co_await through_socks).body == "{}",
           "Concurrent authenticated CONNECT and SOCKS5 requests failed.");
    expect(http.authenticated && http.connect_target == "proxy-target.invalid:443" &&
           http.proxy_request.startsWith("CONNECT ") && !http.proxy_request.contains(origin_secret) &&
           !http.proxy_request.contains("private") && !http.origin_request.toLower().contains("proxy-authorization") &&
           http.origin_request.contains(origin_secret), "HTTP CONNECT leaked destination or proxy credentials.");
    expect(socks.authenticated && socks.address_type == 3 && socks.connect_target == "proxy-target.invalid" &&
           socks.origin_request.contains(origin_secret) && !socks.origin_request.contains(password),
           "SOCKS5 authentication or proxy-side DNS was not used.");
#ifdef Q_OS_LINUX
    expect(local_destination_lookups == 0, "A remote DNS route performed a local destination lookup.");
#endif
    const auto approved_requests = http.origin_requests;
    expect(co_await fails(controlledHttps(QUrl{"https://wrong-name.invalid/"}, http_route,
                                         HttpPurpose::ScopedService, origin_secret, context())) &&
           http.origin_requests == approved_requests, "TLS hostname verification was bypassed.");
    const auto prior = http.connections;
    co_await controlledHttps(url, http_route, HttpPurpose::ConnectionTest, {}, context());
    expect(http.connections > prior && http.origin_request.startsWith("HEAD ") &&
           !http.origin_request.contains(origin_secret), "The probe reused a tool connection or sent tool credentials.");

    saved.save(ProxyScope::Global, {}, http_plain.preference(), false);
    const auto plain_http = co_await saved.resolve(ProxyScope::Global, {}, url, context());
    co_await controlledHttps(url, plain_http, HttpPurpose::ConnectionTest, {}, context());
    expect(!http_plain.proxy_request.toLower().contains("proxy-authorization"),
           "Credentials crossed between HTTP proxy scopes.");

    saved.save(ProxyScope::Search, {}, socks_plain.preference(false), false);
    const auto local_dns = co_await saved.resolve(ProxyScope::Search, {}, url, context());
    co_await controlledHttps(QUrl{"https://8.8.8.8/"}, local_dns, HttpPurpose::ConnectionTest, {}, context());
    expect(socks_plain.address_type == 1 && socks_plain.connect_target == QByteArray::fromHex("08080808") &&
           !socks_plain.authenticated, "SOCKS5 with local DNS did not use a pinned IP without credentials.");

    expect(co_await fails(controlledHttps(url, plain_http, HttpPurpose::PublicFetch, {}, context())),
           "Arbitrary fetch accepted origin IP verification by an untrusted proxy.");
    for (const auto &private_url : {QUrl{"https://127.0.0.1/"}, QUrl{"https://169.254.169.254/"},
            QUrl{"https://192.168.1.1/"}, QUrl{"https://localhost/"}, QUrl{"https://user:pass@proxy-target.invalid/"}}) {
        expect(co_await fails(controlledHttps(private_url, plain_http, HttpPurpose::ConnectionTest, {}, context())),
               "Controlled transport accepted a private destination or userinfo.");
    }

    http_plain.reject = true;
    const auto started = http_plain.connections;
    expect(co_await fails(controlledHttps(url, plain_http, HttpPurpose::ConnectionTest, {}, context())) &&
           http_plain.connections > started, "A failed proxy route did not fail.");
    http_plain.reject = false;
    http.reject = true;
    expect(co_await fails(controlledHttps(url, system, HttpPurpose::ConnectionTest, {}, context())),
           "The system route used its fallback after proxy failure.");
    http.reject = false;
    http_plain.redirect = true;
    expect(co_await fails(controlledHttps(url, plain_http, HttpPurpose::ConnectionTest, {}, context())),
           "The transport accepted a redirect.");
    http_plain.redirect = false;
    http_plain.reject_head = true;
    bool reported_http_status = false;
    try {
        co_await controlledHttps(url, plain_http, HttpPurpose::ConnectionTest, {}, context());
    } catch (const std::exception &error) {
        reported_http_status = QByteArray{error.what()}.contains("HTTP 405");
    }
    expect(reported_http_status, "A rejected HEAD request did not report its HTTP status.");
    http_plain.reject_head = false;
    http_plain.stall = true;
    std::stop_source stop;
    QTimer::singleShot(20ms, [&stop] { stop.request_stop(); });
    const auto time = Clock::now();
    expect(co_await fails(controlledHttps(url, plain_http, HttpPurpose::ConnectionTest, {}, context(stop.get_token()))) &&
           Clock::now() - time < 1s, "Cancellation did not interrupt a stalled connection.");
#ifdef Q_OS_LINUX
    expect(local_destination_lookups == 0, "Proxy failure or redirect fell back to resolving the destination.");
#endif
    co_await checkApprovals(saved, http);
}

} // namespace

int main(int argc, char **argv)
{
    const QCoreApplication app{argc, argv};
    std::ostringstream trace;
    std::ostringstream errors;
    auto &logger = logfault::LogManager::Instance();
    logger.AddHandler(std::make_unique<logfault::StreamHandler>(trace, logfault::LogLevel::TRACE));
    logger.AddHandler(std::make_unique<logfault::StreamHandler>(errors, logfault::LogLevel::ERROR));
    int result = 0;
    try {
        QCoro::waitFor(check());
        const auto all = trace.str();
        const auto failures = errors.str();
        const auto contains = [](std::string_view text, std::string_view value) {
            return text.find(value) != std::string_view::npos;
        };
        expect(contains(all, "request dispatched: method=HEAD, route=HTTP CONNECT") &&
               contains(all, "request completed: method=GET") && !contains(failures, "request dispatched"),
               "Request activity was not logged at trace level.");
        expect(contains(failures, "HTTP status=405") &&
               contains(failures, "stage=TLS verification") && contains(failures, "HostNameMismatch"),
               "The error log lacked HTTP status or TLS diagnostics.");
        expect(!contains(all, username.toStdString()) && !contains(all, password.toStdString()) &&
               !contains(all, origin_secret.toStdString()) && !contains(all, "/disclosure") &&
               !contains(all, "q=private"), "HTTP diagnostics leaked private request data.");
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        result = 1;
    }
    logger.ClearHandlers();
    return result;
}
