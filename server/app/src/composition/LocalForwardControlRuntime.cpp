#include "powercommscada/app/LocalForwardDownlink.h"
#include "powercommscada/integration/forward/ForwardControlGateway.h"
#include "api/localruntimeservice.h"
#if defined(POWERCOMMSCADA_NATIVE_104_BRIDGE) && defined(POWERCOMM_APP_IEC104_CHECKED_SERVER_SETUP_V1)
#include "powercommscada/integration/forward/ForwardIec104ControlBridge.h"
#define LOCAL_NATIVE_RELAY 1
#endif
#include "repositories/forwardcontrolroutestore.h"
#include "repositories/localcontrolrepository.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QPointer>
#include <QRegularExpression>
#include <QSslKey>
#include <QUuid>
#include <algorithm>
#include <csignal>
#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace powercommscada::app {
namespace {
using namespace control;
using namespace integration::forward_;
using namespace PowerComm::App;
using PowerCommForwarder::Infrastructure::ForwardControlRouteStore;
using PowerCommForwarder::Infrastructure::LocalControlRepository;
constexpr auto Project="local-project";
constexpr auto OwnerOnly=QFileDevice::ReadGroup|QFileDevice::WriteGroup|QFileDevice::ExeGroup
    |QFileDevice::ReadOther|QFileDevice::WriteOther|QFileDevice::ExeOther;
volatile std::sig_atomic_t stopping=0;
void onSignal(int){stopping=1;}

bool privateOwner(const QFileInfo &info){
#ifdef Q_OS_UNIX
    return !info.isSymLink()&&info.ownerId()==uint(geteuid())&&!(info.permissions()&OwnerOnly);
#else
    Q_UNUSED(info);
    return false; // No validated equivalent to the Unix ownership boundary in this mode.
#endif
}
QByteArray privateFile(const QDir &dir,const QString &name,qsizetype cap){
    const auto path=dir.filePath(name);
    const QFileInfo info(path);
    if(!privateOwner(info)||!info.isFile()||info.size()<1||info.size()>cap)return {};
    QFile file(path);
    if(!file.open(QIODevice::ReadOnly))return {};
    const auto data=file.read(cap+1);
    return data.size()==info.size()?data:QByteArray{};
}
bool sha256(const QString &id){
    static const QRegularExpression exact(QStringLiteral("\\A[0-9a-f]{64}\\z"));
    return exact.match(id).hasMatch();
}
quint64 positive(const QJsonValue &field){
    bool okay=false;
    const auto value=field.toString().toULongLong(&okay);
    return okay&&QString::number(value)==field.toString()?value:0;
}
struct Role {
    QByteArray fingerprint;
    ControlActor actor;
};
std::optional<Role> role(const QJsonValue &value,quint64 epoch){
    const auto row=value.toObject();
    const auto id=row["id"].toString(),sha=row["sha256"].toString();
    if(row.size()!=2||!isControlIdentifier(id)||!sha256(sha))return {};
    return Role{sha.toLatin1(),{id,QUuid::createUuid().toString(QUuid::WithoutBraces),epoch,false}};
}
bool sameActor(const ControlActor &a,const ControlActor &b){
    return !a.system&&a.actorId==b.actorId&&a.sessionId==b.sessionId&&a.authzVersion==b.authzVersion;
}
struct MatchIndex {
    QHash<QString,const ChannelDefinition *> channels;
    QHash<QString,const PointBinding *> bindings;
    QHash<QString,const PointDefinition *> points;
    explicit MatchIndex(const ProjectModel &model){
        for(const auto &c:model.channels)channels.insert(c.id.value,&c);
        for(const auto &b:model.bindings)bindings.insert(b.id.value,&b);
        for(const auto &p:model.points)points.insert(p.id.value,&p);
    }
};
bool matches(const MatchIndex &index,const ControlTarget &target){
    if(target.nodeId!="local-node"||!target.enabled||!target.protocolControl
        ||target.executionMode!="protocol")return false;
    const auto &p=*target.protocolControl;
    const auto *channel=index.channels.value(p.channelId);
    const auto *config=channel?std::get_if<Iec104ClientConfig>(&channel->config):nullptr;
    if(!config||!channel->enabled||channel->role!=ChannelRole::Client
        ||!QHostAddress(config->remoteAddress).isLoopback()||config->commonAddress!=p.commonAddress)return false;
    const auto bound=[&](const QString &point,const QString &id){
        const auto *binding=index.bindings.value(id);
        return binding&&binding->pointId.value==point&&binding->enabled
            &&binding->mode==BindingMode::DataInput&&binding->channelId.value==p.channelId;
    };
    if(!bound(target.pointId,target.targetBindingId))return false;
    if(target.action==ControlAction::Setpoint){
        if(!target.operation||!target.feedback||!p.encoding||p.encoding->typeId!=50)return false;
        const auto *measured=index.points.value(target.feedback->pointId);
        if(!measured||measured->kind!=PointKind::Measurement||measured->valueType!=ValueType::Real
            ||measured->unit!=target.operation->unit)return false;
    }else if((target.action!=ControlAction::Open&&target.action!=ControlAction::Close)||target.operation)return false;
    if(target.feedback&&(!bound(target.feedback->pointId,target.feedback->bindingId)
        ||target.feedback->sourceGeneration!=target.sourceGeneration))return false;
    return std::all_of(target.permissives.cbegin(),target.permissives.cend(),[&](const auto &p){
        return p.sourceGeneration==target.sourceGeneration&&bound(p.pointId,p.bindingId);
    });
}

class ControlRuntime final : public QObject {
public:
    ControlRuntime(QDir dir,ProjectRuntime &runtime,qint64 generation,QByteArray digest)
        : dir(std::move(dir)), runtime(runtime), generation(generation), digest(std::move(digest)),
          epoch(qMax(quint64(1),QRandomGenerator::system()->generate64())) {}
    ~ControlRuntime() override {
#if defined(LOCAL_NATIVE_RELAY)
        if(relaySetupRegistered)runtime.channelManager()->setCheckedIec104ServerSetup({}, {});
#if defined(POWERCOMM_IEC104_CONTROL_HOT_RELOAD_V1)
        if(relayServer&&relayServer->isRunning())relayServer->reloadExternalControlCommands({}, {}, 5000);
#endif
        bridge.reset();
#endif
        if(gateway)gateway->close();
        if(downlink)downlink->stop();
    }
    bool start(quint64 reloadGeneration=0){
        if(!privateOwner(QFileInfo(dir.absolutePath())))return false;
        automatic=!hasEnrollment();
        if(reloadGeneration&&!automatic)return false;
        enrollment=privateFile(dir,"control-ingress.json",4096);
        manifest=privateFile(dir,"control-target-catalog.json",MaximumForwardControlCatalogBytes);
        const auto config=QJsonDocument::fromJson(enrollment).object();
        const auto current=QJsonDocument::fromJson(manifest).object();
        relay=automatic||config["mode"]=="plain104-loopback";
#if !defined(LOCAL_NATIVE_RELAY)
        if(relay)return false;
#endif
        upstreamChannel=config["upstreamChannel"].toString();
        const auto port=config["port"].toInt(0);
        const auto requestRole=role(config["requester"],epoch),reviewRole=role(config["reviewer"],epoch);
        routeGeneration=positive(config["routeGeneration"]);
        peer=config["peer"].toString();
        if(!automatic&&(config["schemaVersion"]!=1
            ||config["forwardGeneration"]!=QString::number(generation)||config["forwardSha256"]!=QString::fromLatin1(digest)
            ||!routeGeneration||!isControlIdentifier(peer)
            ||(relay?(config.size()!=7||!isControlIdentifier(upstreamChannel))
                :(config.size()!=9||config["mode"]!="isolated-loopback"||port<1||port>65535||config["port"]!=port
                    ||!requestRole||!reviewRole||requestRole->fingerprint==reviewRole->fingerprint
                    ||requestRole->actor.actorId==reviewRole->actor.actorId))))return false;
        const auto modes=current.value("channelModes");
        if((current.size()!=4&&current.size()!=5)||(current.size()==5&&!modes.isObject())
            ||(!modes.isUndefined()&&!modes.isObject())||current["schemaVersion"]!=1||current["forwardGeneration"]!=QString::number(generation)
            ||current["forwardSha256"]!=QString::fromLatin1(digest)||!sha256(QString::fromLatin1(digest))
            ||!decodeControlTargetSet(QJsonDocument(current["targets"].toObject()).toJson(QJsonDocument::Compact),&targets)
            ||!validateLocalForwardControlCapacity(targets))return false;
        const auto configuredModes=modes.toObject();
        if(configuredModes.size()>256)return false;
        for(auto it=configuredModes.begin();it!=configuredModes.end();++it)
            if(!isControlIdentifier(it.key())||(it.value()!="direct"&&it.value()!="selectBeforeExecute"))return false;
        for(const auto &target:targets.targets){
            if(!target.protocolControl)continue;
            const auto configured=configuredModes.value(target.protocolControl->channelId);
            if(!configured.isUndefined()&&(configured=="selectBeforeExecute")!=target.protocolControl->selectBeforeExecute)
                return false;
        }
        if(!relay){requester=*requestRole;reviewer=*reviewRole;}
        const auto published=readRoutes();
        if(published.status!=ForwardControlRouteStore::Status::Ok||published.generation<=0
            ||(reloadGeneration&&quint64(published.generation)!=reloadGeneration))return false;
        if(reloadGeneration&&published.local104OnActivation&&
           std::none_of(published.published.cbegin(),published.published.cend(),[](const auto &row){return row.route.enabled;})){
            disabled=true;
            return true;
        }
        if(automatic){
            if(!published.local104OnActivation)return false;
            routeGeneration=quint64(published.generation);
            quint16 ca=0;
            for(const auto &row:published.published){
                if(!row.route.enabled)continue;
                if(!ca){ca=row.commonAddress;peer=row.route.upstreamId;}
                if(row.commonAddress!=ca||row.route.upstreamId!=peer)return false;
            }
            if(!ca)return false;
            for(const auto &channel:runtime.project().channels){
                const auto *cfg=std::get_if<Iec104ServerConfig>(&channel.config);
                if(!cfg||!channel.enabled||channel.role!=ChannelRole::Server||cfg->commonAddress!=ca
                    ||!QHostAddress(cfg->listenAddress).isLoopback())continue;
                const auto &rules=runtime.project().forwardRules;
                if(!std::any_of(rules.cbegin(),rules.cend(),[&](const auto &rule){
                    return rule.enabled&&rule.targetChannelId==channel.id;
                }))continue;
                if(!upstreamChannel.isEmpty())return false; // Do not guess between destinations.
                upstreamChannel=channel.id.value;
            }
        }
        if(quint64(published.generation)!=routeGeneration)return false;
        if(relay){
            for(const auto &channel:runtime.project().channels)if(channel.id.value==upstreamChannel){
                const auto *cfg=std::get_if<Iec104ServerConfig>(&channel.config);
                if(cfg&&channel.enabled&&channel.role==ChannelRole::Server&&QHostAddress(cfg->listenAddress).isLoopback())
                    upstreamCa=cfg->commonAddress;
            }
            if(!upstreamCa)return false;
        }
        publishedSnapshot=ForwardControlRouteStore::encodeRows(published.published);
        QVector<ForwardControlRoute> enabled;
        QHash<quint32,bool> wireModes;
        QHash<QString,bool> deviceModes;
        const MatchIndex modelIndex(runtime.project());
        QHash<QString,const ControlTarget*> targetsById;
        for(const auto &target:targets.targets)targetsById.insert(target.targetId,&target);
        QSet<QString> matchedTargets;
        for(const auto &entry:published.published){
            if(!entry.route.enabled)continue;
            if(!relay&&entry.directExecute)return false;
            const auto *target=targetsById.value(entry.route.targetId);
            if(entry.route.upstreamId!=peer||!target||target->sourceGeneration!=QString::number(generation)
                ||target->approvalRequired==relay||(relay&&entry.commonAddress!=upstreamCa))return false;
            if(!matchedTargets.contains(target->targetId)){
                if(!matches(modelIndex,*target))return false;
                matchedTargets.insert(target->targetId);
            }
            const auto &p=*target->protocolControl;
            const auto deviceKey=p.channelId+"/"+QString::number(p.commonAddress)+"/"+QString::number(p.ioa)
                +(target->action==ControlAction::Setpoint?"/50":"/45");
            if(deviceModes.contains(deviceKey)&&deviceModes.value(deviceKey)!=p.selectBeforeExecute)return false;
            deviceModes.insert(deviceKey,p.selectBeforeExecute);
            if(!p.selectBeforeExecute){
                if(!relay)return false;
#if !defined(POWERCOMM_APP_IEC104_DIRECT_EXECUTE_V1)
                return false;
#endif
            }
            enabled.push_back(entry.route);
            if(relay){
                const auto wireKey=keyFor(entry.route.action,entry.informationAddress);
                if(relayPoints.contains(wireKey))return false;
                const auto type=entry.route.action==ControlAction::Setpoint?50u:45u;
                const auto addressKey=(type<<24)|entry.informationAddress;
                if(wireModes.contains(addressKey)&&wireModes.value(addressKey)!=entry.directExecute)return false;
                wireModes.insert(addressKey,entry.directExecute);
                relayPoints.insert(wireKey,{entry.route.upstreamPointId,entry.directExecute});
            }
            targetIds.insert(target->targetId);
        }
        if(enabled.isEmpty())return false;

        auto tls=QSslConfiguration::defaultConfiguration();
        if(!relay){
            tls.setProtocol(QSsl::TlsV1_3OrLater);
            tls.setPeerVerifyMode(QSslSocket::VerifyPeer);
            tls.setLocalCertificate(QSslCertificate(privateFile(dir,"control-server.pem",64*1024),QSsl::Pem));
            const auto key=privateFile(dir,"control-server-key.pem",64*1024);
            auto localKey=QSslKey(key,QSsl::Rsa,QSsl::Pem);
            if(localKey.isNull())localKey=QSslKey(key,QSsl::Ec,QSsl::Pem);
            tls.setPrivateKey(localKey);
            tls.setCaCertificates(QSslCertificate::fromData(privateFile(dir,"control-ca.pem",128*1024),QSsl::Pem));
            if(tls.localCertificate().isNull()||tls.privateKey().isNull()||tls.caCertificates().isEmpty())return false;
        }

        journal=std::make_unique<LocalControlRepository>(dir.filePath("control-journal.sqlite"),targets);
        if(!journal->openAndRecover(QDateTime::currentDateTimeUtc()))return false;
        service=std::make_unique<ControlService>(*journal,[this](const auto &actor,QStringView permission,
            const auto &target,QStringView project,const auto &){
            if(project!=QLatin1String(Project)||!targetIds.contains(target.targetId)||!stillCurrent())return false;
            const bool mayRequest=permission==u"control.request"||permission==u"control.read"
                ||permission==u"control.cancel"||permission==u"point.read";
            if(relay){
                const auto session=relaySessions.constFind(actor.sessionId);
                return mayRequest&&session!=relaySessions.cend()&&sameActor(actor,*session);
            }
            if(sameActor(actor,requester.actor))return mayRequest;
            if(sameActor(actor,reviewer.actor))return permission==u"control.approve"||permission==u"point.read";
            return false;
        },[this](QStringView p,const auto &t){return downlink->runtimeState(p,t);},
          [this](const auto &c){return downlink->enqueue(c);},true,ControlService::Clock{},
          relay?ProtocolExecutionPolicy::ForwardLoopbackWithoutApproval:ProtocolExecutionPolicy::ForwardDiscreteAndFloatSetpoint);
        if(relay){
            admission=std::make_unique<ForwardControlAdmission>(*service,enabled,
                [this](QStringView handle)->std::optional<ForwardControlPeer>{
                    const auto actor=relaySessions.constFind(handle.toString());
                    if(actor!=relaySessions.cend()&&stillCurrent())return ForwardControlPeer{peer,*actor};
                    return {};
                },true);
            coordinator=std::make_unique<ForwardControlSession>(*admission,*service,*journal);
        }else gateway=std::make_unique<ForwardControlGateway>(Project,enabled,*service,*journal,
            [this](QByteArrayView fingerprint)->std::optional<TrustedControlGateway>{
                if(fingerprint==requester.fingerprint&&stillCurrent())return TrustedControlGateway{Project,{peer,requester.actor}};
                return {};
            },true,[this](QByteArrayView fingerprint)->std::optional<ControlActor>{
                if(fingerprint==reviewer.fingerprint&&stillCurrent())return reviewer.actor;
                return {};
            });
        downlink=std::make_unique<LocalForwardDownlink>(runtime,*journal,*service,dir.filePath("control-node.sqlite"),
            [this](const auto &c)->std::optional<LocalForwardDownlink::LiveContext>{
                if(!stillCurrent())return {};
                const auto state=downlink->runtimeState(c.projectId,c.target);
                if(!state)return {};
                return LocalForwardDownlink::LiveContext{targets.revisionId,QString::number(generation),
                    state->streamId,digest,routeGeneration,epoch};
            },[this](const auto &c,ControlStatus status){
                if(gateway)gateway->deliverReceipt(c.projectId,c.commandId,c.executionGeneration,status);
#if defined(LOCAL_NATIVE_RELAY)
                else if(bridge)bridge->deliverReceipt(c.projectId,c.commandId,c.executionGeneration,status);
#endif
            },true,relay?LocalForwardDownlink::Policy::LoopbackRelay:LocalForwardDownlink::Policy::IndependentlyApproved,
            [this](const auto &c)->std::function<bool()>{
#if defined(LOCAL_NATIVE_RELAY)
                if(bridge)return bridge->dispatchPermit(c.actor.sessionId);
#else
                Q_UNUSED(c);
#endif
                return {};
            });
        if(!downlink->start(u"local-project",targets.revisionId,QString::number(generation),epoch))return false;
        if(!relay)return gateway->listen(tls,quint16(port));
#if defined(LOCAL_NATIVE_RELAY)
        auto *manager=runtime.channelManager();
        const ChannelId channel{upstreamChannel};
        relaySetupRegistered=bool(manager->setCheckedIec104ServerSetup(channel,[this](auto &server){
            return relaySetupStatus(setupRelay(server));
        }));
        if(!relaySetupRegistered)return false;
        if(!reloadGeneration)return true;
        const auto liveChannel=manager->statistics(channel);
        return liveChannel && manager->withRunningIec104Server(channel,liveChannel.value().generation,[this](auto &server){
            return relaySetupStatus(setupRelay(server,true));
        });
#else
        return false;
#endif
    }
    bool disabled=false;
private:
    static quint32 keyFor(ControlAction action,quint32 ioa){return (quint32(action)<<24)|ioa;}
#if defined(LOCAL_NATIVE_RELAY)
    using Server=PowerComm::Iec104::Iec104Server;
    using Command=PowerComm::Iec104::ServerCommand;
    static AppStatus relaySetupStatus(bool ok){
        return ok?AppStatus::success():AppStatus::failure({AppErrorCode::InvalidState,
            QStringLiteral("IEC104 控制入口装配失败"),{}, {}});
    }
    bool setupRelay(Server &server,bool reload=false){
        bridge.reset();
        handles.clear();
        relaySessions.clear();
        QSet<quint32> discreteSet,analogSet,directDiscreteSet,directAnalogSet;
        for(auto it=relayPoints.cbegin();it!=relayPoints.cend();++it){
            const bool setpoint=it.key()>>24==quint32(ControlAction::Setpoint);
            auto &list=setpoint?analogSet:discreteSet;
            auto &direct=setpoint?directAnalogSet:directDiscreteSet;
            const auto ioa=it.key()&0xffffff;
            list.insert(ioa);
            if(it->directExecute)direct.insert(ioa);
        }
        const auto discrete=discreteSet.values(), analog=analogSet.values();
        const auto directDiscrete=directDiscreteSet.values(), directAnalog=directAnalogSet.values();
#if defined(POWERCOMM_IEC104_EXTERNAL_DIRECT_V1)
        const auto configured=reload
            ?server.reloadExternalControlCommandsWithModes(discrete,analog,directDiscrete,directAnalog,5000)
            :server.configureExternalControlCommandsWithModes(discrete,analog,directDiscrete,directAnalog,5000);
        if(!configured)return false;
#else
        if(!directDiscrete.isEmpty()||!directAnalog.isEmpty())return false;
        if(reload){
#if defined(POWERCOMM_IEC104_CONTROL_HOT_RELOAD_V1)
            if(!server.reloadExternalControlCommands(discrete,analog,5000))return false;
#else
            return false;
#endif
        }else if(!server.configureExternalControlCommands(discrete,analog,5000))return false;
#endif
        relayServer=&server;
        bridge=std::make_unique<ForwardIec104ControlBridge>(server,*coordinator,
            [this](const Command &req)->std::optional<ForwardIec104ControlBridge::Binding>{
                auto handle=handles.value(req.sessionId);
                const auto action=req.typeId==50?ControlAction::Setpoint:
                    (req.value.toBool()?ControlAction::Close:ControlAction::Open);
                const auto found=relayPoints.constFind(keyFor(action,req.ioa));
                if(found==relayPoints.cend()||!stillCurrent())return {};
                // After hot reload only a fresh selection or an admitted direct
                // exchange can establish correlation on an already active socket.
                bool newExchange=req.stage==PowerComm::Iec104::CommandStage::Select;
#if defined(POWERCOMM_IEC104_EXTERNAL_DIRECT_V1)
                if(found->directExecute!=req.directExecute)return {};
                newExchange|=req.directExecute&&req.stage==PowerComm::Iec104::CommandStage::Execute;
#endif
                if(handle.isEmpty()&&newExchange)handle=bindSession(req.sessionId);
                if(handle.isEmpty())return {};
                return ForwardIec104ControlBridge::Binding{handle,found->point,found->directExecute};
            });
        connect(&server,&Server::sessionActiveChanged,this,[this](quint64 id,bool active){
            const auto old=handles.take(id);
            if(!old.isEmpty())relaySessions.remove(old);
            if(active)bindSession(id);
        });
        connect(&server,&Server::sessionClosed,this,[this](quint64 id){relaySessions.remove(handles.take(id));});
        return true;
    }
    QString bindSession(quint64 id){
        const auto handle=QUuid::createUuid().toString(QUuid::WithoutBraces);
        handles.insert(id,handle);
        // Plain TCP identity is correlation only, not a credential.
        relaySessions.insert(handle,ControlActor{"local-104-relay",handle,epoch,false});
        return handle;
    }
#endif
    ForwardControlRouteStore::Result readRoutes(){
        ForwardControlRouteStore current(dir.filePath("control-routes.sqlite"),Project);
        return current.openReadOnly()?current.read(targets):ForwardControlRouteStore::Result{};
    }
    bool hasEnrollment() const {
        const QFileInfo file(dir.filePath("control-ingress.json"));
        return file.exists()||file.isSymLink();
    }
    bool stillCurrent(){
        if(revoked||runtime.state()!=ProjectRuntimeState::Running)return false;
        const auto published=readRoutes();
        if(!privateOwner(QFileInfo(dir.absolutePath()))
            ||(automatic?hasEnrollment():privateFile(dir,"control-ingress.json",4096)!=enrollment)
            ||privateFile(dir,"control-target-catalog.json",MaximumForwardControlCatalogBytes)!=manifest
            ||published.status!=ForwardControlRouteStore::Status::Ok||quint64(published.generation)!=routeGeneration
            ||(automatic&&!published.local104OnActivation)
            ||ForwardControlRouteStore::encodeRows(published.published)!=publishedSnapshot){
            // A new configuration, revoked enrollment or unavailable authority
            // cannot reactivate implicitly. Activation uses a fresh owner.
            revoked=true;
            return false;
        }
        return true;
    }
    QDir dir;
    ProjectRuntime &runtime;
    qint64 generation;
    QByteArray digest,enrollment,manifest;
    quint64 epoch,routeGeneration=0;
    bool revoked=false,relay=false,automatic=false;
    QString peer,upstreamChannel;
    quint16 upstreamCa=0;
    struct RelayPoint { QString point; bool directExecute=false; };
    QHash<quint32,RelayPoint> relayPoints;
    QHash<quint64,QString> handles;
    QHash<QString,ControlActor> relaySessions;
    Role requester,reviewer;
    QSet<QString> targetIds;
    ControlTargetSet targets;
    QJsonArray publishedSnapshot;
    std::unique_ptr<LocalControlRepository> journal;
    std::unique_ptr<ControlService> service;
    std::unique_ptr<ForwardControlGateway> gateway;
    std::unique_ptr<LocalForwardDownlink> downlink;
    std::unique_ptr<ForwardControlAdmission> admission;
    std::unique_ptr<ForwardControlSession> coordinator;
#if defined(LOCAL_NATIVE_RELAY)
    bool relaySetupRegistered=false;
    QPointer<Server> relayServer;
    std::unique_ptr<ForwardIec104ControlBridge> bridge;
#endif
};
} // namespace

