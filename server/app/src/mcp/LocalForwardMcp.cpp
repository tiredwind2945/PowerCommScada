#include "LocalForwardMcp.h"
#include "LocalForwardMcpPlan.h"
#include "powercommscada/app/LocalForwardWorker.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QQueue>
#include <QSet>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>
#include <QtConcurrentRun>
#include <utility>
#ifdef Q_OS_LINUX
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace powercommscada::app {
namespace {
using Status = LocalForwardWorker::Coordinator::Status;
using Reply = LocalForwardWorker::Reply;
using Store = PowerCommForwarder::LocalForwardConfigStore;
constexpr qsizetype MaxFrame = 3*1024*1024;
constexpr qsizetype MaxFile = 2*1024*1024;
constexpr qsizetype MaxBatch = 40*1024*1024;
constexpr int MaxBatches = 4;
constexpr int MaxJobs = 4;
constexpr int MaxInFlightJobs = 3;
constexpr qint64 LifetimeMs=24*60*60*1000;
using Peer = QPointer<QLocalSocket>;

QJsonObject error(const QString &code) { return {{"ok",false},{"code",code}}; }

bool integer(const QJsonValue &value,int low,int high) {
    const auto number=value.toInt(-1);
    return number>=low && number<=high && number==value.toDouble(-1);
}

bool ownerPeer(QLocalSocket *socket) {
#ifdef Q_OS_LINUX
    struct ucred credentials {};
    socklen_t size=sizeof(credentials);
    return socket && getsockopt(int(socket->socketDescriptor()),SOL_SOCKET,SO_PEERCRED,&credentials,&size)==0
        && size==sizeof(credentials) && credentials.uid==geteuid();
#else
    Q_UNUSED(socket);
    return false;
#endif
}

bool fields(const QJsonObject &value,const QSet<QString> &allowed) {
    for (const auto &key:value.keys()) if (!allowed.contains(key)) return false;
    return true;
}

QString identifier() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }

QString argumentDigest(const QJsonObject &args) {
    return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(args).toJson(QJsonDocument::Compact),
        QCryptographicHash::Sha256).toHex());
}

QJsonObject page(const QJsonArray &data,const QJsonObject &params) {
    const int offset=params.value("offset").toInt();
    const int limit=params.value("limit").toInt(20);
    if ((params.contains("offset") && !integer(params.value("offset"),0,1000000)) ||
        (params.contains("limit") && !integer(params.value("limit"),1,100))) return error("PAGING_INVALID");
    QJsonArray rows;
    for (qsizetype i=offset;i<data.size() && rows.size()<limit;++i) rows.append(data[i]);
    return {{"offset",offset},{"total",data.size()},{"rows",rows},
        {"nextOffset",offset+rows.size()<data.size()?QJsonValue(offset+rows.size()):QJsonValue()}};
}
}

struct LocalForwardMcp::Impl {
    struct Batch {
        qint64 created=0;
        QString grant;
        qsizetype size=0;
        QList<forward_mcp::File> files;
    };
    struct Job {
        qint64 created=0;
        QString grant, state="preparing";
        QJsonObject args;
        QList<forward_mcp::File> files;
        forward_mcp::Plan plan;
    };

    LocalForwardMcp &owner;
    LocalForwardWorker &worker;
    QString path, instanceId, origin;
    QLocalServer listener;
    QThreadPool pool;
    QElapsedTimer clock;
    QTimer expiry;
    QHash<QString,Batch> batches;
    QHash<QString,Job> jobs;
    QQueue<QString> pending;
    QSet<QLocalSocket*> connections;
    QString executing;
    int expiredBatches=0, expiredJobs=0, refused=0;

    Impl(LocalForwardMcp &owner,LocalForwardWorker &worker,QString directory,QString instanceId,QString origin)
        : owner(owner),worker(worker),path(QDir(directory).filePath("codex-mcp.sock")),
          instanceId(std::move(instanceId)),origin(std::move(origin)) {
        pool.setMaxThreadCount(1);
        clock.start();
        expiry.setInterval(60000);
        QObject::connect(&expiry,&QTimer::timeout,&owner,[this] { prune(); });
        listener.setMaxPendingConnections(8);
        listener.setSocketOptions(QLocalServer::UserAccessOption);
        QObject::connect(&listener,&QLocalServer::newConnection,&owner,[this] { accept(); });
    }

    ~Impl() {
        expiry.stop();
        listener.close();
        for (auto *peer:std::as_const(connections)) {
            peer->disconnect(&owner);
            peer->abort();
        }
        pool.waitForDone();
    }

