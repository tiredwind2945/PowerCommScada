#include "powercommscada/integration/forward/RuntimeModelValidator.h"
#include "powercommscada/integration/forward/ForwardSessionGuard.h"
#include "powercommscada/app/ForwardEventInputService.h"
#include "powercommscada/project/NodeRuntimeArtifactPackageCodec.h"
#include <powercomm/app/powercommapp.h>
#include "powercommscada/integration/forward/PointSnapshotInstaller.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCryptographicHash>
#include <QTest>
using namespace powercommscada;
using namespace integration::forward_;
namespace {
QByteArray model() {
    using namespace PowerComm::App;
    QFile file(QStringLiteral(FORWARDER_61850_SCD));if (!file.open(QIODevice::ReadOnly)) return {};
    const auto scd=file.readAll(),digest=QCryptographicHash::hash(scd,QCryptographicHash::Sha256).toHex();
    ProjectModel model;ChannelDefinition channel;channel.id={"mms"};channel.name="MMS";channel.protocol=ProtocolKind::Iec61850;channel.role=ChannelRole::Client;
    Iec61850ClientConfig config;config.remoteAddress="127.0.0.1";config.port=18102;config.expectedIed="IED1";config.defaultAccessPoint="S1";config.scdResourceId=QString::fromLatin1(digest);
    channel.config=config;model.channels={channel};model.points={{{"point-1"},"point",{},PointKind::Status,ValueType::Boolean,{}}};
    model.bindings={{{"binding-1"},{"point-1"},{"mms"},BindingMode::DataInput,Iec61850Address{"IED1","S1","FUNCTIONAL_LD","LLN0$ST$Mod$stVal","LLN0$ST$Mod$q","LLN0$ST$Mod$t",Iec61850Access::Observe},true}};
    auto object=QJsonDocument::fromJson(ProjectModelJsonCodec::encode(model).value()).object();
    object.insert("iec61850Resources",QJsonArray{QJsonObject{{"id",QString::fromLatin1(digest)},{"sha256",QString::fromLatin1(digest)},{"fileName","fixture.scd"},{"contentBase64",QString::fromLatin1(scd.toBase64())}}});
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}
}
class MmsInbox final:public event::IEventInboxRepository {
public:
    int writes=0;QJsonArray stored;
    persistence::DbResult<event::EventReceipt> persist(const event::EventInputBatch &batch) override {
        ++writes;stored=batch.events;return persistence::DbResult<event::EventReceipt>::success({"checkpoint-1",2});
    }
    persistence::DbResult<QJsonArray> read(QStringView,QStringView,QStringView,quint64,int) override {
        return persistence::DbResult<QJsonArray>::success({});
    }
};
class TestForwardIec61850 final:public QObject {
    Q_OBJECT
private slots:
    void resourcesAndSourceMetadata() {
        const auto bytes=model();QVERIFY(!bytes.isEmpty());
        const FrameworkAppRuntimeModelValidator validator;
        const auto validated=validator.validate(bytes);QVERIFY2(validated.valid,qPrintable(validated.diagnosticCode));
        QByteArray canonical;QVERIFY(validator.canonicalize(QJsonDocument::fromJson(bytes).toJson(),&canonical));QCOMPARE(canonical,bytes);
        QHash<QString,PublishedInputBinding> inputs;QVERIFY(validator.inputBindings(bytes,&inputs));QCOMPARE(inputs.size(),1);
        QCOMPARE(inputs["point-1"].sourceProtocol,QString("iec61850"));QCOMPARE(inputs["point-1"].valueKind,QString("singlePoint"));QCOMPARE(inputs["point-1"].typeId,quint8(0));
        auto object=QJsonDocument::fromJson(bytes).object();auto resources=object["iec61850Resources"].toArray();auto item=resources.first().toObject();
        item["contentBase64"]="PGJhZD4=";resources[0]=item;object["iec61850Resources"]=resources;
        QVERIFY(!validator.validate(QJsonDocument(object).toJson(QJsonDocument::Compact)).valid);
        object=QJsonDocument::fromJson(bytes).object();resources=object["iec61850Resources"].toArray();item=resources.first().toObject();
        auto xml=QByteArray::fromBase64(item["contentBase64"].toString().toLatin1());xml.replace("bType=\"BOOLEAN\"","bType=\"BOOLEAN\" count=\"1\"");
        const auto hash=QString::fromLatin1(QCryptographicHash::hash(xml,QCryptographicHash::Sha256).toHex());item["id"]=hash;item["sha256"]=hash;item["contentBase64"]=QString::fromLatin1(xml.toBase64());resources[0]=item;object["iec61850Resources"]=resources;
        QVERIFY(!validator.validate(QJsonDocument(object).toJson(QJsonDocument::Compact)).valid);
    }
    void advancedImportRejectsUnknownFieldsAndDeepUnusedTemplates() {
        const FrameworkAppRuntimeModelValidator validator;
        auto object=QJsonDocument::fromJson(model()).object();QByteArray normalized;
        auto channels=object["channels"].toArray();auto channel=channels.first().toObject();auto config=channel["config"].toObject();config["unsupportedOption"]=true;channel["config"]=config;channels[0]=channel;object["channels"]=channels;
        QVERIFY(!validator.canonicalize(QJsonDocument(object).toJson(),&normalized));
        object=QJsonDocument::fromJson(model()).object();auto resources=object["iec61850Resources"].toArray();auto item=resources.first().toObject();
        auto xml=QByteArray::fromBase64(item["contentBase64"].toString().toLatin1());QByteArray chain;
        for(int i=0;i<40;++i) {
            chain+="<DAType id=\"nested"+QByteArray::number(i)+"\"><BDA name=\"child\" bType=\"";
            chain+=i==39?"BOOLEAN\"/>":"Struct\" type=\"nested"+QByteArray::number(i+1)+"\"/>";
            chain+="</DAType>";
        }
        xml.replace("</DataTypeTemplates>",chain+"</DataTypeTemplates>");
        const auto digest=QString::fromLatin1(QCryptographicHash::hash(xml,QCryptographicHash::Sha256).toHex());item["id"]=digest;item["sha256"]=digest;item["contentBase64"]=QString::fromLatin1(xml.toBase64());resources[0]=item;object["iec61850Resources"]=resources;
        const auto rejected=validator.validate(QJsonDocument(object).toJson(QJsonDocument::Compact));QVERIFY(!rejected.valid);QCOMPARE(rejected.diagnosticCode,QString("FRAMEWORK_MODEL_RESOURCE_INVALID"));
    }
    void oldPeerDoesNotReceiveExtendedWelcome() {
        ForwardHello hello;hello.nodeId="node-1";hello.instanceId="instance-1";hello.machineIdentityId="machine-1";hello.mode=ForwardMode::Managed;hello.appliedConfigRevision="revision-1";hello.maxBatchBytes=1024*1024;
        hello.capabilities={"eventBatch"};RegisteredForwardNode registration{"node-1","machine-1",true,true,{QString("project-1")}};
        ForwardSessionGuard guard;QVERIFY(guard.open(hello,u"machine-1",registration,{},{},{},{{"project-1","revision-1"}},1));
        QByteArray bytes;QVERIFY(ForwardWelcomeCodec::encode(*guard.welcome(),&bytes));QCOMPARE(QJsonDocument::fromJson(bytes).object().size(),9);
        hello.capabilities.unite({"capabilityNegotiationV1","iec61850DataV1","iec61850ResourcesV1"});
        QVERIFY(guard.open(hello,u"machine-1",registration,{},{},{},{{"project-1","revision-1"}},2,
            {"iec61850ResourcesV1","iec61850DataV1"}));
        QVERIFY(ForwardWelcomeCodec::encode(*guard.welcome(),&bytes));QCOMPARE(QJsonDocument::fromJson(bytes).object().size(),10);
        QVERIFY(guard.welcome()->negotiatedCapabilities.contains("iec61850DataV1"));
    }
    void typedMmsSnapshotRequiresNegotiationEvenWithoutRawQuality() {
        ForwardWelcome welcome;welcome.nodeId="node-1";welcome.instanceId="instance-1";welcome.sessionEpoch=1;welcome.expectedConfigRevisions={{"project-1","revision-1"}};
        const QHash<QString,TrustedSnapshotBinding> trusted{{"point-1",{"binding-1","channel-1","iec61850","singlePoint"}}};
        PointSnapshotImage image;image.identity={"project-1","node-1","instance-1","revision-1","stream-1"};image.snapshotId="snapshot-1";image.sessionEpoch=1;image.nextSequence=1;image.sourceGenerations={{"binding-1",1}};
        PointSnapshotValue point;point.pointId="point-1";point.bindingId="binding-1";point.channelId="channel-1";point.sourceGeneration=1;point.value=true;point.quality.validity=Validity::Suspect;point.receivedTime={1,0};image.points={{"point-1",point}};
        realtime::PointPartitionStore partition;PointBatchSequenceGate gate;
        QVERIFY(!PointSnapshotInstaller::install(image,welcome,trusted,&partition,&gate));QVERIFY(!partition.readSnapshot());
        welcome.negotiatedCapabilities={"capabilityNegotiationV1","iec61850DataV1"};
        QVERIFY(PointSnapshotInstaller::install(image,welcome,trusted,&partition,&gate));QVERIFY(!partition.readSnapshot()->points["point-1"].quality.raw);
        image.points["point-1"].value=double(1);QVERIFY(!PointSnapshotInstaller::install(image,welcome,trusted,&partition,&gate));
        image.points["point-1"].value=true;image.points["point-1"].quality.raw=RawQuality{"iec104",0};QVERIFY(!PointSnapshotInstaller::install(image,welcome,trusted,&partition,&gate));
        image.points["point-1"].quality.raw=RawQuality{"iec61850",8192};QVERIFY(!PointSnapshotInstaller::install(image,welcome,trusted,&partition,&gate));
        image.points["point-1"].quality.raw.reset();image.points["point-1"].quality.validity=Validity::Good;QVERIFY(!PointSnapshotInstaller::install(image,welcome,trusted,&partition,&gate));
    }
    void mmsSoeKeepsUnknownMetadataAndRejectsWrongSourceBeforeWrite() {
        MmsInbox inbox;app::ForwardEventInputService service(inbox,[](QStringView,QStringView,QStringView){
            return std::optional{app::ForwardEventInputService::PublishedBindings{{"point-1",{"binding-1","channel-1",0,0,true,"iec61850","singlePoint"}}}};
        });
        QJsonObject event{{"eventId","event-1"},{"eventKind","pointTransition"},{"pointId","point-1"},{"bindingId","binding-1"},{"channelId","channel-1"},{"sourceGeneration","1"},{"sequence","1"},{"sourceEventId",QJsonValue::Null},{"sourceSequence",QJsonValue::Null},{"effectiveConfigRevision","revision-1"},{"origin","live"},{"value",QJsonObject{{"kind","singlePoint"},{"value",true}}},{"quality",QJsonObject{{"validity","suspect"},{"freshness","unknown"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}}},{"sourceTime",QJsonValue::Null},{"receivedTime",QJsonObject{{"seconds","1"},{"nanos",0}}}};
        auto batch=[&](){return QJsonDocument(QJsonObject{{"protocolVersion","1"},{"schemaVersion",1},{"messageType","EventBatch"},{"projectId","project-1"},{"nodeId","node-1"},{"instanceId","instance-1"},{"configRevision","revision-1"},{"streamId","stream-1"},{"events",QJsonArray{event}}}).toJson(QJsonDocument::Compact);};
        QVERIFY(service.persist(batch()));QCOMPARE(inbox.writes,1);QCOMPARE(inbox.stored,QJsonArray{event});
        auto quality=event["quality"].toObject();quality["raw"]=QJsonObject{{"protocol","iec104"},{"bits","0"}};event["quality"]=quality;QVERIFY(!service.persist(batch()));QCOMPARE(inbox.writes,1);
        quality["raw"]=QJsonObject{{"protocol","iec61850"},{"bits","8192"}};event["quality"]=quality;QVERIFY(!service.persist(batch()));QCOMPARE(inbox.writes,1);
        quality["raw"]=QJsonValue::Null;event["quality"]=quality;event["value"]=QJsonObject{{"kind","float64"},{"value",1.0}};QVERIFY(!service.persist(batch()));QCOMPARE(inbox.writes,1);
    }
    void sclArtifactFullBackupRoundTrip() {
        project::NodeRuntimeArtifact artifact;artifact.projectId="project-1";artifact.revisionId="revision-1";artifact.nodeId="node-1";artifact.sourceRowVersion=1;artifact.rowVersion=1;
        artifact.modelJson=model();artifact.modelSha256=QCryptographicHash::hash(artifact.modelJson,QCryptographicHash::Sha256).toHex();artifact.createdAtUtc=artifact.updatedAtUtc=QDateTime::currentDateTimeUtc();
        const auto bytes=project::NodeRuntimeArtifactPackageCodec::encode(artifact);QVERIFY(!bytes.isEmpty());
        std::optional<project::NodeRuntimeArtifact> restored;QVERIFY(project::NodeRuntimeArtifactPackageCodec::decode(bytes,project::ProjectPackageImportMode::BackupRestore,&restored));QVERIFY(restored);QCOMPARE(restored->modelJson,artifact.modelJson);
        QVERIFY(project::NodeRuntimeArtifactPackageCodec::decode(bytes,project::ProjectPackageImportMode::Clone,&restored));QVERIFY(!restored);
    }
};
QTEST_GUILESS_MAIN(TestForwardIec61850)
#include "test_forward_iec61850.moc"
