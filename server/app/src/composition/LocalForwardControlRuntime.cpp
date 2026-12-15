#include "powercommscada/app/LocalForwardDownlink.h"
#include "powercommscada/integration/forward/ForwardControlGateway.h"
#include "api/localruntimeservice.h"
#include "repositories/forwardcontrolroutestore.h"
#include "repositories/localcontrolrepository.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QRandomGenerator>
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
bool matches(const ProjectRuntime &runtime,const ControlTarget &target){
    if(target.nodeId!="local-node"||!target.enabled||!target.approvalRequired||!target.protocolControl
        ||target.executionMode!="protocol")return false;
    const auto &p=*target.protocolControl;
    const auto &model=runtime.project();
    bool loopback=false;
    for(const auto &channel:model.channels)if(channel.id.value==p.channelId){
        const auto *config=std::get_if<Iec104ClientConfig>(&channel.config);
        loopback=config&&channel.enabled&&channel.role==ChannelRole::Client
            &&QHostAddress(config->remoteAddress).isLoopback()&&config->commonAddress==p.commonAddress;
        break;
    }
    if(!loopback)return false;
    const auto bound=[&](const QString &point,const QString &id){
        return std::any_of(model.bindings.cbegin(),model.bindings.cend(),[&](const auto &binding){
            return binding.id.value==id&&binding.pointId.value==point&&binding.enabled
                &&binding.mode==BindingMode::DataInput&&binding.channelId.value==p.channelId;
        });
    };
    if(!bound(target.pointId,target.targetBindingId))return false;
    if(target.action==ControlAction::Setpoint){
        if(!target.operation||!target.feedback||!p.encoding||p.encoding->typeId!=50)return false;
        const auto measured=std::find_if(model.points.cbegin(),model.points.cend(),[&](const auto &point){
            return point.id.value==target.feedback->pointId&&point.kind==PointKind::Measurement
                &&point.valueType==ValueType::Real&&point.unit==target.operation->unit;
        });
        if(measured==model.points.cend())return false;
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
        if(gateway)gateway->close();
        if(downlink)downlink->stop();
    }
    bool start(){
        if(!privateOwner(QFileInfo(dir.absolutePath())))return false;
        enrollment=privateFile(dir,"control-ingress.json",4096);
        manifest=privateFile(dir,"control-target-catalog.json",2*1024*1024);
        const auto config=QJsonDocument::fromJson(enrollment).object();
        const auto current=QJsonDocument::fromJson(manifest).object();
        const auto port=config["port"].toInt(0);
        const auto requestRole=role(config["requester"],epoch),reviewRole=role(config["reviewer"],epoch);
        routeGeneration=positive(config["routeGeneration"]);
        peer=config["peer"].toString();
        if(config.size()!=9||config["schemaVersion"]!=1||config["mode"]!="isolated-loopback"
            ||config["forwardGeneration"]!=QString::number(generation)||config["forwardSha256"]!=QString::fromLatin1(digest)
            ||!routeGeneration||port<1||port>65535||config["port"]!=port||!isControlIdentifier(peer)
            ||!requestRole||!reviewRole||requestRole->fingerprint==reviewRole->fingerprint
            ||requestRole->actor.actorId==reviewRole->actor.actorId
            ||current.size()!=4||current["schemaVersion"]!=1||current["forwardGeneration"]!=QString::number(generation)
            ||current["forwardSha256"]!=QString::fromLatin1(digest)||!sha256(QString::fromLatin1(digest))
            ||!decodeControlTargetSet(QJsonDocument(current["targets"].toObject()).toJson(QJsonDocument::Compact),&targets)
            ||targets.projectId!=Project||!targets.scenes.isEmpty()||targets.targets.size()>256)return false;
        requester=*requestRole;
        reviewer=*reviewRole;
        const auto published=readRoutes();
        if(published.status!=ForwardControlRouteStore::Status::Ok||quint64(published.generation)!=routeGeneration)return false;
        publishedSnapshot=ForwardControlRouteStore::encodeRows(published.published);
        QVector<ForwardControlRoute> enabled;
        for(const auto &entry:published.published){
            if(!entry.route.enabled)continue;
            const auto target=std::find_if(targets.targets.cbegin(),targets.targets.cend(),
                [&](const auto &t){return t.targetId==entry.route.targetId;});
            if(entry.route.upstreamId!=peer||target==targets.targets.cend()||target->sourceGeneration!=QString::number(generation)
                ||!matches(runtime,*target))return false;
            enabled.push_back(entry.route);
            targetIds.insert(target->targetId);
        }
        if(enabled.isEmpty())return false;

        auto tls=QSslConfiguration::defaultConfiguration();
        tls.setProtocol(QSsl::TlsV1_3OrLater);
        tls.setPeerVerifyMode(QSslSocket::VerifyPeer);
        tls.setLocalCertificate(QSslCertificate(privateFile(dir,"control-server.pem",64*1024),QSsl::Pem));
        const auto key=privateFile(dir,"control-server-key.pem",64*1024);
        auto localKey=QSslKey(key,QSsl::Rsa,QSsl::Pem);
        if(localKey.isNull())localKey=QSslKey(key,QSsl::Ec,QSsl::Pem);
        tls.setPrivateKey(localKey);
        tls.setCaCertificates(QSslCertificate::fromData(privateFile(dir,"control-ca.pem",128*1024),QSsl::Pem));
        if(tls.localCertificate().isNull()||tls.privateKey().isNull()||tls.caCertificates().isEmpty())return false;

        journal=std::make_unique<LocalControlRepository>(dir.filePath("control-journal.sqlite"),targets);
        if(!journal->openAndRecover(QDateTime::currentDateTimeUtc()))return false;
        service=std::make_unique<ControlService>(*journal,[this](const auto &actor,QStringView permission,
            const auto &target,QStringView project,const auto &){
            if(project!=QLatin1String(Project)||!targetIds.contains(target.targetId)||!stillCurrent())return false;
            if(sameActor(actor,requester.actor))
                return permission==u"control.request"||permission==u"control.read"||permission==u"control.cancel"||permission==u"point.read";
            if(sameActor(actor,reviewer.actor))return permission==u"control.approve"||permission==u"point.read";
            return false;
        },[this](QStringView p,const auto &t){return downlink->runtimeState(p,t);},
          [this](const auto &c){return downlink->enqueue(c);},true,ControlService::Clock{},
          ProtocolExecutionPolicy::ForwardDiscreteAndFloatSetpoint);
        gateway=std::make_unique<ForwardControlGateway>(Project,enabled,*service,*journal,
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
                gateway->deliverReceipt(c.projectId,c.commandId,c.executionGeneration,status);
            },true);
        return downlink->start(u"local-project",targets.revisionId,QString::number(generation),epoch)
            &&gateway->listen(tls,quint16(port));
    }