    bool start() {
#ifdef Q_OS_LINUX
        if (!listener.listen(path)) {
            QLocalSocket probe;
            probe.connectToServer(path);
            if (probe.waitForConnected(200) ||
                (probe.error()!=QLocalSocket::ConnectionRefusedError && probe.error()!=QLocalSocket::ServerNotFoundError) ||
                !QLocalServer::removeServer(path) || !listener.listen(path)) return false;
        }
        expiry.start();
#endif
        return true;
    }

    void prune() {
        const auto now=clock.elapsed();
        for (auto i=batches.begin();i!=batches.end();) {
            if (now-i->created>=LifetimeMs) { i=batches.erase(i); ++expiredBatches; }
            else ++i;
        }
        for (auto i=jobs.begin();i!=jobs.end();) {
            if (i->state!="preparing" && now-i->created>=LifetimeMs) { i=jobs.erase(i); ++expiredJobs; }
            else ++i;
        }
    }

    void accept() {
        while (auto *socket=listener.nextPendingConnection()) {
            if (connections.size()>=8 || !ownerPeer(socket)) { socket->deleteLater(); ++refused; continue; }
            connections.insert(socket);
            socket->setReadBufferSize(MaxFrame+1);
            QObject::connect(socket,&QLocalSocket::disconnected,&owner,[this,socket] {
                connections.remove(socket); socket->deleteLater();
            });
            QObject::connect(socket,&QLocalSocket::readyRead,&owner,[this,socket] { receive(socket); });
            QTimer::singleShot(20000,socket,[socket] { socket->disconnectFromServer(); });
            receive(socket);
        }
    }

    void receive(QLocalSocket *socket) {
        if (socket->property("received").toBool()) {
            if (socket->bytesAvailable()) socket->abort();
            return;
        }
        if (!socket->canReadLine() && socket->bytesAvailable()<=MaxFrame) return;
        socket->setProperty("received",true);
        const auto line=socket->readLine(MaxFrame+1);
        const auto doc=QJsonDocument::fromJson(line);
        const auto request=doc.object();
        if (line.size()>MaxFrame || !line.endsWith('\n') || socket->bytesAvailable() || !doc.isObject() ||
            request.size()!=4 || request.value("schemaVersion")!=1 || request.value("instanceId")!=instanceId ||
            !request.value("method").isString() || !request.value("params").isObject()) {
            send(socket,error("MCP_FRAME_INVALID"));
            return;
        }
        const Peer peer(socket);
        worker.mcpGrant().then(&owner,[this,peer,request](const Reply &reply) {
            if (!peer) return;
            if (reply.status!=Status::Ok) { send(peer,error(reply.code)); return; }
            if (!reply.catalog.value("enabled").toBool()) { send(peer,error("MCP_DISABLED")); return; }
            prune();
            dispatch(peer,reply.catalog.value("authzVersion").toString(),
                request.value("method").toString(),request.value("params").toObject());
        });
    }

    void send(const Peer &peer,QJsonObject message) const {
        if (!peer || !ownerPeer(peer)) return;
        message.insert("schemaVersion",1);
        message.insert("instanceId",instanceId);
        const auto draftId=message.value("draftId").toString();
        if (message.value("state")=="saved" && message.value("draftAvailable")!=false &&
            Store::validDraftId(draftId)) {
            QUrl url(origin);
            url.setPath("/engineering");
            QUrlQuery query;
            query.addQueryItem("mcpDraft",draftId);
            url.setQuery(query);
            message.insert("reviewUrl",url.toString(QUrl::FullyEncoded));
        }
        if (!message.contains("ok")) message.insert("ok",true);
        auto bytes=QJsonDocument(message).toJson(QJsonDocument::Compact);
        if (bytes.size()>=MaxFrame) {
            bytes=QJsonDocument(QJsonObject{{"schemaVersion",1},{"instanceId",instanceId},
                {"ok",false},{"code","MCP_RESPONSE_LIMIT"}}).toJson(QJsonDocument::Compact);
        }
        peer->write(bytes+'\n');
        peer->disconnectFromServer();
    }

    void authorizedReply(const Peer &peer,const QString &grant,QJsonObject response,int attempts=0) {
        worker.mcpGrant().then(&owner,[this,peer,grant,response=std::move(response),attempts](const Reply &reply) {
            if (!peer) return;
            if (reply.status!=Status::Ok) {
                if (reply.code=="WORKER_BUSY" && attempts<3) {
                    QTimer::singleShot(50*(1<<attempts),&owner,[this,peer,grant,response,attempts] {
                        if (peer) authorizedReply(peer,grant,response,attempts+1);
                    });
                } else if (response.value("state")=="saved") {
                    send(peer,error("SAVE_OUTCOME_UNKNOWN"));
                } else {
                    send(peer,error(reply.code));
                }
                return;
            }
            if (!reply.catalog.value("enabled").toBool() || reply.catalog.value("authzVersion")!=grant)
                send(peer,error("MCP_GRANT_CHANGED"));
            else send(peer,response);
        });
    }

