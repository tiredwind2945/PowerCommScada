#include "powercommscada/project/PointFilePreview.h"
#include "powercommscada/integration/forward/LocalForwardRuntimeModel.h"
#include "powercommscada/app/LocalForwardWorker.h"
#include "application/LocalForwardConfigBackup.h"
#include "powercommscada/integration/forward/LocalRuntimeClient.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QMutexLocker>
#include <QPromise>
#include <QSet>
#include <QHash>
#include <QTimer>
#include <algorithm>
#include <memory>
#include <utility>
#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace powercommscada::app {
using Store = PowerCommForwarder::LocalForwardConfigStore;
using Backup = PowerCommForwarder::LocalForwardConfigBackup;
using Coordinator = LocalForwardWorker::Coordinator;
using Reply = LocalForwardWorker::Reply;

class LocalForwardWorker::Worker final : public QObject {
public:
    Worker(QString directory,QString socket) : m_directory(std::move(directory)),m_socket(std::move(socket)) {}
    bool initialize(QString *error) {
        const QFileInfo initial(m_directory);
        if (!initial.isAbsolute() || QDir::cleanPath(m_directory)!=m_directory || initial.isSymLink()) {
            *error="invalid local configuration directory"; return false;
        }
        if (!initial.exists()) {
            if (!QDir().mkpath(m_directory)
                || !QFile::setPermissions(m_directory,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner)) {
                *error="invalid local configuration directory"; return false;
            }
        }
        const QFileInfo info(m_directory);
        const auto others=QFileDevice::ReadGroup|QFileDevice::WriteGroup|QFileDevice::ExeGroup
            |QFileDevice::ReadOther|QFileDevice::WriteOther|QFileDevice::ExeOther;
        if (!info.isDir() || info.isSymLink() || info.canonicalFilePath()!=m_directory
            || (info.permissions() & others)
#ifdef Q_OS_UNIX
            || info.ownerId()!=uint(geteuid())
#endif
            ) {
            *error="local configuration directory is not private"; return false;
        }
        m_store=std::make_unique<Store>(m_directory);
        if (!m_store->open(error)) return false;
        const auto initialSnapshot=m_store->read();
        if (!initialSnapshot.ok()) { *error=initialSnapshot.error; return false; }
        m_snapshot=initialSnapshot.snapshot;
        m_coordinator=std::make_unique<Coordinator>(*m_store,m_socket);
        m_timer=std::make_unique<QTimer>(); m_timer->setInterval(2000);
        QObject::connect(m_timer.get(),&QTimer::timeout,this,[this] {
            if (m_needReconcile) {
                const auto result=m_coordinator->reconcile();
                remember(result);
                if (result.status != Coordinator::Status::Unknown) m_needReconcile=false;
            } else {
                const auto result=m_coordinator->inspectSnapshot(m_snapshot);
                if (result.status==Coordinator::Status::Unknown || result.code=="RUNTIME_MISMATCH") m_needReconcile=true;
            }
        });
        m_timer->start(); return true;
    }
    Reply draftReply(const Store::DraftResult &value) {
        Reply reply;
        reply.status=value.ok()?Coordinator::Status::Ok:value.status==Store::Status::Conflict?Coordinator::Status::Conflict:value.status==Store::Status::Invalid?Coordinator::Status::Invalid:Coordinator::Status::StorageError;
        reply.code=value.ok()?"OK":value.error;
        if (value.ok()) {
            const auto &draft=value.draft;
            reply.draft={{"draftId",draft.id},{"state",draft.state},{"baseGeneration",QString::number(draft.baseGeneration)},
                {"sha256",QString::fromLatin1(draft.candidate.sha256)},
                {"publishedGeneration",draft.publishedGeneration<0?QJsonValue(QJsonValue::Null):QJsonValue(QString::number(draft.publishedGeneration))}};
            if (draft.fromMcp) reply.draft.insert("source","codexMcp");
        }
        return reply;
    }
    Reply saveDraft(const QString &id,const QJsonObject &configuration,qint64 base) {
        for(const auto &entry:configuration.value("channels").toArray()){
            const auto channel=entry.toObject();QString error;
            if(channel.contains("pointTable")&&!integration::forward_::validateLocalForwardPointTable(channel.value("id").toString(),channel.value("pointTable").toObject(),&error))
                return {Coordinator::Status::Invalid,{}, {},"SOURCE_BASELINE_INVALID",error,false,{}};
        }
        return draftReply(m_store->saveDraft(id,configuration,base));
    }
    Reply mcpGrant(std::optional<bool> enabled, const QString &actor) {
        if (enabled && !m_store->setMcpGrant(*enabled,actor))
            return {Coordinator::Status::StorageError,{},{},"MCP_GRANT_WRITE_FAILED"};
        const auto grant=m_store->mcpGrant();
        if (!grant) return {Coordinator::Status::StorageError,{},{},"MCP_GRANT_UNAVAILABLE"};
        Reply reply{Coordinator::Status::Ok,{},{},"OK"};
        reply.catalog={{"enabled",grant->enabled},{"authzVersion",QString::number(grant->version)}};
        return reply;
    }
    Reply mcpSnapshot(const QString &baseDraftId) {
        auto current=read();
        if (current.status!=Coordinator::Status::Ok || baseDraftId.isEmpty()) return current;
        auto parent=readDraft(baseDraftId,true);
        if (parent.status!=Coordinator::Status::Ok) return parent;
        if (parent.draft.value("state")!="draft" ||
            parent.draft.value("baseGeneration")!=QString::number(current.snapshot.generation))
            return {Coordinator::Status::Conflict,{},{},"BASE_DRAFT_CHANGED"};
        parent.snapshot.generation=current.snapshot.generation;
        return parent;
    }
    Reply mcpReceipt(const QString &id) {
        const auto value=m_store->mcpReceipt(id);
        if (!value) return {Coordinator::Status::StorageError,{},{},"MCP_RECEIPT_UNAVAILABLE"};
        Reply reply{Coordinator::Status::Ok,{},{},"OK"};
        reply.catalog=*value;
        if (!value->isEmpty()) {
            const auto current=readDraft(id);
            if (current.status==Coordinator::Status::Ok) reply.catalog.insert("draft",current.draft);
            else if (current.code=="DRAFT_NOT_FOUND") reply.catalog.insert("draftAvailable",false);
            else return current;
        }
        return reply;
    }
    Reply mcpSave(const QString &id,const QJsonObject &configuration,qint64 base,const Store::McpSave &save) {
        auto original=mcpReceipt(id);
        if (original.status!=Coordinator::Status::Ok || !original.catalog.isEmpty()) return original;
        const auto result=m_store->saveDraft(id,configuration,base,&save);
        return result.ok()?mcpReceipt(id):draftReply(result);
    }
    Reply mcpDraftStatus(const QString &id) {
        auto reply=readDraft(id);
        if (reply.status!=Coordinator::Status::Ok) return reply;
        const auto runtime=m_coordinator->inspectSnapshot(m_snapshot);
        const auto published=reply.draft.value("publishedGeneration").toString();
        const auto digest=reply.draft.value("sha256").toString();
        reply.catalog={{"draft",reply.draft},{"published",!published.isEmpty()},
            {"savedGeneration",QString::number(m_snapshot.generation)},
            {"savedSha256",QString::fromLatin1(m_snapshot.sha256)},
            {"runtimeCode",runtime.code},{"runtimeState",runtime.runtimeState},
            {"runtimeMatchesDraft",runtime.actualGeneration>=0 && published==QString::number(runtime.actualGeneration)
                && digest==runtime.actualSha256}};
        if (runtime.actualGeneration>=0) {
            reply.catalog.insert("runtimeGeneration",QString::number(runtime.actualGeneration));
            reply.catalog.insert("runtimeSha256",runtime.actualSha256);
        }
        return reply;
    }
    Reply readDraft(const QString &id,bool includeConfiguration=false) {
        const auto value=m_store->readDraft(id,includeConfiguration);auto reply=draftReply(value);
        if(value.ok()&&includeConfiguration)reply.snapshot=value.draft.candidate;
        return reply;
    }
    Reply listDrafts() {
        const auto value=m_store->listDrafts();Reply reply;
        reply.status=value.ok()?Coordinator::Status::Ok:Coordinator::Status::StorageError;reply.code=value.ok()?"OK":value.error;
        for(const auto &draft:value.drafts){Store::DraftResult entry;entry.status=Store::Status::Ok;entry.draft=draft;reply.drafts.append(draftReply(entry).draft);}
        return reply;
    }
    Reply discardDraft(const QString &id,qint64 base,const QByteArray &sha) {return draftReply(m_store->discardDraft(id,base,sha));}
    Reply publishDraft(const QString &id) {
        const auto result=m_coordinator->publishDraft(id);
        m_needReconcile=result.status==Coordinator::Status::Unknown;
        auto reply=from(result); reply.draft=readDraft(id).draft; return reply;
    }
    Reply rebuild(const QString &id, qint64 generation) {
        const auto result = m_coordinator->rebuild(id, generation);
        m_needReconcile = result.status == Coordinator::Status::Unknown;
        auto reply = from(result);
        reply.draft = readDraft(id).draft;
        return reply;
    }
    Reply controlRoutes(LocalForwardControlConfig::Action a,const QJsonObject &input,const QString &actor,
                       const LocalForwardWorker::ControlCommitLease &lease){
        using A=LocalForwardControlConfig::Action;
        Reply out;
        const bool mutation=a!=A::Read&&a!=A::TargetRead&&a!=A::Backup&&a!=A::JournalBackup;
        const auto held=mutation&&lease?lease():std::shared_ptr<void>{};
        if(mutation&&!held){out.controlHttpStatus=403;out.code="CONTROL_ROUTES_FORBIDDEN";return out;}
        const auto acquisition=m_store->read();
        if(!acquisition.ok()){out.code="CONTROL_ROUTES_UNAVAILABLE";return out;}
        if(!m_controlConfig)m_controlConfig=std::make_unique<LocalForwardControlConfig>(m_directory);
        const auto &snapshot=acquisition.snapshot;
        const auto result=m_controlConfig->run(a,input,snapshot.generation,snapshot.sha256,snapshot.configuration,actor,
            [&]{return bool(held);});
        out.controlHttpStatus=result.status;out.code=result.code;out.catalog=result.body;
        if(result.status==200&&(a==A::RetryApply||
            (a==A::Publish&&input.value("activationPolicy")=="local104OnActivation"))){
            // The authorized SQLite commit is already final. This IPC can only reload
            // that published version; never retry the publication or a command.
            const auto routes=result.body.value("generation").toString().toLongLong();
            QString state="notApplied",reason="unavailable";
            if(routes>0){
                const auto reload=m_coordinator->reloadControl(snapshot,routes);
                if(reload.unknown){state="unknown";reason="unconfirmed";}
                else if(reload.ok&&reload.generation==snapshot.generation&&
                    reload.configSha256==QString::fromLatin1(snapshot.sha256)){
                    state=reload.code=="CONTROL_DISABLED"?"disabled":"active";reason.clear();
                }else if(reload.code=="CONTROL_RELOAD_UNSUPPORTED")reason="unsupported";
                else if(reload.code=="CONNECT_FAILED")reason="unavailable";
                else if(reload.state!="running")reason="notRunning";
                else if(reload.code=="CONTROL_RELOAD_CONFLICT")reason="configurationChanged";
                else reason="rejected";
            }
            out.catalog.insert("runtimeApplyState",state);
            if(!reason.isEmpty())out.catalog.insert("runtimeApplyReason",reason);
        }
        return out;
    }
    Reply read() {
        const auto value=m_store->read();
        return value.ok() ? Reply{Coordinator::Status::Ok,value.snapshot,{},"OK",{},false,{}}
                          : Reply{Coordinator::Status::StorageError,{}, {},value.error,{},false,{}};
    }
    Reply readDirectory(bool includeSourceFiles) {
        auto snapshot=m_snapshot;
        const auto configuration=snapshot.configuration;
        QHash<QString,int> pointCounts, mappingCounts;
        for (const auto &value:configuration.value("points").toArray()) ++pointCounts[value.toObject().value("channelId").toString()];
        for (const auto &value:configuration.value("mappings").toArray()) ++mappingCounts[value.toObject().value("destinationId").toString()];
        QJsonObject pointsByChannel, mappingsByDestination;
        for (auto it=pointCounts.cbegin();it!=pointCounts.cend();++it) pointsByChannel.insert(it.key(),it.value());
        for (auto it=mappingCounts.cbegin();it!=mappingCounts.cend();++it) mappingsByDestination.insert(it.key(),it.value());
        QJsonArray channels;
        for(const auto &entry:configuration.value("channels").toArray()){
            auto channel=entry.toObject();const auto table=channel.take("pointTable").toObject();
            if(includeSourceFiles&&!table.isEmpty()){channel["sourceFile"]=table.value("file");channel["sourceResolutions"]=table.value("resolutions");}
            if(!includeSourceFiles) channel.remove("scl");
            channels.append(channel);
        }
        snapshot.configuration=QJsonObject{{"schemaVersion",1},
            {"channels",channels},
            {"destinations",configuration.value("destinations")},
            {"pointCounts",pointsByChannel},{"mappingCounts",mappingsByDestination}};
        return {Coordinator::Status::Ok,snapshot,{},"OK",{},false,{}};
    }
    Reply readSelection(const QJsonObject &query) {
        if (query.value("generation").toString()!=QString::number(m_snapshot.generation)
            || query.value("sha256").toString()!=QString::fromLatin1(m_snapshot.sha256))
            return {Coordinator::Status::Conflict,{}, {},"CONFIGURATION_CHANGED",QStringLiteral("当前配置已变化，请刷新转发配置。"),false,{}};
        const auto configuration=m_snapshot.configuration;
        const auto mappings=configuration.value("mappings").toArray();
        QSet<QString> ids;for(const auto &value:mappings)ids.insert(value.toObject().value("pointId").toString());
        QJsonArray points;for(const auto &value:configuration.value("points").toArray())if(ids.contains(value.toObject().value("id").toString()))points.append(value);
        auto snapshot=m_snapshot;
        snapshot.configuration=QJsonObject{{"schemaVersion",1},{"channels",configuration.value("channels")},
            {"destinations",configuration.value("destinations")},{"mappings",mappings},{"points",points}};
        return {Coordinator::Status::Ok,snapshot,{},"OK",{},false,{}};
    }
    Reply readCatalog(const QJsonObject &query) {
        if (query.value("generation").toString()!=QString::number(m_snapshot.generation)
            || query.value("sha256").toString()!=QString::fromLatin1(m_snapshot.sha256))
            return {Coordinator::Status::Conflict,{}, {},"CONFIGURATION_CHANGED",QStringLiteral("当前配置已变化，请刷新点表。"),false,{}};
        const auto config=m_snapshot.configuration;
        const auto channel=query.value("channelId").toString(), destination=query.value("destinationId").toString();
        const auto exact=query.value("pointId").toString(), search=query.value("q").toString();
        const auto kind=query.value("kind").toString(), after=query.value("after").toString(), pointType=query.value("pointType").toString();
        const auto pageNumber=query.value("pageNumber").toString();
        const bool sourceOrder=query.value("order").toString()=="source";
        const bool numbered=!pageNumber.isEmpty(), lastRequested=pageNumber=="last", nameOrId=query.value("searchFields").toString()=="nameId";
        const int limit=query.value("limit").toInt();
        const int requested=lastRequested?1:pageNumber.toInt();
        const qint64 start=numbered?qint64(requested-1)*limit:0;
        QSet<QString> mapped;
        if (!destination.isEmpty()) for (const auto &v:config.value("mappings").toArray()) {
            const auto m=v.toObject(); if (m.value("destinationId").toString()==destination && m.value("enabled").toBool(true)) mapped.insert(m.value("pointId").toString());
        }
        QHash<QString,bool> enabled;
        for (const auto &v:config.value("channels").toArray()) {const auto c=v.toObject();enabled.insert(c.value("id").toString(),c.value("enabled").toBool(true));}
        QJsonArray rows,lastPage,cursors{QString()}; int count=0; QString last,previous,lastPagePrevious; bool more=false;
        const auto allPoints=config.value("points").toArray();
        QList<QJsonObject> channelPoints;
        if (sourceOrder) {
            for(const auto &value:allPoints) {
                const auto point=value.toObject();
                if(channel.isEmpty() || point.value("channelId").toString()==channel) channelPoints.append(point);
            }
            std::sort(channelPoints.begin(),channelPoints.end(),[](const auto &a,const auto &b){
                const auto ac=a.value("channelId").toString(),bc=b.value("channelId").toString();
                if(ac!=bc)return ac<bc;
                const bool av=a.contains("sourceOrder")&&a.contains("sourceSheetOrder")&&a.contains("sourceSheet");
                const bool bv=b.contains("sourceOrder")&&b.contains("sourceSheetOrder")&&b.contains("sourceSheet");
                if(av!=bv)return av;
                if(av){const int as=a.value("sourceSheetOrder").toInt(),bs=b.value("sourceSheetOrder").toInt();
                    if(as!=bs)return as<bs;const int ao=a.value("sourceOrder").toInt(),bo=b.value("sourceOrder").toInt();if(ao!=bo)return ao<bo;}
                return a.value("id").toString()<b.value("id").toString();
            });
        }
        bool orderedChannel=numbered&&!channel.isEmpty();
        if (orderedChannel) {
            for (const auto &value:allPoints) {
                const auto point=value.toObject();if(point.value("channelId").toString()!=channel)continue;
                if(!point.contains("sourceOrder")||!point.contains("sourceSheetOrder")||!point.contains("sourceSheet"))orderedChannel=false;
                channelPoints.append(point);
            }
            if(orderedChannel)std::sort(channelPoints.begin(),channelPoints.end(),[](const auto &a,const auto &b){
                const int aSheet=a.value("sourceSheetOrder").toInt(),bSheet=b.value("sourceSheetOrder").toInt();
                return aSheet!=bSheet?aSheet<bSheet:a.value("sourceOrder").toInt()<b.value("sourceOrder").toInt();
            });
        }
        QJsonArray orderedPoints;
        if(orderedChannel || sourceOrder)for(const auto &point:channelPoints)orderedPoints.append(point);
        const auto &catalogPoints=(orderedChannel || sourceOrder)?orderedPoints:allPoints;
        bool afterFound=after.isEmpty();
        for (const auto &v:catalogPoints) {
            const auto p=v.toObject(); const auto id=p.value("id").toString(), type=p.value("type").toString();
            if ((!channel.isEmpty() && p.value("channelId").toString()!=channel) || (!destination.isEmpty() && !mapped.contains(id))
                || (!exact.isEmpty() && exact!=id) || (!pointType.isEmpty() && type!=pointType) || (!search.isEmpty() && !(nameOrId?(p.value("name").toString()+" "+id):p.value("name").toString()).contains(search,Qt::CaseInsensitive))
                || (kind=="signal" && type!="single_point" && type!="double_point") || (kind=="measurement" && type!="analog")
                || (kind=="measurementFamily" && type!="analog" && type!="counter")
                || (kind=="other" && (type=="single_point" || type=="double_point" || type=="analog"))) continue;
            if (count && count%100==0 && cursors.size()<2001) cursors.append(last);
            if (numbered) {
                const bool select=!lastRequested && count>=start && count<start+limit;
                const bool keepLast=lastRequested || requested>1;
                if (select || keepLast) {
                    auto row=p;row.insert("channelEnabled",enabled.value(p.value("channelId").toString(),true));
                    if (keepLast) {if (count%limit==0) {lastPage={};lastPagePrevious=last;}lastPage.append(row);}
                    if (select) {if (count==start) previous=last;rows.append(row);}
                }
                ++count;last=id;continue;
            }
            ++count; last=id;
            if (sourceOrder) {if(!afterFound){if(id==after)afterFound=true;continue;}}
            else if (id<=after) continue;
            if (rows.size()>=limit) {more=true;continue;}
            auto row=p; row.insert("channelEnabled",enabled.value(p.value("channelId").toString(),true)); rows.append(row);
        }
        if(sourceOrder&&!afterFound)return {Coordinator::Status::Conflict,{}, {},"CATALOG_CURSOR_INVALID",QStringLiteral("点表分页位置无效，请刷新。"),false,{}};
        Reply reply{Coordinator::Status::Ok,m_snapshot,{},"OK",{},false,{}};
        reply.snapshot.configuration={};
        if (numbered) {
            const int pages=qMax(1,(count+limit-1)/limit),current=lastRequested?pages:qMin(requested,pages);
            if (lastRequested || requested>pages) {rows=lastPage;previous=lastPagePrevious;}
            const bool hasNext=current<pages;
            reply.catalog={{"points",rows},{"nextAfterPointId",hasNext?QJsonValue(rows.last().toObject().value("id")):QJsonValue(QJsonValue::Null)},
                {"afterPointId",previous},{"pageNumber",current},{"count",count},{"cursors",count<=200000?cursors:QJsonArray{}}};
        } else reply.catalog={{"points",rows},{"nextAfterPointId",more?QJsonValue(rows.last().toObject().value("id")):QJsonValue(QJsonValue::Null)},
            {"count",count},{"cursors",count<=200000?cursors:QJsonArray{}}};
        return reply;
    }
    void remember(const Coordinator::Result &r) { if (r.saved.sha256.size()==64) m_snapshot=r.saved; }
    Reply from(const Coordinator::Result &r) {
        remember(r); Reply result{r.status,r.saved,r.runtimeState,r.code,r.detail,r.configurationSaved,{}};
        result.soeRetained=r.soeRetained; result.soeDropped=r.soeDropped; result.pointDropped=r.pointDropped;
        result.soeEpoch=r.soeEpoch; result.soeFirst=r.soeFirst; result.soeNext=r.soeNext; result.soeRejected=r.soeRejected;
        result.soeContinuity=r.soeContinuity; return result;
    }
    // The worker is the sole writer; the status path must not repeatedly
    // deserialize a 50k-point configuration while the browser is open.
    Reply inspect() { return from(m_coordinator->inspectSnapshot(m_snapshot)); }
    Reply readPoints(const QStringList &ids) {
        const auto result=m_coordinator->readPoints(m_snapshot,ids);
        auto reply=from(result.status); reply.points=result.points; reply.streamEpoch=result.streamEpoch;
        reply.nextSequence=result.nextSequence; reply.droppedEvents=result.droppedEvents; return reply;
    }
    Reply readChanges(const QString &epoch,quint64 after) {
        const auto result=m_coordinator->readChanges(m_snapshot,epoch,after);
        auto reply=from(result.status); reply.points=result.points; reply.streamEpoch=result.streamEpoch;
        reply.nextSequence=result.nextSequence; reply.droppedEvents=result.droppedEvents; return reply;
    }
    Reply readSoe(const QString &epoch,quint64 after) {
        const auto result=m_coordinator->readSoe(m_snapshot,epoch,after);
        auto reply=from(result.status); reply.points=result.points; reply.streamEpoch=result.streamEpoch;
        reply.nextSequence=result.nextSequence; reply.droppedEvents=result.droppedEvents; return reply;
    }
    Reply readChannels(const QStringList &ids) {
        const auto result=m_coordinator->readChannels(m_snapshot,ids); auto reply=from(result.status);
        reply.points=result.points; return reply;
    }
    Reply reconcile() { const auto result=m_coordinator->reconcile(); m_needReconcile=result.status==Coordinator::Status::Unknown; return from(result); }
    Reply apply(const QJsonObject &value,qint64 generation) {
        const auto result=m_coordinator->saveAndApply(value,generation);
        m_needReconcile=result.status==Coordinator::Status::Unknown; return from(result);
    }
    Reply exportBackup() {
        auto result=read(); if (result.status!=Coordinator::Status::Ok) return result;
        const auto backup=Backup::write(result.snapshot);
        if (!backup.ok()) {result.status=Coordinator::Status::Invalid;result.code=backup.error;return result;}
        result.archive=backup.archive; return result;
    }
    Reply preview(const QByteArray &bytes) {
        const auto backup=Backup::read(bytes);
        if (!backup.ok()) return {Coordinator::Status::Invalid,{}, {},backup.error,{},false,{}};
        for(const auto &entry:backup.configuration.value("channels").toArray()){
            const auto channel=entry.toObject();
            QString error;
            if(channel.contains("pointTable")&&!integration::forward_::validateLocalForwardPointTable(channel.value("id").toString(),channel.value("pointTable").toObject(),&error))
                return {Coordinator::Status::Invalid,{}, {},"SOURCE_BASELINE_INVALID",error,false,{}};
        }
        Reply result; result.status=Coordinator::Status::Ok; result.code="OK";
        result.snapshot.configuration=backup.configuration; result.snapshot.sha256=backup.sha256; return result;
    }
    Reply restore(const QByteArray &bytes,qint64 generation) {
        const auto backup=Backup::read(bytes);
        if (!backup.ok()) return {Coordinator::Status::Invalid,{}, {},backup.error,{},false,{}};
        return apply(backup.configuration,generation);
    }
    Reply parsePointTable(const integration::forward_::LocalForwardPointImportRequest &request) {
        if (!request.preview.isEmpty()) {
            QString error;
            Reply result;
            result.pointFileCheck=project::engineeringPointFilePreview(request.file,request.channelId,request.preview,&error);
            if (result.pointFileCheck.isEmpty())
                return {Coordinator::Status::Invalid,{}, {},"POINT_FILE_PREVIEW_INVALID",error,false,{}};
            result.status=Coordinator::Status::Ok;
            result.code="OK";
            result.snapshot.configuration=request.configuration;
            return result;
        }
        const auto parsed=integration::forward_::importLocalForwardPoints(request);
        if (!parsed.ok()) {
            Reply result{Coordinator::Status::Invalid,{}, {},parsed.code,parsed.message,false,{}};
            result.pointFileCheck=parsed.check;result.reimportReport=parsed.reimportReport;return result;
        }
        Reply result; result.status=Coordinator::Status::Ok; result.code="OK";
        result.snapshot.configuration=parsed.configuration;result.pointFileCheck=parsed.check;result.reimportReport=parsed.reimportReport;
        return result;
    }
private:
    QString m_directory,m_socket;
    std::unique_ptr<LocalForwardControlConfig> m_controlConfig;
    std::unique_ptr<Store> m_store;
    std::unique_ptr<Coordinator> m_coordinator;
    std::unique_ptr<QTimer> m_timer;
    Store::Snapshot m_snapshot;
    bool m_needReconcile=true;
};