int runLocalForwardControlRuntime(QCoreApplication &app){
    const auto args=app.arguments();
    const auto socket=args.value(2);
    const QFileInfo path(socket);
    if(args.size()!=3||args[1]!="--forward-local-control-runtime"||!path.isAbsolute()
        ||QDir::cleanPath(socket)!=socket||path.fileName()!="runtime.sock"||!privateOwner(QFileInfo(path.absolutePath()))){
        qCritical("invalid isolated forward control runtime arguments");return 2;
    }
    PowerCommForwarder::LocalRuntimeService runtime;
    const QDir dir(path.absolutePath());
    runtime.setActivationHook([dir](auto &r,qint64 generation,const QByteArray &digest)->std::unique_ptr<QObject>{
        const QFileInfo catalog(dir.filePath("control-target-catalog.json"));
        if(!catalog.exists()&&!catalog.isSymLink())return {};
        auto owner=std::make_unique<ControlRuntime>(dir,r,generation,digest);
        if(!owner->start()){qWarning("isolated forward control ingress not armed");return {};}
        return owner;
    });
#if defined(LOCAL_NATIVE_RELAY) && defined(POWERCOMM_IEC104_CONTROL_HOT_RELOAD_V1)
    runtime.setControlReloadHook([dir](auto &r,qint64 generation,const QByteArray &digest,
        qint64 routeGeneration,std::unique_ptr<QObject> &existing)->QString {
        const QFileInfo enrollment(dir.filePath("control-ingress.json"));
        if(enrollment.exists()||enrollment.isSymLink())return "CONTROL_RELOAD_UNSUPPORTED";
        // Fence the previous owner, clear selections and release the single-writer journal
        // before constructing a new owner at the exact published generation.
        existing.reset();
        auto next=std::make_unique<ControlRuntime>(dir,r,generation,digest);
        if(!next->start(quint64(routeGeneration)))return "CONTROL_RELOAD_REJECTED";
        const auto result=next->disabled?"CONTROL_DISABLED":"OK";
        if(!next->disabled)existing=std::move(next);
        return result;
    });
#endif
    QString error;
    if(!runtime.listen(socket,&error)){qCritical().noquote()<<error;return 3;}
    stopping=0;
    std::signal(SIGTERM,onSignal);std::signal(SIGINT,onSignal);
    QTimer poll;poll.setInterval(100);
    QObject::connect(&poll,&QTimer::timeout,&app,[&]{if(stopping)app.quit();});
    poll.start();
    const auto result=app.exec();
    runtime.shutdown();
    return result;
}
} // namespace powercommscada::app
