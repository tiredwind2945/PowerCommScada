#include "managementserver.h"
#include <QDateTime>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>
#include <chrono>
#include <utility>

namespace PowerCommForwarder {
namespace net = powercomm::network;
namespace {
constexpr qint64 MaximumBody=8*1024*1024+1024;
constexpr qint64 MaximumHeader=16*1024;
constexpr qint64 MaximumPendingBytes = 16 * 1024 * 1024;
constexpr int MaximumRequests = 32;
constexpr int MaximumEventClients = 16;
constexpr int MaximumEventQueueBytes = 64 * 1024;

net::HttpResponse managementResponse(int status, const QByteArray &body,
        const QByteArray &type = "application/json; charset=utf-8",
        const QByteArray &cache = "no-store") {
    net::HttpResponse response;
    response.status = status;
    response.contentType = type.toStdString();
    response.body = body.toStdString();
    response.headers = {
        {"Cache-Control", cache.toStdString()},
        {"X-Content-Type-Options", "nosniff"},
        {"Referrer-Policy", "no-referrer"},
        {"Content-Security-Policy", "default-src 'self'; style-src 'self' 'unsafe-inline'; "
                                   "img-src 'self' data:; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'"}
    };
    if (status == 401)
        response.headers.emplace_back("WWW-Authenticate", R"(Bearer realm="PowerCommForwarder")");
    return response;
}

net::HttpResponse managementError(int status, const QString &code, const QString &message,
                                  const QString &resource = {}) {
    const QJsonObject details{{"code", code}, {"message", message}, {"resource", resource},
                              {"traceId", QUuid::createUuid().toString(QUuid::WithoutBraces)}};
    return managementResponse(status, QJsonDocument(QJsonObject{{"error", details}}).toJson(QJsonDocument::Compact));
}

net::HttpResponse networkError(int status, const std::string &code) {
    QString message = QStringLiteral("请求格式无效");
    if (code == "HEADERS_TOO_LARGE") message = QStringLiteral("请求头超过限制");
    else if (code == "PAYLOAD_TOO_LARGE") message = QStringLiteral("请求正文超过 8 MiB 限制");
    else if (code == "QUEUE_FULL") message = QStringLiteral("管理任务队列已满，请稍后重试");
    else if (code == "INVALID_TICKET") message = QStringLiteral("事件票据失效或连接超限");
    return managementError(status, QString::fromStdString(code), message);
}

void error(const std::shared_ptr<net::Reply> &reply, int status, const QString &code,
           const QString &message, const QString &resource = {}) {
    reply->send(managementError(status, code, message, resource));
}

QByteArray randomToken() {
    QByteArray bytes(32,Qt::Uninitialized);
    for(int i=0;i<32;i+=4) { const quint32 random=QRandomGenerator::system()->generate(); memcpy(bytes.data()+i,&random,4); }
    return bytes.toHex();
}
bool constantEqual(const QByteArray &a,const QByteArray &b) {
    if(a.size()!=b.size()) return false;
    unsigned char difference=0;
    for(qsizetype i=0;i<a.size();++i) difference|=static_cast<unsigned char>(a.at(i)^b.at(i));
    return difference==0;
}
bool listQuery(const QUrlQuery &query, const QString &path, QJsonObject *result, QString *message) {
    const bool points=path=="/api/v1/points";
    const QSet<QString> allowed=points
        ? QSet<QString>{"offset","limit","q","channelId","quality","sort","order"}
        : QSet<QString>{"offset","limit","q","level","resource","from","to","sort","order"};
    QSet<QString> seen;
    for (const auto &item:query.queryItems(QUrl::FullyEncoded)) {
        // Browser URLSearchParams uses form encoding; an encoded '+' remains literal.
        const QString key=QUrl::fromPercentEncoding(item.first.toUtf8().replace('+',' '));
        QString value=QUrl::fromPercentEncoding(item.second.toUtf8().replace('+',' '));
        if (!allowed.contains(key) || seen.contains(key)) {
            *message="查询参数未知或重复："+key;return false;
        }
        seen.insert(key);
        if (key=="offset" || key=="limit") continue;
        if (value.contains(QRegularExpression("[\\x00-\\x1f\\x7f]"))) {
            *message="查询参数不能包含控制字符";return false;
        }
        if (key=="q" || key=="channelId" || key=="resource") {
            if (value.toUcs4().size()>128 || (key!="q" && value.isEmpty())) {
                *message=key+" 须为不超过128字符的"+(key=="q"?"搜索文本":"非空标识");return false;
            }
        } else if (key=="quality") {
            if (!QStringList{"good","bad","suspect","unobserved"}.contains(value)) {
                *message="quality 须为 good、bad、suspect 或 unobserved";return false;
            }
        } else if (key=="level") {
            if (!QStringList{"info","warning","error"}.contains(value)) {
                *message="level 须为 info、warning 或 error";return false;
            }
        } else if (key=="sort") {
            if (!(points?QStringList{"id","name"}:QStringList{"time","id"}).contains(value)) {
                *message="sort 字段无效";return false;
            }
        } else if (key=="order") {
            if (!QStringList{"asc","desc"}.contains(value)) {
                *message="order 须为 asc 或 desc";return false;
            }
        } else {
            static const QRegularExpression utcTime("^\\d{4}-\\d{2}-\\d{2}T\\d{2}:\\d{2}:\\d{2}(?:\\.\\d{1,3})?(?:Z|\\+00:00)$");
            const auto time=QDateTime::fromString(value,Qt::ISODateWithMs);
            if (value.size()>29 || !utcTime.match(value).hasMatch() || !time.isValid()) {
                *message=key+" 须为有效 UTC ISO8601 时间";return false;
            }
            value=time.toUTC().toString(Qt::ISODateWithMs);
        }
        result->insert(key,value);
    }
    if (result->contains("from") && result->contains("to")
        && result->value("from").toString()>=result->value("to").toString()) {
        *message="from 必须早于 to";return false;
    }
    return true;
}
}
ManagementServer::ManagementServer(QObject *parent) : QObject(parent) {}

ManagementServer::~ManagementServer() {
    m_network.stop();
    m_eventPages.clear();
    m_clients.clear();
    if(m_service && m_worker.isRunning()) QMetaObject::invokeMethod(m_workerContext,[this]{delete m_service;m_service=nullptr;},Qt::BlockingQueuedConnection);
    m_worker.quit();m_worker.wait();
}
bool ManagementServer::start(Options options, QString *errorMessage) {
    m_useTls = options.useTls;
    if (m_useTls && (options.certificatePem.empty() || options.privateKeyPem.empty())) {
        *errorMessage = QStringLiteral("管理 TLS 证书与私钥不能为空");
        return false;
    }
    m_allowedHosts = {"localhost", "127.0.0.1", "::1", options.address.toString(), options.hostname};
    if(options.address.isNull() || (!options.address.isLoopback() && !options.useTls)) { *errorMessage="非回环管理地址必须配置 TLS";return false; }
    if (!options.webRoot.isEmpty() && !m_webBuild.load(options.webRoot, "forwardLocal", errorMessage)) return false;
    if(!QDir().mkpath(options.dataDirectory)) { *errorMessage="无法创建数据目录";return false; }
    QFile::setPermissions(options.dataDirectory,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner);
    const QString tokenPath=options.tokenFile.isEmpty()?QDir(options.dataDirectory).filePath("management.token"):options.tokenFile;
    QFile tokenFile(tokenPath);
    if(!tokenFile.exists()) {
        m_token=randomToken();
        if(!tokenFile.open(QIODevice::WriteOnly|QIODevice::NewOnly)
            || !tokenFile.setPermissions(QFile::ReadOwner|QFile::WriteOwner)
            || tokenFile.write(m_token+'\n')!=m_token.size()+1 || !tokenFile.flush()) { *errorMessage="无法初始化管理令牌文件";return false; }
        tokenFile.close();
    } else {
        if(QFileInfo(tokenFile).isSymLink() || !tokenFile.open(QIODevice::ReadOnly) || tokenFile.size()>256) { *errorMessage="管理令牌文件不可读或超限";return false; }
        m_token=tokenFile.readAll().trimmed();tokenFile.close();
        if(m_token.size()<32 || m_token.contains('\n') || m_token.contains('\r') || m_token.contains(' ')) { *errorMessage="管理令牌须为至少32字节的单行随机值";return false; }
        if(tokenFile.permissions()&(QFile::ReadGroup|QFile::WriteGroup|QFile::ReadOther|QFile::WriteOther)) { *errorMessage="管理令牌文件只允许拥有者访问";return false; }
    }
    m_workerContext=new QObject; m_workerContext->moveToThread(&m_worker);
    connect(&m_worker,&QThread::finished,m_workerContext,&QObject::deleteLater);
    m_worker.start(); bool initialized=false;
    QMetaObject::invokeMethod(m_workerContext,[&] {
        m_service=new ManagementService(options.dataDirectory);
        initialized=m_service->initialize(errorMessage);
        connect(m_service,&ManagementService::event,this,&ManagementServer::broadcast,Qt::QueuedConnection);
        connect(m_service,&ManagementService::stopped,this,&ManagementServer::stopped,Qt::QueuedConnection);
    },Qt::BlockingQueuedConnection);
    if(!initialized) return false;
    connect(m_service->eventQueue(),&DurableEventQueue::pageReady,this,[this](const QString &id,const QJsonObject &page) {
        const auto reply = m_eventPages.take(id);
        if (!reply || !reply->active()) return;
        if (page.contains("errorCode")) {
            const auto code = page.value("errorCode").toString();
            error(reply, code == "EVENT_PAGE_INVALID" ? 400 : 503, code,
                  QStringLiteral("事件队列导出暂不可用"), QStringLiteral("event-queue"));
            return;
        }
        reply->send(managementResponse(200, QJsonDocument(QJsonObject{{"data", page}}).toJson(QJsonDocument::Compact)));
    }, Qt::QueuedConnection);

    net::ListenerOptions listener;
    listener.limits.strictHttp = true;
    listener.limits.maxHttp = MaximumRequests;
    listener.limits.maxWebSockets = MaximumEventClients;
    listener.limits.headerBytes = MaximumHeader;
    listener.limits.bodyBytes = MaximumBody;
    listener.limits.inFlightBytes = MaximumPendingBytes;
    listener.limits.idle = std::chrono::seconds(15);
    if (m_useTls) {
        listener.certificatePem = std::move(options.certificatePem);
        listener.privateKeyPem = std::move(options.privateKeyPem);
    }
    listener.post = [this](std::function<void()> task) {
        QMetaObject::invokeMethod(this, std::move(task), Qt::QueuedConnection);
    };
    listener.request = [this](const net::HttpRequest &request, const Reply &reply) {
        if (reply->active()) readRequest(request, reply);
    };
    listener.error = networkError;
    std::string reason;
    if (!m_network.listen(options.address.toString().toStdString(), options.port, std::move(listener), reason)) {
        *errorMessage = QStringLiteral("管理服务监听失败，请检查端口和 TLS 配置");
        return false;
    }
    // Management traffic is independent of the device counters in /api/v1/metrics.
    QElapsedTimer sample;
    sample.start();
    connect(&m_networkMetrics, &QTimer::timeout, this, [this, sample, previous = quint64{0}]() mutable {
        const auto metrics = m_network.metrics();
        const double elapsed = sample.restart() / 1000.0;
        if (metrics.requests != previous || metrics.activeHttp || metrics.activeWebSockets) {
            qInfo().nospace() << "Forward management network"
                << " http=" << metrics.activeHttp << " peakHttp=" << metrics.peakHttp
                << " ws=" << metrics.activeWebSockets << " peakWs=" << metrics.peakWebSockets
                << " reqPerSec=" << (elapsed > 0 ? (metrics.requests - previous) / elapsed : 0)
                << " rx=" << metrics.bytesRead << " tx=" << metrics.bytesWritten
                << " queued=" << metrics.queuedBytes << " peakQueued=" << metrics.peakQueuedBytes
                << " inFlight=" << metrics.inFlightBytes << " rejected=" << metrics.rejected
                << " timeouts=" << metrics.timeouts << " disconnected=" << metrics.disconnected
                << " ioWaitUs=" << metrics.ioWaitUs << " appWaitUs=" << metrics.applicationWaitUs
                << " p50Ms=" << metrics.p50Ms << " p95Ms=" << metrics.p95Ms << " p99Ms=" << metrics.p99Ms;
        }
        previous = metrics.requests;
    });
    m_networkMetrics.start(std::chrono::minutes(1));
    return true;
}

quint16 ManagementServer::port() const { return m_network.boundPort(); }

void ManagementServer::probeLiveness(std::function<void()> completed) {
    if (!m_worker.isRunning() || m_closing) return;
    QMetaObject::invokeMethod(m_workerContext, [this, completed = std::move(completed)] {
        QMetaObject::invokeMethod(this, completed, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}
void ManagementServer::shutdown() {
    if (m_closing) return;
    m_closing = true;
    m_networkMetrics.stop();
    for (const auto &client : std::as_const(m_clients))
        client->close(1001, "服务正在停止");
    m_network.stop();
    m_eventPages.clear();
    m_clients.clear();
    if(m_service) QMetaObject::invokeMethod(m_service,[this]{m_service->shutdown();},Qt::QueuedConnection);
    else emit stopped();
}
void ManagementServer::upgradeEvents(const Reply &reply) {
    const auto id = ++m_nextClient;
    net::WebSocketCallbacks callbacks;
    callbacks.maxQueuedBytes = MaximumEventQueueBytes;
    callbacks.lifetime = std::chrono::minutes(30);
    callbacks.opened = [this, id](std::shared_ptr<net::WebSocket> client) {
        m_clients.insert(id, client);
        const QJsonObject event{{"type", "resync.required"},
                                {"serviceTime", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
                                {"resourceId", "system"}, {"sequence", "0"},
                                {"configRevision", QJsonValue(QJsonValue::Null)}};
        if (!client->sendText(QJsonDocument(event).toJson(QJsonDocument::Compact).toStdString()))
            client->abort();
    };
    callbacks.text = [this, id](const std::string &) {
        if (const auto client = m_clients.value(id))
            client->close(1008, "只读事件连接");
    };
    callbacks.disconnected = [this, id] { m_clients.remove(id); };
    // The network layer reserves a slot for the whole handshake, including concurrent upgrades.
    reply->upgrade(std::move(callbacks));
}

void ManagementServer::readRequest(const net::HttpRequest &request, const Reply &reply) {
    if (m_closing) {
        error(reply, 503, "SHUTTING_DOWN", "服务正在停止");
        return;
    }
    const auto target = QByteArray::fromStdString(request.target);
    if (!target.startsWith('/') || target.startsWith("//")) {
        error(reply, 400, "INVALID_REQUEST", "请求格式无效");
        return;
    }
    // strictHttp has already checked HTTP/1.1 framing and rejected duplicate headers.
    QHash<QByteArray, QByteArray> headers;
    for (const auto &[name, value] : request.headers)
        headers.insert(QByteArray::fromStdString(name), QByteArray::fromStdString(value));
    const auto length = static_cast<qsizetype>(request.body.size());
    const QUrl hostUrl(QString(m_useTls?"https://":"http://")+QString::fromLatin1(headers.value("host")));
    const QString host=hostUrl.host();
    if(host.isEmpty() || !m_allowedHosts.contains(host,Qt::CaseInsensitive) || hostUrl.port(m_useTls?443:80)!=port()) {error(reply,403,"INVALID_HOST","管理 Host 不匹配");return;}
    if(headers.contains("origin")) {
        const QUrl origin(QString::fromLatin1(headers.value("origin")));
        if(origin.scheme()!=hostUrl.scheme() || origin.host()!=host || origin.port(m_useTls?443:80)!=hostUrl.port(m_useTls?443:80)) {error(reply,403,"ORIGIN_REJECTED","只接受同源管理请求");return;}
    }
    const QUrl url=QUrl::fromEncoded(target,QUrl::StrictMode);
    if(!url.isValid()) {error(reply,400,"INVALID_REQUEST","URL 无效");return;}
    const QString path=url.path();const QString method=QString::fromStdString(request.method);
    const QByteArray rawPath = target.split('?').value(0);
    const bool apiPath = path=="/api" || path.startsWith("/api/");
    // Existing API identifiers use encodeURIComponent (including ':' and Unicode).
    // Canonical asset URLs are stricter; do not change business API ID semantics.
    if (!apiPath && (rawPath.contains('%') || !PowerComm::WebDelivery::WebBuildManifest::safeUrl(path))) {
        error(reply,404,"NOT_FOUND","资源不存在");return;
    }
    const bool health=path=="/api/v1/health/live" || path=="/api/v1/health/ready";
    const bool webHost=path=="/api/v1/web/host";
    if (path == "/api/v1/events" && headers.value("upgrade").toLower() == "websocket") {
        const auto ticket = QUrlQuery(url).queryItemValue("ticket");
        const auto expiry = m_tickets.take(ticket);
        if (!request.upgrade || method != "GET" || length || expiry < QDateTime::currentMSecsSinceEpoch()) {
            error(reply, 401, "INVALID_TICKET", "事件票据失效或连接超限");
            return;
        }
        upgradeEvents(reply);
        return;
    }
    if(apiPath && !health && !webHost && !constantEqual(headers.value("authorization"),"Bearer "+m_token)) {error(reply,401,"UNAUTHORIZED","请提供有效的管理令牌",path);return;}
    if (apiPath && (m_pendingRequests + m_eventPages.size() >= MaximumRequests ||
                    m_pendingBytes + length > MaximumPendingBytes)) {
        error(reply, 429, "QUEUE_FULL", "管理任务队列已满，请稍后重试");
        return;
    }
    const qint64 second=QDateTime::currentSecsSinceEpoch();if(second!=m_rateSecond){m_rateSecond=second;m_rateCount=0;}
    if(++m_rateCount>100){error(reply,429,"RATE_LIMITED","请求过于频繁");return;}
    if (!apiPath) {
        if(method!="GET" && method!="HEAD"){error(reply,404,"NOT_FOUND","资源不存在");return;}
        serveStatic(reply, path);
        return;
    }
    if (webHost || path=="/api/v1/web/context") {
        if (method!="GET") {error(reply,404,"NOT_FOUND","资源不存在");return;}
        if (length || !url.query().isEmpty()) {error(reply,400,"WEB_QUERY_INVALID","宿主查询不接受参数");return;}
        QJsonObject result{{"schemaVersion","1"},{"hostKind","forwardLocal"}};
        if (webHost) {
            result.insert("webContractVersion","1"); result.insert("authKind","bearerToken");
            result.insert("serviceVersion",QCoreApplication::applicationVersion().isEmpty()?QStringLiteral("0.0.0"):QCoreApplication::applicationVersion());
        } else {
            result.insert("configAuthority","localForward");
            result.insert("workspaces",QJsonArray{QJsonObject{{"id","forward"},{"name",QStringLiteral("采集转发")},{"entryPath","/"}}});
            result.insert("modules",QJsonArray{"acquisition","points","forwarding","configuration","communication",
                "localRuntime","localLogs","localQueues","localStorage"});
        }
        reply->send(managementResponse(200, QJsonDocument(result).toJson(QJsonDocument::Compact)));return;
    }
    QJsonObject body;
    if(method=="POST" || method=="PUT") {
        if(!headers.value("content-type").startsWith("application/json")){error(reply,400,"INVALID_CONTENT_TYPE","须使用 application/json");return;}
        const auto bytes = QByteArray::fromRawData(request.body.data(), length);
        QJsonParseError parse;const auto doc=QJsonDocument::fromJson(bytes,&parse);
        if(parse.error!=QJsonParseError::NoError || !doc.isObject()){error(reply,400,"INVALID_JSON","请求正文须为 JSON 对象");return;}
        body=doc.object();
    }
    if(path=="/api/v1/events-ticket" && method=="POST") {
        const qint64 current=QDateTime::currentMSecsSinceEpoch();
        for(auto it=m_tickets.begin();it!=m_tickets.end();)if(it.value()<current)it=m_tickets.erase(it);else ++it;
        if(m_tickets.size()>=64){error(reply,429,"RATE_LIMITED","未使用事件票据过多");return;}
        const QString ticket=QString::fromLatin1(randomToken());m_tickets.insert(ticket,current+30000);
        reply->send(managementResponse(200, QJsonDocument(QJsonObject{{"data",QJsonObject{{"ticket",ticket},{"expiresIn",30}}}}).toJson(QJsonDocument::Compact)));return;
    }
    const QUrlQuery query(url);
    QJsonObject queueFilters;
    if (path.startsWith("/api/v1/forward-queue/")) {
        const bool records=path=="/api/v1/forward-queue/records";
        const bool pages=path=="/api/v1/forward-queue/scopes" || path=="/api/v1/forward-queue/dispositions";
        const QSet<QString> allowed=method=="GET" && pages
            ? (records?QSet<QString>{"scope","after","limit"}:QSet<QString>{"offset","limit"})
            : method=="GET" && records?QSet<QString>{"scope","after","limit"}:QSet<QString>{};
        QSet<QString> seen;
        for (const auto &item:query.queryItems()) {
            if (!allowed.contains(item.first) || seen.contains(item.first)) {
                error(reply,400,"INVALID_QUERY","补发队列查询参数未知或重复",path);return;
            }
            seen.insert(item.first);
            if (item.first=="scope") {
                if (!QRegularExpression("^[a-f0-9]{64}$").match(item.second).hasMatch()) {
                    error(reply,400,"INVALID_QUERY","scope须为完整小写SHA256",path);return;
                }
            } else if (!QRegularExpression("^[0-9]+$").match(item.second).hasMatch()) {
                error(reply,400,"INVALID_PAGINATION","队列分页参数须为非负十进制整数",path);return;
            }
            queueFilters.insert(item.first,item.second);
        }
        if (records && !seen.contains("scope")) {error(reply,400,"INVALID_QUERY","须提供scope",path);return;}
    }
    if ((path.startsWith("/api/v1/config/history/") || path=="/api/v1/config/draft/restore") && !query.isEmpty()) {
        error(reply,400,"INVALID_QUERY","历史配置操作不接受查询参数",path);return;
    }
    if(method=="GET" && (path=="/api/v1/metrics" || path=="/api/v1/forward-queue" || path=="/api/v1/storage") && !query.isEmpty()) {
        error(reply,400,"INVALID_QUERY","metrics 使用固定采样窗口，不接受查询参数",path);return;
    }
    if(path.startsWith("/api/v1/config/point-imports") || path=="/api/v1/config/import-history") {
        const bool paged=method=="GET" && (path=="/api/v1/config/import-history" || path.endsWith("/rows") || path.endsWith("/errors"));
        QSet<QString> seen;
        for(const auto &item:query.queryItems()) {
            if(!paged || (item.first!="offset" && item.first!="limit") || seen.contains(item.first)) {
                error(reply,400,"INVALID_QUERY","导入接口查询参数未知或重复",path);return;
            }
            seen.insert(item.first);
            if(!QRegularExpression("^[0-9]+$").match(item.second).hasMatch()) {
                error(reply,400,"INVALID_PAGINATION","导入分页参数须为非负十进制整数",path);return;
            }
        }
    }
    bool offsetOk=true,limitOk=true;
    const int offset=query.hasQueryItem("offset")?query.queryItemValue("offset").toInt(&offsetOk):0;
    const int limit=query.hasQueryItem("limit")?query.queryItemValue("limit").toInt(&limitOk):50;
    if(!offsetOk || !limitOk || offset<0 || offset>10000000 || limit<1 || limit>100){error(reply,400,"INVALID_PAGINATION","offset 须非负且 limit 为1至100");return;}
    QJsonObject filters;
    if (path.startsWith("/api/v1/forward-queue/")) filters=queueFilters;
    if(method=="GET" && (path=="/api/v1/points" || path=="/api/v1/logs")) {
        QString message;
        if(!listQuery(query,path,&filters,&message)) {error(reply,400,"INVALID_QUERY",message,path);return;}
    }
    if(path=="/api/v1/event-queue" && method=="GET") {
        bool valid=true;const quint64 after=query.hasQueryItem("after")?query.queryItemValue("after").toULongLong(&valid):0;
        if(!valid){error(reply,400,"INVALID_PAGINATION","after 须为非负队列序号");return;}
        const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        m_eventPages.insert(id, reply);
        auto *queue = m_service->eventQueue();
        if (!QMetaObject::invokeMethod(queue, [queue, id, after, limit] {
                queue->requestPage(id, after, limit);
            }, Qt::QueuedConnection)) {
            m_eventPages.remove(id);
            error(reply, 503, "EVENT_QUEUE_UNAVAILABLE", "事件队列导出暂不可用", "event-queue");
        }
        return;
    }
    dispatch(reply, method, path, body, length, offset, limit, filters);
}

void ManagementServer::dispatch(const Reply &reply, const QString &method, const QString &path,
                                const QJsonObject &body, qint64 bodyBytes, int offset, int limit,
                                const QJsonObject &query) {
    ++m_pendingRequests;
    m_pendingBytes += bodyBytes;
    const auto trace = QUuid::createUuid().toString(QUuid::WithoutBraces);
    // Disconnecting invalidates the response handle, but never cancels an accepted write.
    if (!QMetaObject::invokeMethod(m_service, [this, reply, method, path, body, offset, limit, trace, bodyBytes, query] {
            const auto result = m_service->request(method, path, body, offset, limit, trace, query);
            QMetaObject::invokeMethod(this, [this, reply, result, bodyBytes] {
                --m_pendingRequests;
                m_pendingBytes -= bodyBytes;
                if (reply->active())
                    reply->send(managementResponse(result.status, QJsonDocument(result.body).toJson(QJsonDocument::Compact)));
            }, Qt::QueuedConnection);
        }, Qt::QueuedConnection)) {
        --m_pendingRequests;
        m_pendingBytes -= bodyBytes;
        error(reply, 503, "SERVICE_UNAVAILABLE", "管理服务暂不可用");
    }
}

void ManagementServer::broadcast(const QJsonObject &event) {
    const auto text = QJsonDocument(event).toJson(QJsonDocument::Compact).toStdString();
    for (const auto &client : std::as_const(m_clients))
        if (!client->sendText(text))
            client->close(1008, "客户端消费过慢，请重新获取快照");
}

void ManagementServer::serveStatic(const Reply &reply, const QString &requested) {
    const auto *asset=m_webBuild.find(requested);
    if(!asset){error(reply,404,"NOT_FOUND","资源不存在");return;}
    // Public assets keep stable names between releases and must be revalidated.
    static const QRegularExpression hashedAsset(QStringLiteral("^/assets/[^/]+-[A-Za-z0-9_-]{8}\\.(?:js|css)$"));
    const QByteArray cache=hashedAsset.match(requested).hasMatch()?"public, max-age=31536000, immutable":"no-cache";
    reply->send(managementResponse(200, asset->bytes, asset->mimeType, cache));
}
}
