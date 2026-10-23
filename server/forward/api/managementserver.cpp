#include "managementserver.h"
#include <QDateTime>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSslServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrlQuery>
#include <QUuid>
#include <QWebSocket>

namespace PowerCommForwarder {
namespace {
constexpr qint64 MaximumBody=8*1024*1024+1024;
constexpr qint64 MaximumHeader=16*1024;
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
ManagementServer::ManagementServer(QObject *parent)
    :QObject(parent),m_websockets("PowerCommForwarder",QWebSocketServer::NonSecureMode,this) {
    m_websockets.setMaxPendingConnections(16); m_websockets.setHandshakeTimeout(5000);
    connect(&m_websockets,&QWebSocketServer::newConnection,this,[this] {
        while(m_websockets.hasPendingConnections()) {
            auto *client=m_websockets.nextPendingConnection();
            if(!client) continue;
            client->setParent(this); client->setMaxAllowedIncomingMessageSize(1024); client->setMaxAllowedIncomingFrameSize(1024);
            m_clients.insert(client);
            connect(client,&QWebSocket::disconnected,this,[this,client]{m_clients.remove(client);client->deleteLater();});
            connect(client,&QWebSocket::textMessageReceived,client,[client]{client->close(QWebSocketProtocol::CloseCodePolicyViolated,"只读事件连接");});
            connect(client,&QWebSocket::binaryMessageReceived,client,[client]{client->close(QWebSocketProtocol::CloseCodePolicyViolated,"只读事件连接");});
            QTimer::singleShot(30*60*1000,client,[client]{client->close(QWebSocketProtocol::CloseCodeGoingAway,"请重新认证");});
            client->sendTextMessage(QString::fromUtf8(QJsonDocument(QJsonObject{{"type","resync.required"},{"serviceTime",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
                {"resourceId","system"},{"sequence","0"},{"configRevision",QJsonValue(QJsonValue::Null)}}).toJson(QJsonDocument::Compact)));
        }
    });
}
ManagementServer::~ManagementServer() {
    if(m_listener) m_listener->close();
    for(auto *client:QSet<QWebSocket *>(m_clients)) client->abort();
    if(m_service && m_worker.isRunning()) QMetaObject::invokeMethod(m_workerContext,[this]{delete m_service;m_service=nullptr;},Qt::BlockingQueuedConnection);
    m_worker.quit();m_worker.wait();
}
bool ManagementServer::start(const Options &options,QString *errorMessage) {
    m_options=options;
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
        const auto socket=m_eventPages.take(id);
        if(!socket)return;
        if(page.contains("errorCode")) {error(socket,page.value("errorCode").toString()=="EVENT_PAGE_INVALID"?400:503,page.value("errorCode").toString(),"事件队列导出暂不可用","event-queue");return;}
        respond(socket,200,QJsonDocument(QJsonObject{{"data",page}}).toJson(QJsonDocument::Compact));
    },Qt::QueuedConnection);
    if(options.useTls) { auto *tls=new QSslServer; tls->setSslConfiguration(options.tls); m_listener.reset(tls); }
    else m_listener=std::make_unique<QTcpServer>();
    m_listener->setMaxPendingConnections(32);
    connect(m_listener.get(),&QTcpServer::pendingConnectionAvailable,this,&ManagementServer::acceptConnections);
    if(!m_listener->listen(options.address,options.port)) { *errorMessage="管理监听失败："+m_listener->errorString();return false; }
    return true;
}
quint16 ManagementServer::port() const {return m_listener?m_listener->serverPort():0;}
void ManagementServer::probeLiveness(std::function<void()> completed) {
    if (!m_worker.isRunning() || m_closing) return;
    QMetaObject::invokeMethod(m_workerContext, [this, completed = std::move(completed)] {
        QMetaObject::invokeMethod(this, completed, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}
void ManagementServer::shutdown() {
    m_closing=true;if(m_listener)m_listener->close();
    for(auto *client:QSet<QWebSocket *>(m_clients)) client->close(QWebSocketProtocol::CloseCodeGoingAway,"服务正在停止");
    if(m_service) QMetaObject::invokeMethod(m_service,[this]{m_service->shutdown();},Qt::QueuedConnection);
    else emit stopped();
}
void ManagementServer::acceptConnections() {
    while(m_listener->hasPendingConnections()) {
        auto *socket=m_listener->nextPendingConnection(); if(!socket)continue;
        socket->setParent(this);
        if(m_sockets.size()>=32) {socket->abort();socket->deleteLater();continue;}
        m_sockets.insert(socket);socket->setReadBufferSize(MaximumHeader+MaximumBody+1);
        connect(socket,&QTcpSocket::disconnected,this,[this,socket]{m_sockets.remove(socket);socket->deleteLater();});
        connect(socket,&QTcpSocket::readyRead,this,[this,socket]{readRequest(socket);});
        QTimer::singleShot(15000,socket,[socket]{if(!socket->property("upgraded").toBool())socket->disconnectFromHost();});
        if(socket->bytesAvailable())readRequest(socket);
    }
}
void ManagementServer::respond(QTcpSocket *socket,int status,const QByteArray &body,const QByteArray &type,bool head,const QByteArray &cache) {
    if(!socket || socket->state()==QAbstractSocket::UnconnectedState)return;
    socket->setProperty("handled",true);
    const QByteArray reason=status==200?"OK":status==202?"Accepted":status==400?"Bad Request":status==401?"Unauthorized":status==403?"Forbidden":status==404?"Not Found":status==409?"Conflict":status==413?"Payload Too Large":status==422?"Unprocessable Content":status==429?"Too Many Requests":status==507?"Insufficient Storage":"Service Unavailable";
    QByteArray headers="HTTP/1.1 "+QByteArray::number(status)+" "+reason+"\r\nConnection: close\r\nContent-Type: "+type+"\r\nContent-Length: "+QByteArray::number(body.size())+"\r\nCache-Control: "+cache+"\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\nContent-Security-Policy: default-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'\r\n";
    if(status==401)headers+="WWW-Authenticate: Bearer realm=\"PowerCommForwarder\"\r\n";
    headers+="\r\n";socket->write(headers);if(!head)socket->write(body);socket->disconnectFromHost();
}
void ManagementServer::error(QTcpSocket *socket,int status,const QString &code,const QString &message,const QString &resource) {
    respond(socket,status,QJsonDocument(QJsonObject{{"error",QJsonObject{{"code",code},{"message",message},{"resource",resource},{"traceId",QUuid::createUuid().toString(QUuid::WithoutBraces)}}}}).toJson(QJsonDocument::Compact));
}
void ManagementServer::readRequest(QTcpSocket *socket) {
    if(socket->property("handled").toBool() || socket->property("upgraded").toBool())return;
    const QByteArray headerBytes=socket->peek(MaximumHeader+1);
    const int end=headerBytes.indexOf("\r\n\r\n");
    if(end<0) {if(headerBytes.size()>MaximumHeader)error(socket,413,"HEADERS_TOO_LARGE","请求头超过限制");return;}
    const auto lines=headerBytes.left(end).split('\n');
    const auto first=lines.first().trimmed().split(' ');
    if(first.size()!=3 || first[2]!="HTTP/1.1" || !first[1].startsWith('/') || first[1].startsWith("//")) {error(socket,400,"INVALID_REQUEST","请求格式无效");return;}
    QHash<QByteArray,QByteArray> headers;
    for(int i=1;i<lines.size();++i) {
        const QByteArray line=lines[i].trimmed();const int colon=line.indexOf(':');
        if(colon<1) {error(socket,400,"INVALID_REQUEST","请求头无效");return;}
        const QByteArray key=line.left(colon).toLower();
        if(headers.contains(key)) {error(socket,400,"INVALID_REQUEST","不接受重复请求头");return;}
        headers.insert(key,line.mid(colon+1).trimmed());
    }
    if(headers.contains("transfer-encoding")) {error(socket,400,"INVALID_REQUEST","须使用明确 Content-Length");return;}
    bool lengthOk=true;const qint64 length=headers.contains("content-length")?headers.value("content-length").toLongLong(&lengthOk):0;
    if(!lengthOk || length<0 || length>MaximumBody) {error(socket,413,"PAYLOAD_TOO_LARGE","请求正文超过 8 MiB 限制");return;}
    const QUrl hostUrl(QString(m_options.useTls?"https://":"http://")+QString::fromLatin1(headers.value("host")));
    const QString host=hostUrl.host();
    const QStringList allowed{"localhost","127.0.0.1","::1",m_options.address.toString(),m_options.hostname};
    if(host.isEmpty() || !allowed.contains(host,Qt::CaseInsensitive) || hostUrl.port(m_options.useTls?443:80)!=port()) {error(socket,403,"INVALID_HOST","管理 Host 不匹配");return;}
    if(headers.contains("origin")) {
        const QUrl origin(QString::fromLatin1(headers.value("origin")));
        if(origin.scheme()!=hostUrl.scheme() || origin.host()!=host || origin.port(m_options.useTls?443:80)!=hostUrl.port(m_options.useTls?443:80)) {error(socket,403,"ORIGIN_REJECTED","只接受同源管理请求");return;}
    }
    const QUrl url=QUrl::fromEncoded(first[1],QUrl::StrictMode);
    if(!url.isValid()) {error(socket,400,"INVALID_REQUEST","URL 无效");return;}
    const QString path=url.path();const QString method=QString::fromLatin1(first[0]);
    const QByteArray rawPath = first[1].split('?').value(0);
    const bool apiPath = path=="/api" || path.startsWith("/api/");
    // Existing API identifiers use encodeURIComponent (including ':' and Unicode).
    // Canonical asset URLs are stricter; do not change business API ID semantics.
    if (!apiPath && (rawPath.contains('%') || !PowerComm::WebDelivery::WebBuildManifest::safeUrl(path))) {
        error(socket,404,"NOT_FOUND","资源不存在");return;
    }
    const bool health=path=="/api/v1/health/live" || path=="/api/v1/health/ready";
    const bool webHost=path=="/api/v1/web/host";
    if(path=="/api/v1/events" && headers.value("upgrade").toLower()=="websocket") {
        const QString ticket=QUrlQuery(url).queryItemValue("ticket");const qint64 expiry=m_tickets.take(ticket);
        if(method!="GET" || length!=0 || m_clients.size()>=16 || expiry<QDateTime::currentMSecsSinceEpoch()) {error(socket,401,"INVALID_TICKET","事件票据失效或连接超限");return;}
        socket->setProperty("upgraded",true);m_sockets.remove(socket);QObject::disconnect(socket,nullptr,this,nullptr);
        m_websockets.handleConnection(socket);return;
    }
    if((path=="/api" || path.startsWith("/api/")) && !health && !webHost && !constantEqual(headers.value("authorization"),"Bearer "+m_token)) {error(socket,401,"UNAUTHORIZED","请提供有效的管理令牌",path);return;}
    if((path=="/api" || path.startsWith("/api/")) && (m_pendingRequests>=32 || m_pendingBytes+length>16*1024*1024)) {
        error(socket,429,"QUEUE_FULL","管理任务队列已满，请稍后重试");return;
    }
    if(socket->bytesAvailable()<end+4+length)return;
    socket->setProperty("handled",true);
    const qint64 second=QDateTime::currentSecsSinceEpoch();if(second!=m_rateSecond){m_rateSecond=second;m_rateCount=0;}
    if(++m_rateCount>100){error(socket,429,"RATE_LIMITED","请求过于频繁");return;}
    socket->read(end+4);const QByteArray bytes=socket->read(length);
    if(m_closing){error(socket,503,"SHUTTING_DOWN","服务正在停止");return;}
    if(!(path=="/api" || path.startsWith("/api/"))) {
        if(method!="GET" && method!="HEAD"){error(socket,404,"NOT_FOUND","资源不存在");return;}
        serveStatic(socket,path,method=="HEAD");return;
    }
    if (webHost || path=="/api/v1/web/context") {
        if (method!="GET") {error(socket,404,"NOT_FOUND","资源不存在");return;}
        if (length || !url.query().isEmpty()) {error(socket,400,"WEB_QUERY_INVALID","宿主查询不接受参数");return;}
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
        respond(socket,200,QJsonDocument(result).toJson(QJsonDocument::Compact));return;
    }
    QJsonObject body;
    if(method=="POST" || method=="PUT") {
        if(!headers.value("content-type").startsWith("application/json")){error(socket,400,"INVALID_CONTENT_TYPE","须使用 application/json");return;}
        QJsonParseError parse;const auto doc=QJsonDocument::fromJson(bytes,&parse);
        if(parse.error!=QJsonParseError::NoError || !doc.isObject()){error(socket,400,"INVALID_JSON","请求正文须为 JSON 对象");return;}
        body=doc.object();
    }
    if(path=="/api/v1/events-ticket" && method=="POST") {
        const qint64 current=QDateTime::currentMSecsSinceEpoch();
        for(auto it=m_tickets.begin();it!=m_tickets.end();)if(it.value()<current)it=m_tickets.erase(it);else ++it;
        if(m_tickets.size()>=64){error(socket,429,"RATE_LIMITED","未使用事件票据过多");return;}
        const QString ticket=QString::fromLatin1(randomToken());m_tickets.insert(ticket,current+30000);
        respond(socket,200,QJsonDocument(QJsonObject{{"data",QJsonObject{{"ticket",ticket},{"expiresIn",30}}}}).toJson(QJsonDocument::Compact));return;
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
                error(socket,400,"INVALID_QUERY","补发队列查询参数未知或重复",path);return;
            }
            seen.insert(item.first);
            if (item.first=="scope") {
                if (!QRegularExpression("^[a-f0-9]{64}$").match(item.second).hasMatch()) {
                    error(socket,400,"INVALID_QUERY","scope须为完整小写SHA256",path);return;
                }
            } else if (!QRegularExpression("^[0-9]+$").match(item.second).hasMatch()) {
                error(socket,400,"INVALID_PAGINATION","队列分页参数须为非负十进制整数",path);return;
            }
            queueFilters.insert(item.first,item.second);
        }
        if (records && !seen.contains("scope")) {error(socket,400,"INVALID_QUERY","须提供scope",path);return;}
    }
    if ((path.startsWith("/api/v1/config/history/") || path=="/api/v1/config/draft/restore") && !query.isEmpty()) {
        error(socket,400,"INVALID_QUERY","历史配置操作不接受查询参数",path);return;
    }
    if(method=="GET" && (path=="/api/v1/metrics" || path=="/api/v1/forward-queue" || path=="/api/v1/storage") && !query.isEmpty()) {
        error(socket,400,"INVALID_QUERY","metrics 使用固定采样窗口，不接受查询参数",path);return;
    }
    if(path.startsWith("/api/v1/config/point-imports") || path=="/api/v1/config/import-history") {
        const bool paged=method=="GET" && (path=="/api/v1/config/import-history" || path.endsWith("/rows") || path.endsWith("/errors"));
        QSet<QString> seen;
        for(const auto &item:query.queryItems()) {
            if(!paged || (item.first!="offset" && item.first!="limit") || seen.contains(item.first)) {
                error(socket,400,"INVALID_QUERY","导入接口查询参数未知或重复",path);return;
            }
            seen.insert(item.first);
            if(!QRegularExpression("^[0-9]+$").match(item.second).hasMatch()) {
                error(socket,400,"INVALID_PAGINATION","导入分页参数须为非负十进制整数",path);return;
            }
        }
    }
    bool offsetOk=true,limitOk=true;
    const int offset=query.hasQueryItem("offset")?query.queryItemValue("offset").toInt(&offsetOk):0;
    const int limit=query.hasQueryItem("limit")?query.queryItemValue("limit").toInt(&limitOk):50;
    if(!offsetOk || !limitOk || offset<0 || offset>10000000 || limit<1 || limit>100){error(socket,400,"INVALID_PAGINATION","offset 须非负且 limit 为1至100");return;}
    QJsonObject filters;
    if (path.startsWith("/api/v1/forward-queue/")) filters=queueFilters;
    if(method=="GET" && (path=="/api/v1/points" || path=="/api/v1/logs")) {
        QString message;
        if(!listQuery(query,path,&filters,&message)) {error(socket,400,"INVALID_QUERY",message,path);return;}
    }
    if(path=="/api/v1/event-queue" && method=="GET") {
        bool valid=true;const quint64 after=query.hasQueryItem("after")?query.queryItemValue("after").toULongLong(&valid):0;
        if(!valid){error(socket,400,"INVALID_PAGINATION","after 须为非负队列序号");return;}
        const QString id=QUuid::createUuid().toString(QUuid::WithoutBraces);m_eventPages.insert(id,socket);
        connect(socket,&QTcpSocket::disconnected,this,[this,id]{m_eventPages.remove(id);});
        auto *queue=m_service->eventQueue();
        QMetaObject::invokeMethod(queue,[queue,id,after,limit]{queue->requestPage(id,after,limit);},Qt::QueuedConnection);
        return;
    }
    dispatch(socket,method,path,body,offset,limit,filters);
}
void ManagementServer::dispatch(QTcpSocket *socket,const QString &method,const QString &path,const QJsonObject &body,int offset,int limit,const QJsonObject &query) {
    const qint64 bodyBytes=QJsonDocument(body).toJson(QJsonDocument::Compact).size();
    ++m_pendingRequests;m_pendingBytes+=bodyBytes;
    const QPointer<QTcpSocket> weak(socket);const QString trace=QUuid::createUuid().toString(QUuid::WithoutBraces);
    QMetaObject::invokeMethod(m_service,[this,weak,method,path,body,offset,limit,trace,bodyBytes,query] {
        const auto reply=m_service->request(method,path,body,offset,limit,trace,query);
        QMetaObject::invokeMethod(this,[this,weak,reply,bodyBytes] {--m_pendingRequests;m_pendingBytes-=bodyBytes;if(weak)respond(weak,reply.status,QJsonDocument(reply.body).toJson(QJsonDocument::Compact));},Qt::QueuedConnection);
    },Qt::QueuedConnection);
}
void ManagementServer::broadcast(const QJsonObject &event) {
    const QString text=QString::fromUtf8(QJsonDocument(event).toJson(QJsonDocument::Compact));
    for(auto *client:QSet<QWebSocket *>(m_clients)) {
        if(client->bytesToWrite()>64*1024)client->close(QWebSocketProtocol::CloseCodePolicyViolated,"客户端消费过慢，请重新获取快照");
        else client->sendTextMessage(text);
    }
}
void ManagementServer::serveStatic(QTcpSocket *socket,const QString &requested,bool head) {
    const auto *asset=m_webBuild.find(requested);
    if(!asset){error(socket,404,"NOT_FOUND","资源不存在");return;}
    // Public assets keep stable names between releases and must be revalidated.
    static const QRegularExpression hashedAsset(QStringLiteral("^/assets/[^/]+-[A-Za-z0-9_-]{8}\\.(?:js|css)$"));
    const QByteArray cache=hashedAsset.match(requested).hasMatch()?"public, max-age=31536000, immutable":"no-cache";
    respond(socket,200,asset->bytes,asset->mimeType,head,cache);
}
}
