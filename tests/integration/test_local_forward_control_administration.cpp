#include "repositories/forwardcontrolroutestore.h"
#include "powercommscada/app/AuthenticationHttpApi.h"
#include "powercommscada/app/LocalForwardControlHttpApi.h"
#include "powercommscada/control/Control.h"
#include "powercommscada/identity/LocalForwardIdentityBackend.h"
#include "repositories/LocalForwardConfigStore.h"
#include "repositories/localcontrolrepository.h"
#include "powercommscada/control/ControlService.h"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

using namespace powercommscada;
using namespace powercommscada::app;
using namespace powercommscada::transport;
using Action=LocalForwardControlHttpApi::Action;
namespace {
HttpResponse await(QFuture<HttpResponse> future){
    QElapsedTimer elapsed;elapsed.start();
    while(!future.isFinished()&&elapsed.elapsed()<5000)QTest::qWait(5);
    return future.isFinished()&&future.resultCount()==1?future.result():HttpResponse{};
}
QJsonObject body(const HttpResponse &r){return QJsonDocument::fromJson(r.body).object();}
QJsonObject configuration(){
    return {{"schemaVersion",1},
        {"channels",QJsonArray{QJsonObject{{"id","c1"},{"name","input"},{"enabled",true},{"protocol","iec104"},
            {"address","127.0.0.1"},{"port",2404},{"commonAddress",1},{"timeZone","UTC"}}}},
        {"points",QJsonArray{QJsonObject{{"id","p1"},{"channelId","c1"},{"name","observed"},{"type","single_point"},
            {"address",1},{"typeId",1},{"enabled",true}},
            QJsonObject{{"id","p2"},{"channelId","c1"},{"name","setting observation"},{"type","analog"},{"address",10},
                {"typeId",13},{"unit","kV"},{"enabled",true}},
            QJsonObject{{"id","p3"},{"channelId","c1"},{"name","readback"},{"type","analog"},{"address",11},
                {"typeId",13},{"unit","kV"},{"enabled",true}}}},
        {"destinations",QJsonArray{QJsonObject{{"id","out-1"},{"name","output"},{"protocol","iec104Server"},
            {"enabled",false},{"address","127.0.0.1"},{"port",12404},{"commonAddress",1}}}},{"mappings",QJsonArray{}}};
}
}
class TestLocalForwardControlAdministration final:public QObject{
    Q_OBJECT
private slots:
    void httpRouteOperationsNeverActivate();
};
void TestLocalForwardControlAdministration::httpRouteOperationsNeverActivate(){
    QTemporaryDir dir;QVERIFY(dir.isValid());
    const auto path=dir.filePath("instance");
    QVERIFY(QDir().mkpath(path));
    QVERIFY(QFile::setPermissions(path,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner));
    qint64 forwardGeneration=0;QByteArray forwardSha;
    {
        PowerCommForwarder::LocalForwardConfigStore store(path);
        QString error;QVERIFY2(store.open(&error),qPrintable(error));
        const auto saved=store.replace(configuration(),0);
        QVERIFY2(saved.ok(),qPrintable(saved.error));
        forwardGeneration=saved.snapshot.generation;forwardSha=saved.snapshot.sha256;
    }
    QVERIFY(forwardGeneration>0);
    LocalForwardWorker worker(path,dir.filePath("not-running.sock"));
    QString error;QVERIFY2(worker.start(&error),qPrintable(error));
    identity::BoundedAuthenticationWorker auth([](QString*){return identity::createLocalForwardIdentityBackend();});
    auto fence=std::make_shared<std::mutex>();
    auth.setAuthorizationMutationFence([fence]()->std::shared_ptr<void>{
        auto guard=std::make_shared<std::unique_lock<std::mutex>>(*fence,std::try_to_lock);
        return guard->owns_lock()?guard:std::shared_ptr<void>{};
    });
    QVERIFY(auth.start(&error));
    AuthenticationHttpPolicy policy;policy.allowedOrigins.insert("https://local.example");
    LocalForwardControlHttpApi api(auth,worker,policy,fence);
    AuthenticationHttpApi authApi(auth,policy);
    HttpRequest get;get.method="GET";get.path="/api/forward-local/v1/control-routes";
    QCOMPARE(await(api.handle(get,Action::Read)).status,401);
    HttpRequest login;login.method="POST";login.path="/api/v1/auth/login";login.peerAddress="127.0.0.1";
    login.headers={{"content-type","application/json"},{"origin","https://local.example"}};
    login.body=R"({"schemaVersion":"1","username":"admin","password":"admin123"})";
    const auto loggedIn=await(authApi.login(login));QCOMPARE(loggedIn.status,200);
    QByteArray cookie;
    for(const auto &h:loggedIn.headers)if(h.first.toLower()=="set-cookie"){cookie=h.second.split(';').first();break;}
    QVERIFY(!cookie.isEmpty());
    get.headers.insert("cookie",QString::fromLatin1(cookie));
    const auto unprovisioned=await(api.handle(get,Action::Read));QCOMPARE(unprovisioned.status,200);
    QCOMPARE(body(unprovisioned)["available"],QJsonValue(false));
    auto post=get;post.method="POST";post.headers.insert("origin","https://local.example");
    post.headers.insert("content-type","application/json");
    post.body=R"({"schemaVersion":1,"expectedGeneration":"0","draftSha256":"","routes":[]})";
    QCOMPARE(await(api.handle(post,Action::Stage)).status,403);
    post.headers.insert("x-csrf-token",body(loggedIn)["csrfToken"].toString());
    QCOMPARE(await(api.handle(post,Action::Stage)).status,409);

    const auto catalogPath=QDir(path).filePath("control-target-catalog.json");
    const auto blank=await(api.handle(get,Action::TargetRead));QCOMPARE(blank.status,200);
    QVERIFY(body(blank)["available"].toBool());
    QVERIFY(body(blank)["editable"].toBool());
    QVERIFY(!QFileInfo::exists(catalogPath));
    const auto saveTarget=[&](Action action,const QJsonObject &last,const QJsonObject &extra){
        auto request=post;auto payload=extra;
        payload["schemaVersion"]=1;payload["acquisitionSha256"]=last["acquisitionSha256"];
        payload["expectedCatalogSha256"]=last["catalogSha256"];
        request.body=QJsonDocument(payload).toJson(QJsonDocument::Compact);
        return await(api.handle(request,action));
    };
    const QJsonObject remote{{"targetId",""},{"channelId","c1"},{"pointId","p1"},{"equipmentId","device-1"},
        {"action","close"},{"ioa",70}};
    auto directRemote=remote;
    directRemote["downstreamMode"]="unsupported";
    QCOMPARE(saveTarget(Action::TargetSave,body(blank),{{"target",directRemote}}).status,422);
    directRemote["downstreamMode"]="direct";
    const auto first=saveTarget(Action::TargetSave,body(blank),{{"target",directRemote}});
    QCOMPARE(first.status,200);
    const auto t=body(first)["targets"].toArray().first().toObject();
    QCOMPARE(t["ioa"].toInt(),70);
    QCOMPARE(t["downstreamMode"],QJsonValue("direct"));
    auto oldClientEdit=remote;
    oldClientEdit["targetId"]=t["targetId"];
    const auto preserved=saveTarget(Action::TargetSave,body(first),{{"target",oldClientEdit}});
    QCOMPARE(preserved.status,200);
    QCOMPARE(body(preserved)["targets"].toArray().first().toObject()["downstreamMode"],QJsonValue("direct"));
    QVERIFY(t["editable"].toBool());
    QCOMPARE(saveTarget(Action::TargetSave,body(blank),{{"target",remote}}).status,409);
    QCOMPARE(saveTarget(Action::TargetSave,body(preserved),{{"target",remote}}).status,422);
    QJsonObject adjustment{{"targetId",""},{"channelId","c1"},{"pointId","p2"},{"equipmentId","device-2"},
        {"action","setpoint"},{"ioa",71},{"minimum","16"},{"maximum","30"},{"step","0.5"},
        {"feedbackPointId","p2"},{"tolerance","0.1"}};
    QCOMPARE(saveTarget(Action::TargetSave,body(preserved),{{"target",adjustment}}).status,422);
    adjustment["feedbackPointId"]="p3";
    adjustment["downstreamMode"]="direct";
    const auto second=saveTarget(Action::TargetSave,body(preserved),{{"target",adjustment}});
    QCOMPARE(second.status,200);
    QCOMPARE(body(second)["targets"].toArray().size(),2);
    QCOMPARE(body(second)["targets"].toArray().last().toObject()["downstreamMode"],QJsonValue("direct"));
    const auto forForwarding=await(api.handle(get,Action::Read));
    QCOMPARE(forForwarding.status,200);
    QCOMPARE(body(forForwarding)["targets"].toArray().size(),2);
    QCOMPARE(body(forForwarding)["active"].toBool(),false);
    const auto channelMode=[](QString channel,QString mode){
        return QJsonObject{{"operations",QJsonArray{QJsonObject{{"action","channelMode"},
            {"channelMode",QJsonObject{{"channelId",channel},{"mode",mode}}}}}}};
    };
    QCOMPARE(saveTarget(Action::TargetBatch,body(second),channelMode("missing","selectBeforeExecute")).status,422);
    QCOMPARE(saveTarget(Action::TargetBatch,body(first),channelMode("c1","selectBeforeExecute")).status,409);
    const auto preset=saveTarget(Action::TargetBatch,body(second),channelMode("c1","selectBeforeExecute"));
    QCOMPARE(preset.status,200);
    QCOMPARE(body(preset)["channelModes"].toObject()["c1"],QJsonValue("selectBeforeExecute"));
    const auto presetTargets=body(preset)["targets"].toArray();
    QCOMPARE(presetTargets.size(),2);
    for(const auto &value:presetTargets)QVERIFY(!value.toObject().contains("downstreamMode"));
    QCOMPARE(saveTarget(Action::TargetSave,body(preset),{{"target",adjustment}}).status,422);
    const auto collectionModeSaved=saveTarget(Action::TargetBatch,body(preset),channelMode("c1","direct"));
    QCOMPARE(collectionModeSaved.status,200);
    QCOMPARE(body(collectionModeSaved)["channelModes"].toObject()["c1"],QJsonValue("direct"));
    for(const auto &value:body(collectionModeSaved)["targets"].toArray())QCOMPARE(value.toObject()["downstreamMode"],QJsonValue("direct"));
    const auto removed=saveTarget(Action::TargetRemove,body(collectionModeSaved),{{"targetId",t["targetId"]}});
    QCOMPARE(removed.status,200);
    QCOMPARE(body(removed)["targets"].toArray().size(),1);
    auto nextTarget=remote;
    const auto inherited=saveTarget(Action::TargetSave,body(removed),{{"target",nextTarget}});
    QCOMPARE(inherited.status,200);
    QCOMPARE(body(inherited)["targets"].toArray().last().toObject()["downstreamMode"],QJsonValue("direct"));
    QVERIFY(!QFileInfo::exists(QDir(path).filePath("control-journal.sqlite")));
    QVERIFY(QFile::remove(catalogPath)); // Reset disposable fixture for the independent legacy scenario below.

    control::ControlTarget target;
    target.targetId="close-1";target.equipmentId="equipment-1";target.nodeId="local-node";target.pointId="p1";
    target.targetBindingId="local-input-"+QString::fromLatin1(QCryptographicHash::hash("p1",QCryptographicHash::Sha256).toHex().left(40));
    target.configRevision="rev-1";target.sourceGeneration=QString::number(forwardGeneration);
    target.action=control::ControlAction::Close;target.executionMode="protocol";target.enabled=true;target.approvalRequired=true;
    target.protocolControl=control::ControlProtocol{"c1",1,12,true};
    control::ControlTargetSet targets;targets.projectId="local-project";targets.revisionId="rev-1";
    targets.rowVersion=targets.revisionRowVersion=1;targets.targets={target};
    QVERIFY(control::validateControlTargetSet(targets));
    const auto writeManifest=[&](const QByteArray &sha){
        QFile file(QDir(path).filePath("control-target-catalog.json"));
        if(!file.open(QIODevice::WriteOnly|QIODevice::Truncate)
            ||!file.setPermissions(QFile::ReadOwner|QFile::WriteOwner))return false;
        const auto bytes=QJsonDocument(QJsonObject{{"schemaVersion",1},{"forwardGeneration",QString::number(forwardGeneration)},
            {"forwardSha256",QString::fromLatin1(sha)},{"targets",control::controlTargetSetToJson(targets)}}).toJson(QJsonDocument::Compact);
        return file.write(bytes)==bytes.size()&&file.flush();
    };
    QVERIFY(writeManifest(forwardSha));
    auto current=await(api.handle(get,Action::Read));QCOMPARE(current.status,200);
    QCOMPARE(body(current)["available"],QJsonValue(true));
    QCOMPARE(body(current)["active"],QJsonValue(false));
    QCOMPARE(body(current)["targets"].toArray().size(),1);
    QVERIFY(body(current)["permissions"].toObject()["publish"].toBool());

    const auto send=[&](Action action,QString generation,QString sha,QJsonObject extra={}){
        auto r=post;auto input=extra;
        input["schemaVersion"]=1;input["expectedGeneration"]=generation;input["draftSha256"]=sha;
        r.body=QJsonDocument(input).toJson(QJsonDocument::Compact);
        return await(api.handle(r,action));
    };
    const QJsonObject route{{"ca",1},{"ioa",11},{"peer","master-1"},{"point","upstream-1"},{"target","close-1"},
        {"action","close"},{"enabled",true},{"project","local-project"},{"revision","rev-1"},
        {"sourceGeneration",QString::number(forwardGeneration)},{"unit",""}};
    const auto staged=send(Action::Stage,"0","",{{"routes",QJsonArray{route}}});
    QCOMPARE(staged.status,200);
    QCOMPARE(body(staged)["published"].toArray().size(),0);
    QCOMPARE(body(staged)["draft"].toArray().size(),1);
    const auto sha=body(staged)["draftSha256"].toString();QCOMPARE(sha.size(),64);
    QCOMPARE(send(Action::Publish,"0",QString(64,'0')).status,409);
    const auto published=send(Action::Publish,"0",sha);QCOMPARE(published.status,200);
    QCOMPARE(body(published)["published"].toArray().size(),1);
    QCOMPARE(body(published)["active"],QJsonValue(false));
    QCOMPARE(body(published)["generation"],QJsonValue("1"));
    const auto backup=await(api.handle(get,Action::Backup));QCOMPARE(backup.status,200);
    QCOMPARE(body(backup)["routes"].toArray().size(),1);
    const auto rollback=send(Action::Rollback,"1","");QCOMPARE(rollback.status,200);
    QCOMPARE(body(rollback)["published"].toArray().size(),1);
    QCOMPARE(body(rollback)["draft"].toArray().size(),0);
    const auto imported=send(Action::Import,"1",body(rollback)["draftSha256"].toString(),{{"package",body(backup)}});
    QCOMPARE(imported.status,200);
    QCOMPARE(body(imported)["active"],QJsonValue(false));
    QCOMPARE(body(imported)["generation"],QJsonValue("1"));
    // Journal fixture captures an uncertain dispatch without any network I/O.
    const auto now=QDateTime::currentDateTimeUtc();
    const control::ControlActor requester{"requester","11111111-1111-4111-8111-111111111111",1};
    const control::ControlActor reviewer{"reviewer","22222222-2222-4222-8222-222222222222",1};
    using PowerCommForwarder::Infrastructure::LocalControlRepository;
    LocalControlRepository source(dir.filePath("source-control.sqlite"),targets);
    QVERIFY(source.openAndRecover(now));
    control::ControlRuntimeState state{"rev-1",QString::number(forwardGeneration),3,true,true,true,false};
    state.supportsProtocol=true;
    control::ControlService service(source,[](const auto &,QStringView,const auto &,QStringView,const auto &){return true;},
        [&](QStringView,const auto &){return state;},
        [](const auto &){return control::ControlDispatchOutcome::Sent;},true,{},control::ProtocolExecutionPolicy::HumanDiscrete);
    const auto asked=service.request({"local-project","command-1","key-1","close-1",{},"rev-1",
        QString::number(forwardGeneration),now.addSecs(60)},requester,now);
    QVERIFY2(asked.succeeded(),qPrintable(asked.reasonCode));
    const auto ready=service.approve(u"local-project",u"command-1",asked.command->rowVersion,reviewer,now);
    QVERIFY(ready.succeeded());
    QVERIFY(service.dispatch(u"local-project",u"command-1",ready.command->rowVersion,now).succeeded());
    const auto exported=source.exportRecoveryArchive(u"operator",[]{return true;});QVERIFY(exported);
    const auto journal=QJsonDocument::fromJson(exported.value()).object();
    const auto destination=QDir(path).filePath("control-journal.sqlite");
    QVERIFY(!QFileInfo::exists(destination));
    QCOMPARE(await(api.handle(get,Action::JournalBackup)).status,404);
    const auto sendJournal=[&](Action a,QJsonObject payload){
        auto r=post;payload["schemaVersion"]=1;r.body=QJsonDocument(payload).toJson(QJsonDocument::Compact);
        return await(api.handle(r,a));
    };
    const auto peek=sendJournal(Action::JournalPreview,{{"archive",journal}});
    QCOMPARE(peek.status,200);QCOMPARE(body(peek)["unknownInterlocks"],QJsonValue("1"));
    QVERIFY(!QFileInfo::exists(destination));
    auto recover=QJsonObject{{"archive",journal},{"expectedSha256",QString(64,'0')},{"confirmation",QStringLiteral("仅恢复历史")}};
    QCOMPARE(sendJournal(Action::JournalRecover,recover).status,409);
    QVERIFY(!QFileInfo::exists(destination));
    recover["expectedSha256"]=body(peek)["sha256"];
    const auto merged=sendJournal(Action::JournalRecover,recover);
    QCOMPARE(merged.status,200);QCOMPARE(body(merged)["archivedCount"],QJsonValue("1"));
    QCOMPARE(body(merged)["active"],QJsonValue(false));
    const auto archive=await(api.handle(get,Action::JournalBackup));
    QCOMPARE(archive.status,200);
    auto repeat=sendJournal(Action::JournalRecover,recover);
    QCOMPARE(repeat.status,200);QCOMPARE(body(repeat)["archivedCount"],QJsonValue("0"));
    {
        LocalControlRepository check(destination,targets);QVERIFY(check.openForArchiveRead());
        const auto command=check.findCommand(u"local-project",u"command-1");
        QVERIFY(command&&command.value());
        QVERIFY(command.value()->archived);
        QCOMPARE(command.value()->status,control::ControlStatus::ResultUnknown);
    }

    QVERIFY(writeManifest(QByteArray(64,'0')));
    QCOMPARE(body(await(api.handle(get,Action::Read)))["available"],QJsonValue(false));
    QCOMPARE(send(Action::Publish,"1",body(imported)["draftSha256"].toString()).status,409);
    targets.targets[0].approvalRequired=false;
    QVERIFY(writeManifest(forwardSha));
    using RouteStore=PowerCommForwarder::Infrastructure::ForwardControlRouteStore;
    {
        RouteStore reader(QDir(path).filePath("control-routes.sqlite"),"local-project");
        QVERIFY(reader.openReadOnly());
        QVERIFY(!reader.read(targets).local104OnActivation);
    }
    const auto importedDigest=body(imported)["draftSha256"].toString();
    QCOMPARE(send(Action::Publish,"1",importedDigest,{{"activationPolicy","unknown"}}).status,400);
    const auto released=send(Action::Publish,"1",importedDigest,{{"activationPolicy","local104OnActivation"}});
    QCOMPARE(released.status,200);
    QCOMPARE(body(released)["active"],QJsonValue(false));
    {
        RouteStore reader(QDir(path).filePath("control-routes.sqlite"),"local-project");
        QVERIFY(reader.openReadOnly());
        const auto state=reader.read(targets);
        QCOMPARE(state.generation,2);
        QVERIFY(state.local104OnActivation);
    }
    const auto currentTargets=await(api.handle(get,Action::TargetRead));
    QCOMPARE(currentTargets.status,200);
    QCOMPARE(saveTarget(Action::TargetRemove,body(currentTargets),{{"targetId","close-1"}}).status,409);
    auto direct=route;
    direct["upstreamMode"]="unsupported";
    QCOMPARE(send(Action::Stage,"2","",{{"routes",QJsonArray{direct}}}).status,422);
    direct["upstreamMode"]="direct";
    const auto directDraft=send(Action::Stage,"2","",{{"routes",QJsonArray{direct}}});
    QCOMPARE(directDraft.status,200);
    QCOMPARE(body(directDraft)["draft"].toArray().first().toObject(),direct);
    const auto directDigest=body(directDraft)["draftSha256"].toString();
    QCOMPARE(send(Action::Publish,"2",directDigest).status,422);
    const auto directRelease=send(Action::Publish,"2",directDigest,{{"activationPolicy","local104OnActivation"}});
    QCOMPARE(directRelease.status,200);
    QCOMPARE(body(directRelease)["published"].toArray().first().toObject(),direct);
    QCOMPARE(body(directRelease)["active"],QJsonValue(false));
    const auto configured=QJsonObject{{"1","direct"}};
    QCOMPARE(send(Action::Stage,"3","",{{"routes",QJsonArray{route}},{"channelModes",configured}}).status,422);
    QCOMPARE(send(Action::Stage,"3","",{{"routes",QJsonArray{}},{"channelModes",QJsonObject{{"99","direct"}}}}).status,422);
    const auto modeDraft=send(Action::Stage,"3","",{{"routes",QJsonArray{}},{"channelModes",configured}});
    QCOMPARE(modeDraft.status,200);
    QCOMPARE(body(modeDraft)["draftModes"].toObject(),configured);
    const auto modeLive=send(Action::Publish,"3",body(modeDraft)["draftSha256"].toString(),
        {{"activationPolicy","local104OnActivation"}});
    QCOMPARE(modeLive.status,200);
    QCOMPARE(body(modeLive)["publishedModes"].toObject(),configured);
    QCOMPARE(body(modeLive)["published"].toArray().size(),0);
    const auto modeBackup=await(api.handle(get,Action::Backup));QCOMPARE(modeBackup.status,200);
    QCOMPARE(body(modeBackup)["channelModes"].toObject(),configured);
    const auto modeRestored=send(Action::Import,"4","",{{"package",body(modeBackup)}});
    QCOMPARE(modeRestored.status,200);
    QCOMPARE(body(modeRestored)["draftModes"].toObject(),configured);

    worker.stop();QVERIFY(auth.stop(&error));
}
QTEST_GUILESS_MAIN(TestLocalForwardControlAdministration)
#include "test_local_forward_control_administration.moc"