    QJsonObject stage(const QString &grant,const QJsonObject &params) {
        if (!fields(params,{"name","raw","sha256","batchId","fileId"})) return error("FILE_INVALID");
        const auto name=params.value("name").toString();
        const auto suffix=QFileInfo(name).suffix().toLower();
        const auto encoded=params.value("raw").toString().toLatin1();
        const auto raw=QByteArray::fromBase64Encoding(encoded,QByteArray::AbortOnBase64DecodingErrors);
        if (name.isEmpty() || name.size()>256 || name.contains(u'/') || name.contains(u'\\') || name.contains(u'\0') ||
            !QSet<QString>{"csv","tsv","txt","xls","xlsx"}.contains(suffix) ||
            !raw || raw.decoded.isEmpty() || raw.decoded.size()>MaxFile || raw.decoded.toBase64()!=encoded)
            return error("FILE_INVALID");
        const auto hash=QString::fromLatin1(QCryptographicHash::hash(raw.decoded,QCryptographicHash::Sha256).toHex());
        if (params.value("sha256")!=hash) return error("FILE_DIGEST_MISMATCH");

        const auto batchId=params.value("batchId").toString();
        const auto fileId=params.value("fileId").toString();
        if (!Store::validDraftId(batchId) || !Store::validDraftId(fileId)) return error("FILE_ID_INVALID");
        if (!batches.contains(batchId)) {
            if (batches.size()>=MaxBatches) {
                auto oldest=batches.begin();
                for (auto i=batches.begin();i!=batches.end();++i)
                    if (i->created<oldest->created) oldest=i;
                batches.erase(oldest); ++expiredBatches;
            }
            batches.insert(batchId,{clock.elapsed(),grant,0,{}});
        }
        auto it=batches.find(batchId);
        if (it->grant!=grant) return error("BATCH_NOT_FOUND");
        for (const auto &file:it->files) {
            if (file.id!=fileId) continue;
            if (file.sha256!=hash || file.name!=name) return error("FILE_ID_REUSED");
            return {{"batchId",batchId},{"fileId",fileId},{"name",name},{"sha256",hash},{"size",raw.decoded.size()}};
        }
        if (it->files.size()>=100 || it->size+raw.decoded.size()>MaxBatch) return error("BATCH_FILE_LIMIT");
        it->size+=raw.decoded.size();
        it->files.append({fileId,name,hash,raw.decoded});
        return {{"batchId",batchId},{"fileId",fileId},{"name",name},{"sha256",hash},{"size",raw.decoded.size()}};
    }

    QJsonObject jobView(const QString &id,const Job &job,const QJsonObject &params) const {
        const auto view=params.value("view").toString("files");
        if (view!="files" && view!="issues" && view!="mappings") return error("VIEW_INVALID");
        const auto &items=view=="issues"?job.plan.issues:view=="mappings"?job.plan.mappings:job.plan.files;
        auto response=page(items,params);
        response.insert("jobId",id);
        response.insert("state",job.state);
        response.insert("summary",job.plan.summary);
        response.insert("issueCount",job.plan.issues.size());
        response.insert("baseGeneration",QString::number(job.plan.generation));
        if (!job.plan.sha256.isEmpty()) response.insert("sha256",QString::fromLatin1(job.plan.sha256));
        if (!job.plan.baseDraftId.isEmpty()) response.insert("baseDraftId",job.plan.baseDraftId);
        return response;
    }

    void startNext() {
        if (!executing.isEmpty() || pending.isEmpty()) return;
        const auto id=pending.dequeue();
        const auto it=jobs.constFind(id);
        if (it==jobs.cend()) { startNext(); return; }
        executing=id;
        const auto parentId=it->args.value("baseDraftId").toString();
        worker.mcpSnapshot(parentId).then(&owner,[this,id,parentId](Reply reply) {
            if (reply.status!=Status::Ok) {
                forward_mcp::Plan result;
                result.issues.append(error(reply.code));
                finish(id,std::move(result));
                return;
            }
            const auto job=jobs.value(id);
            const auto parentSha256=reply.draft.value("sha256").toString().toLatin1();
            QtConcurrent::run(&pool,[snapshot=std::move(reply.snapshot),job,parentId,parentSha256]() mutable {
                auto result=forward_mcp::prepare(std::move(snapshot),job.files,job.args);
                result.baseDraftId=parentId;
                result.baseDraftSha256=parentSha256;
                return result;
            }).then(&owner,[this,id](forward_mcp::Plan result) { finish(id,std::move(result)); })
                .onFailed(&owner,[this,id] {
                    forward_mcp::Plan failed; failed.issues.append(error("PREPARE_FAILED"));
                    finish(id,std::move(failed));
                });
        });
    }