LocalForwardWorker::LocalForwardWorker(QString directory,QString socket)
    : m_directory(std::move(directory)),m_socket(std::move(socket)) {}
LocalForwardWorker::~LocalForwardWorker() { stop(); }
bool LocalForwardWorker::start(QString *error) {
    QMutexLocker lock(&m_mutex);
    if (!error || m_worker || m_thread.isRunning()) return false;
    auto *worker=new Worker(m_directory,m_socket); worker->moveToThread(&m_thread); m_thread.start();
    bool ok=false; QMetaObject::invokeMethod(worker,[&] { ok=worker->initialize(error); },Qt::BlockingQueuedConnection);
    if (!ok) {
        QMetaObject::invokeMethod(worker,[worker] { delete worker; },Qt::BlockingQueuedConnection);
        m_thread.quit(); m_thread.wait(); return false;
    }
    m_worker=worker;
    return true;
}
void LocalForwardWorker::stop() {
    Q_ASSERT(QThread::currentThread()!=&m_thread);
    QMutexLocker lock(&m_mutex);
    if (!m_worker) return;
    auto *worker=m_worker; m_worker=nullptr; lock.unlock();
    QMetaObject::invokeMethod(worker,[worker] { delete worker; },Qt::BlockingQueuedConnection);
    m_thread.quit(); m_thread.wait();
}
QFuture<Reply> LocalForwardWorker::submit(std::function<Reply(Worker &)> action) {
    auto promise=std::make_shared<QPromise<Reply>>(); promise->start(); const auto future=promise->future();
    QMutexLocker lock(&m_mutex);
    if (!m_worker) {
        promise->addResult({Coordinator::Status::RuntimeError,{}, {},"WORKER_UNAVAILABLE",{},false,{}}); promise->finish(); return future;
    }
    if (m_pending.fetch_add(1)>=2) {
        --m_pending;
        promise->addResult({Coordinator::Status::RuntimeError,{}, {},"WORKER_BUSY",{},false,{}}); promise->finish(); return future;
    }
    auto *worker=m_worker;
    const bool queued=QMetaObject::invokeMethod(worker,[this,worker,action=std::move(action),promise] {
        try { promise->addResult(action(*worker)); }
        catch (...) { promise->addResult({Coordinator::Status::RuntimeError,{}, {},"WORKER_ERROR",{},false,{}}); }
        --m_pending; promise->finish();
    },Qt::QueuedConnection);
    if (!queued) { --m_pending; promise->addResult({Coordinator::Status::RuntimeError,{}, {},"WORKER_UNAVAILABLE",{},false,{}}); promise->finish(); }
    return future;
}
QFuture<Reply> LocalForwardWorker::mcpGrant(std::optional<bool> enabled,QString actor) {
    return submit([enabled,actor=std::move(actor)](Worker &w){return w.mcpGrant(enabled,actor);});
}
QFuture<Reply> LocalForwardWorker::mcpSnapshot(QString baseDraftId) {
    return submit([id=std::move(baseDraftId)](Worker &w){return w.mcpSnapshot(id);});
}
QFuture<Reply> LocalForwardWorker::mcpReceipt(QString jobId) {
    return submit([id=std::move(jobId)](Worker &w){return w.mcpReceipt(id);});
}
QFuture<Reply> LocalForwardWorker::mcpSave(QString jobId,QJsonObject configuration,qint64 base,Store::McpSave save) {
    return submit([id=std::move(jobId),configuration=std::move(configuration),base,save=std::move(save)](Worker &w){
        return w.mcpSave(id,configuration,base,save);
    });
}
QFuture<Reply> LocalForwardWorker::mcpDraftStatus(QString draftId) {
    return submit([id=std::move(draftId)](Worker &w){return w.mcpDraftStatus(id);});
}
QFuture<Reply> LocalForwardWorker::saveDraft(QString id,QJsonObject configuration,qint64 base) { return submit([id=std::move(id),configuration=std::move(configuration),base](Worker &w){return w.saveDraft(id,configuration,base);}); }
QFuture<Reply> LocalForwardWorker::readDraft(QString id,bool includeConfiguration) { return submit([id=std::move(id),includeConfiguration](Worker &w){return w.readDraft(id,includeConfiguration);}); }
QFuture<Reply> LocalForwardWorker::listDrafts() {return submit([](Worker &w){return w.listDrafts();});}
QFuture<Reply> LocalForwardWorker::discardDraft(QString id,qint64 base,QByteArray sha) {return submit([id=std::move(id),base,sha=std::move(sha)](Worker &w){return w.discardDraft(id,base,sha);});}
QFuture<Reply> LocalForwardWorker::publishDraft(QString id) { return submit([id=std::move(id)](Worker &w){return w.publishDraft(id);}); }
QFuture<Reply> LocalForwardWorker::rebuild(QString id, qint64 generation) {
    return submit([id=std::move(id),generation](Worker &worker){return worker.rebuild(id,generation);});
}
QFuture<Reply> LocalForwardWorker::controlRoutes(LocalForwardControlConfig::Action a,QJsonObject input,QString actor,
    ControlCommitLease lease){
    return submit([a,input=std::move(input),actor=std::move(actor),lease=std::move(lease)](Worker&w){
        return w.controlRoutes(a,input,actor,lease);
    });
}
QFuture<Reply> LocalForwardWorker::read() { return submit([](Worker &w){return w.read();}); }
QFuture<Reply> LocalForwardWorker::readDirectory(bool includeSourceFiles) { return submit([includeSourceFiles](Worker &w){return w.readDirectory(includeSourceFiles);}); }
QFuture<Reply> LocalForwardWorker::readSelection(QJsonObject query) { return submit([query=std::move(query)](Worker &w){return w.readSelection(query);}); }
QFuture<Reply> LocalForwardWorker::readCatalog(QJsonObject query) { return submit([query=std::move(query)](Worker &w){return w.readCatalog(query);}); }
QFuture<Reply> LocalForwardWorker::inspect() { return submit([](Worker &w){return w.inspect();}); }
QFuture<Reply> LocalForwardWorker::reconcile() { return submit([](Worker &w){return w.reconcile();}); }
QFuture<Reply> LocalForwardWorker::saveAndApply(QJsonObject value,qint64 gen) { return submit([value=std::move(value),gen](Worker &w){return w.apply(value,gen);}); }
QFuture<Reply> LocalForwardWorker::exportBackup() { return submit([](Worker &w){return w.exportBackup();}); }
QFuture<Reply> LocalForwardWorker::previewBackup(QByteArray bytes) { return submit([bytes=std::move(bytes)](Worker &w){return w.preview(bytes);}); }
QFuture<Reply> LocalForwardWorker::restore(QByteArray bytes,qint64 gen) { return submit([bytes=std::move(bytes),gen](Worker &w){return w.restore(bytes,gen);}); }
QFuture<Reply> LocalForwardWorker::previewMmsModel(QJsonObject request) {
    return submit([request=std::move(request)](Worker &) {
        Reply reply;
        reply.catalog=integration::forward_::previewLocalMms(request,&reply.detail);
        reply.status=reply.detail.isEmpty()?Coordinator::Status::Ok:Coordinator::Status::Invalid;
        reply.code=reply.detail.isEmpty()?"OK":"MMS_MODEL_INVALID";
        return reply;
    });
}
QFuture<Reply> LocalForwardWorker::parsePointTable(integration::forward_::LocalForwardPointImportRequest request) {
    return submit([request=std::move(request)](Worker &w){return w.parsePointTable(request);});
}
QFuture<Reply> LocalForwardWorker::readPoints(QStringList ids) {
    return submit([ids=std::move(ids)](Worker &w){return w.readPoints(ids);});
}
QFuture<Reply> LocalForwardWorker::readChanges(QString epoch,quint64 after) {
    return submit([epoch=std::move(epoch),after](Worker &w){return w.readChanges(epoch,after);});
}
QFuture<Reply> LocalForwardWorker::readSoe(QString epoch,quint64 after) {
    return submit([epoch=std::move(epoch),after](Worker &w){return w.readSoe(epoch,after);});
}
QFuture<Reply> LocalForwardWorker::readChannels(QStringList ids) {
    return submit([ids=std::move(ids)](Worker &w){return w.readChannels(ids);});
}
}