private:
    ForwardControlRouteStore::Result readRoutes(){
        ForwardControlRouteStore current(dir.filePath("control-routes.sqlite"),Project);
        return current.openReadOnly()?current.read(targets):ForwardControlRouteStore::Result{};
    }
    bool stillCurrent(){
        if(revoked||runtime.state()!=ProjectRuntimeState::Running)return false;
        const auto published=readRoutes();
        if(!privateOwner(QFileInfo(dir.absolutePath()))
            ||privateFile(dir,"control-ingress.json",4096)!=enrollment
            ||privateFile(dir,"control-target-catalog.json",2*1024*1024)!=manifest
            ||published.status!=ForwardControlRouteStore::Status::Ok||quint64(published.generation)!=routeGeneration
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
    bool revoked=false;
    QString peer;
    Role requester,reviewer;
    QSet<QString> targetIds;
    ControlTargetSet targets;
    QJsonArray publishedSnapshot;
    std::unique_ptr<LocalControlRepository> journal;
    std::unique_ptr<ControlService> service;
    std::unique_ptr<ForwardControlGateway> gateway;
    std::unique_ptr<LocalForwardDownlink> downlink;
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
        if(!QFileInfo::exists(dir.filePath("control-ingress.json")))return {};
        auto owner=std::make_unique<ControlRuntime>(dir,r,generation,digest);
        if(!owner->start()){qWarning("isolated forward control ingress not armed");return {};}
        return owner;
    });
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