    void finish(const QString &id,forward_mcp::Plan plan) {
        auto it=jobs.find(id);
        if (it!=jobs.end()) {
            it->state=plan.configuration.isEmpty()?"needs_input":"ready";
            it->plan=std::move(plan);
            it->files.clear();
        }
        executing.clear();
        startNext();
    }

    QJsonObject prepare(const QString &grant,const QJsonObject &params) {
        if (!fields(params,{"batchId","requestId","baseDraftId","sources","fileOrder","channelIds","useFilenameIp","selection"}) ||
            (!params.contains("batchId") && !params.contains("selection")) ||
            (params.contains("batchId") && !Store::validDraftId(params.value("batchId").toString())) ||
            (params.contains("baseDraftId") && !Store::validDraftId(params.value("baseDraftId").toString())) ||
            (params.contains("requestId") && !Store::validDraftId(params.value("requestId").toString())) ||
            (params.contains("useFilenameIp") && !params.value("useFilenameIp").isBool()) ||
            (params.contains("selection") && !params.value("selection").isObject())) return error("PLAN_REQUEST_INVALID");
        for (const auto &key:{QStringLiteral("sources"),QStringLiteral("fileOrder"),QStringLiteral("channelIds")}) {
            if (params.contains(key) && (!params.value(key).isArray() || params.value(key).toArray().size()>100))
                return error("PLAN_REQUEST_INVALID");
        }
        const auto id=params.value("requestId").toString(identifier());
        const auto found=jobs.constFind(id);
        if (found!=jobs.cend())
            return found->grant==grant && found->args==params ? jobView(id,*found,{}) : error("JOB_ID_REUSED");
        if (jobs.size()>=MaxJobs) {
            auto oldest=jobs.end();
            for (auto i=jobs.begin();i!=jobs.end();++i)
                if ((i->state=="saved" || i->state=="needs_input" || i->grant!=grant) && i->state!="preparing" &&
                    (oldest==jobs.end() || i->created<oldest->created)) oldest=i;
            if (oldest!=jobs.end()) { jobs.erase(oldest); ++expiredJobs; }
        }
        if (jobs.size()>=MaxJobs || pending.size()+!executing.isEmpty()>=MaxInFlightJobs) {
            ++refused;
            return error("PLAN_QUEUE_FULL");
        }
        auto batch=batches.constFind(params.value("batchId").toString());
        if (params.contains("batchId") && (batch==batches.cend() || batch->grant!=grant)) return error("BATCH_NOT_FOUND");
        jobs.insert(id,{clock.elapsed(),grant,"preparing",params,batch==batches.cend()?QList<forward_mcp::File>{}:batch->files,{}});
        pending.enqueue(id);
        startNext();
        return {{"jobId",id},{"state","preparing"}};
    }

    void listContext(const Peer &peer,const QString &grant,const QJsonObject &params) {
        worker.mcpSnapshot({}).then(&owner,[this,peer,grant,params](const Reply &reply) {
            if (reply.status!=Status::Ok) { authorizedReply(peer,grant,error(reply.code)); return; }
            QJsonObject response{{"generation",QString::number(reply.snapshot.generation)},
                {"sha256",QString::fromLatin1(reply.snapshot.sha256)},
                {"queue",QJsonObject{{"running",!executing.isEmpty()},{"waiting",pending.size()},
                    {"refused",refused},{"expiredBatches",expiredBatches},{"expiredJobs",expiredJobs}}}};
            for (const auto &key:{QStringLiteral("channels"),QStringLiteral("destinations")}) {
                QJsonArray rows;
                for (const auto &entry:reply.snapshot.configuration.value(key).toArray()) {
                    const auto item=entry.toObject();
                    auto row=QJsonObject{{"id",item.value("id")},{"name",item.value("name")},
                        {"enabled",item.value("enabled").toBool(true)},{"protocol",item.value("protocol")},
                        {"address",item.value("address")},{"port",item.value("port")}};
                    if (key=="channels") {
                        const auto file=item.value("pointTable").toObject().value("file").toObject();
                        if (!file.isEmpty()) row.insert("fileName",file.value("name"));
                    }
                    rows.append(row);
                }
                const auto result=page(rows,params);
                if (result.value("ok")==false) { authorizedReply(peer,grant,result); return; }
                response.insert(key,result);
            }
            authorizedReply(peer,grant,response);
        });
    }

    QJsonObject receipt(const QString &id,const Job &job) const {
        const auto &plan=job.plan;
        return {{"jobId",id},{"state","saved"},{"draftId",id},
            {"baseGeneration",QString::number(plan.generation)},{"sha256",QString::fromLatin1(plan.sha256)},
            {"summary",plan.summary},{"requestSha256",argumentDigest(job.args)}};
    }

    void findJob(const Peer &peer,const QString &grant,const QJsonObject &params,bool save) {
        const auto id=params.value("jobId").toString();
        if (!Store::validDraftId(id)) { authorizedReply(peer,grant,error("JOB_ID_INVALID")); return; }
        worker.mcpReceipt(id).then(&owner,[this,peer,grant,params,id,save](const Reply &original) {
            if (original.status!=Status::Ok) { authorizedReply(peer,grant,error(original.code)); return; }
            auto job=jobs.find(id);
            if (!original.catalog.isEmpty()) {
                auto response=original.catalog;
                if (!save && job!=jobs.end() && job->grant==grant) {
                    response.insert("details",jobView(id,*job,params));
                }
                authorizedReply(peer,grant,response);
                return;
            }
            if (!peer) return;
            if (job==jobs.end() || job->grant!=grant) { authorizedReply(peer,grant,error("JOB_NOT_FOUND")); return; }
            if (!save) { authorizedReply(peer,grant,jobView(id,*job,params)); return; }
            if (job->state!="ready") { authorizedReply(peer,grant,error("PLAN_NOT_READY")); return; }
            const auto &plan=job->plan;
            Store::McpSave write{grant.toLongLong(),plan.sha256,receipt(id,*job),plan.baseDraftId,plan.baseDraftSha256};
            worker.mcpSave(id,plan.configuration,plan.generation,std::move(write)).then(&owner,
                [this,peer,grant,id](const Reply &result) {
                    if (result.status==Status::Ok) {
                        auto saved=jobs.find(id);
                        if (saved!=jobs.end()) {
                            saved->state="saved";
                            saved->plan.configuration={};
                        }
                    }
                    authorizedReply(peer,grant,result.status==Status::Ok?result.catalog:error(result.code));
                });
        });
    }

    void dispatch(const Peer &peer,const QString &grant,const QString &method,const QJsonObject &params) {
        if (method=="stage") { authorizedReply(peer,grant,stage(grant,params)); return; }
        if (method=="forward_prepare_draft") {
            const auto id=params.value("requestId").toString();
            if (id.isEmpty() || !Store::validDraftId(id)) {
                authorizedReply(peer,grant,prepare(grant,params));
            } else {
                worker.mcpReceipt(id).then(&owner,[this,peer,grant,params](const Reply &reply) {
                    if (reply.status!=Status::Ok) { authorizedReply(peer,grant,error(reply.code)); return; }
                    if (!peer) return;
                    auto response=reply.catalog;
                    if (response.isEmpty()) response=prepare(grant,params);
                    else if (response.value("requestSha256")!=argumentDigest(params)) response=error("JOB_ID_REUSED");
                    authorizedReply(peer,grant,response);
                });
            }
            return;
        }
        if (method=="forward_list_context" && fields(params,{"limit","offset"})) { listContext(peer,grant,params); return; }
        if (method=="forward_get_job" && fields(params,{"jobId","view","limit","offset"})) { findJob(peer,grant,params,false); return; }
        if (method=="forward_save_draft" && fields(params,{"jobId"})) { findJob(peer,grant,params,true); return; }
        if (method=="forward_get_draft_status" && fields(params,{"draftId"})) {
            const auto id=params.value("draftId").toString();
            if (!Store::validDraftId(id)) { authorizedReply(peer,grant,error("DRAFT_ID_INVALID")); return; }
            worker.mcpDraftStatus(id).then(&owner,[this,peer,grant](const Reply &reply) {
                authorizedReply(peer,grant,reply.status==Status::Ok?reply.catalog:error(reply.code));
            });
            return;
        }
        authorizedReply(peer,grant,error("METHOD_INVALID"));
    }
};

LocalForwardMcp::LocalForwardMcp(LocalForwardWorker &worker,QString directory,QString instanceId,QString origin)
    : d(std::make_unique<Impl>(*this,worker,std::move(directory),std::move(instanceId),std::move(origin))) {}
LocalForwardMcp::~LocalForwardMcp()=default;
bool LocalForwardMcp::start() { return d->start(); }
}
