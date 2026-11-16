#include "../support/central_engineering_input.h"
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QTest>
#include <atomic>
#include <functional>
#include <thread>
#include <vector>
using namespace powercommscada;
using namespace powercommscada::project;
namespace {
QByteArray bytes(const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
EngineeringSetupRecord record(QString id) {
    return {id,"revision-1",1,bytes(emptyEngineeringSetup(id,u"forward"))};
}
void edit(EngineeringSetupRecord &r,const std::function<void(QJsonObject &)> &change){
    auto input=QJsonDocument::fromJson(r.setupJson).object();change(input);r.setupJson=bytes(input);
}
EngineeringSetupRecord largeRecord() {
    const QString project="read-scale-20k";
    auto input=test::centralEngineeringInput(project,1);input["scheme"]="forward";
    auto sources=input["sources"].toArray();while(sources.size()>2)sources.removeLast();
    QJsonObject channels,points,origins;
    for(int channel=0;channel<2;++channel){
        auto source=sources[channel].toObject();const auto channelId=source["channelId"].toString();
        Iec104ClientSettings settings;settings.remoteAddress=source["remoteAddress"].toString();settings.port=2404;settings.commonAddress=1;settings.stationTimeZone="Asia/Shanghai";
        channels[channelId]=QJsonObject{{"nodeId","node-1"},{"protocolId","iec104"},{"enabled",true},{"iec104Client",QJsonDocument::fromJson(encodeIec104ClientSettings(settings)).object()}};
        for(int row=1;row<=10000;++row){
            const auto pointId=QString("p-%1-%2").arg(channel).arg(row);
            Iec104InputBinding binding;binding.bindingId="b-"+pointId;binding.channelId=channelId;binding.ioa=row;binding.typeId=1;binding.enabled=true;
            points[pointId]=QJsonObject{{"type","single_point"},{"name",QStringLiteral("状态测点 %1").arg(row)},{"unit",""},
                {"inputs",QJsonDocument::fromJson(encodeIec104InputBindings({binding})).array()},{"historyPolicy",QJsonValue::Null}};
            origins[pointId]=QJsonObject{{"channelId",channelId},{"sourcePointKey",pointId+QString(640,'s')},{"fileId",source["files"].toArray()[0].toObject()["fileId"]},
                {"row",row+1},{"equipmentId",""},{"equipmentCode",""},{"stationId","station-A"},{"stationCode","A"},{"unassigned",true}};
        }
    }
    input["sources"]=sources;
    input["generated"]=QJsonObject{{"templateVersion",EngineeringTemplateVersion},{"channels",channels},{"points",points},
        {"origins",origins},{"equipment",QJsonObject{}},{"screens",QJsonObject{}},{"screenKeys",QJsonObject{}},
        {"inputSha256",QString::fromLatin1(engineeringDigest(engineeringEditableSetup(input)))},{"revisionRowVersion","42"}};
    return {project,"revision-20k",1,bytes(input)};
}
}
class EngineeringSetupReadTest:public QObject {
    Q_OBJECT
private slots:
    void exactContentAndRecordIdentityAreCheckedOnHits() {
        auto r=record("read-content");const auto first=engineeringSetupReadProjection(r);QVERIFY(first);
        auto before=engineeringSetupReadCacheMetrics();QVERIFY(engineeringSetupReadProjection(r));QCOMPARE(engineeringSetupReadCacheMetrics().hits,before.hits+1);
        edit(r,[](auto &o){o["historyRecordingEnabled"]=false;});
        const auto changed=engineeringSetupReadProjection(r);QVERIFY(changed);QCOMPARE(changed->summary["historyRecordingEnabled"],QJsonValue(false));
        r.projectId="other-project";QVERIFY(!engineeringSetupReadProjection(r));r.projectId="read-content";
        r.rowVersion=0;QVERIFY(!engineeringSetupReadProjection(r));r.rowVersion=7;r.revisionId="bad/id";QVERIFY(!engineeringSetupReadProjection(r));
        r.revisionId="other-revision";QVERIFY(engineeringSetupReadProjection(r));
        edit(r,[](auto &o){o["historyRecordingEnabled"]="false";});QVERIFY(!engineeringSetupReadProjection(r));
        r.setupJson="{";QVERIFY(!engineeringSetupReadProjection(r));
    }
    void returnedSummaryCannotMutateCachedValues() {
        const auto r=record("read-copy");auto first=engineeringSetupReadProjection(r);QVERIFY(first);first->summary["scheme"]="auxiliary";
        QCOMPARE(engineeringSetupReadProjection(r)->summary["scheme"],QJsonValue("forward"));
        std::atomic<bool> okay=true;std::vector<std::thread> readers;
        for(int i=0;i<4;++i)readers.emplace_back([&]{for(int j=0;j<25;++j){auto p=engineeringSetupReadProjection(r);if(!p||p->summary["scheme"]!="forward")okay=false;}});
        for(auto &reader:readers)reader.join();QVERIFY(okay);
    }
    void cacheIsBoundedByEntriesAndBytes() {
        const auto before=engineeringSetupReadCacheMetrics();
        for(int i=0;i<40;++i)QVERIFY(engineeringSetupReadProjection(record(QString("read-entry-%1").arg(i))));
        auto metrics=engineeringSetupReadCacheMetrics();QVERIFY(metrics.entries<=MaximumEngineeringSetupReadCacheEntries);QVERIFY(metrics.evictions>before.evictions);
        const auto beforeBytes=metrics.evictions;
        for(int i=0;i<8;++i){
            auto r=record(QString("read-byte-%1").arg(i));edit(r,[](auto &o){QJsonObject resolutions;for(int n=0;n<2000;++n)resolutions[QString::number(n)+QString(240,'x')]="retain";o["resolutions"]=resolutions;});
            QVERIFY(engineeringSetupReadProjection(r));
        }
        metrics=engineeringSetupReadCacheMetrics();QVERIFY(metrics.chargedBytes<=MaximumEngineeringSetupReadCacheBytes);QVERIFY(metrics.evictions>beforeBytes);
        const auto earliest=record("read-entry-0");const auto misses=metrics.misses;QVERIFY(engineeringSetupReadProjection(earliest));QCOMPARE(engineeringSetupReadCacheMetrics().misses,misses+1);
    }
    void largeBaselineMatchesOldResponseAndWarmsWithoutRetainingIt() {
        auto r=largeRecord();QString error;QJsonObject decoded;QVERIFY2(decodeEngineeringSetup(r.setupJson,&decoded,&error),qPrintable(error));
        QElapsedTimer timer;timer.start();QVERIFY(validateEngineeringSetupRecord(r));
        const auto oldSummary=engineeringSetupSummary(r);
        for(int i=0;i<2;++i){QVERIFY(decodeEngineeringSetup(r.setupJson,&decoded));QVERIFY(decoded["generated"].toObject()["inputSha256"].toString().toLatin1()==engineeringDigest(engineeringEditableSetup(decoded)));}
        const auto oldMillis=timer.elapsed();timer.restart();const auto cold=engineeringSetupReadProjection(r);QVERIFY(cold);const auto coldMillis=timer.elapsed();
        QCOMPARE(cold->summary,oldSummary);QVERIFY(cold->generationInputCurrent);QCOMPARE(cold->generatedRevisionRowVersion,quint64(42));
        const auto metrics=engineeringSetupReadCacheMetrics();timer.restart();const auto warm=engineeringSetupReadProjection(r);QVERIFY(warm);const auto warmMillis=timer.elapsed();
        QCOMPARE(engineeringSetupReadCacheMetrics().hits,metrics.hits+1);QCOMPARE(warm->summary,cold->summary);
        QVERIFY(!bytes(warm->summary).contains("contentBase64"));QVERIFY(!warm->summary.contains("generated"));
        qInfo().nospace()<<"setupBytes="<<r.setupJson.size()<<" summaryBytes="<<bytes(cold->summary).size()<<" oldFourPassMs="<<oldMillis<<" coldMs="<<coldMillis<<" warmMs="<<warmMillis;
        edit(r,[](auto &o){auto sources=o["sources"].toArray();auto source=sources[0].toObject();source["remoteAddress"]="192.0.2.222";sources[0]=source;o["sources"]=sources;});
        const auto stale=engineeringSetupReadProjection(r);QVERIFY(stale);QVERIFY(!stale->generationInputCurrent);
        edit(r,[](auto &o){auto g=o["generated"].toObject();auto points=g["points"].toObject();auto point=points["p-0-1"].toObject();point["inputs"]=QJsonArray{};points["p-0-1"]=point;g["points"]=points;o["generated"]=g;});
        QVERIFY(!engineeringSetupReadProjection(r));
    }
    void oversizedSummaryIsValidatedButNeverRetained() {
        auto input=test::centralEngineeringInput(u"read-uncached",1);auto source=input["sources"].toArray()[0].toObject();
        auto file=source["files"].toArray()[0].toObject();QJsonObject defaults;
        for(const auto *column:{"sourcePointId","pointId","name","type","ioa","typeId","unit","equipmentCode","equipmentName","category","propertyCode","stationCode","stationName","remoteAddress","port","commonAddress","nodeId","monitorIndex"})defaults[column]=QString(256,'x');
        file["defaults"]=defaults;source["importHints"]=QJsonObject{{"matchKey",QString(2048,'x')},{"addressingNote",QString(2048,'x')},{"encodingNote",QString(2048,'x')}};
        QJsonArray sources;for(int n=0;n<100;++n){source["channelId"]=QString("channel-%1").arg(n);QJsonArray files;
            for(int f=0;f<2;++f){file["fileId"]=QString("file-%1-%2").arg(n).arg(f);file["name"]=QString(256,'x');files.append(file);}source["files"]=files;sources.append(source);}
        input["sources"]=sources;QJsonObject resolutions;for(int n=0;n<2000;++n)resolutions[QString::number(n)+QString(250,'x')]="retain";input["resolutions"]=resolutions;
        EngineeringSetupRecord r{"read-uncached","revision-1",1,bytes(input)};
        const auto before=engineeringSetupReadCacheMetrics();auto first=engineeringSetupReadProjection(r);QVERIFY(first);
        QVERIFY(quint64(bytes(first->summary).size())*4+4096>MaximumEngineeringSetupReadCacheBytes);
        QVERIFY(engineeringSetupReadProjection(r));const auto after=engineeringSetupReadCacheMetrics();
        QCOMPARE(after.entries,before.entries);QCOMPARE(after.chargedBytes,before.chargedBytes);QCOMPARE(after.misses,before.misses+2);
        edit(r,[](auto &o){auto sources=o["sources"].toArray();auto s=sources[0].toObject();auto files=s["files"].toArray();auto f=files[0].toObject();f["sha256"]=QString(64,'0');files[0]=f;s["files"]=files;sources[0]=s;o["sources"]=sources;});
        QVERIFY(!engineeringSetupReadProjection(r));
    }
};
QTEST_GUILESS_MAIN(EngineeringSetupReadTest)
#include "test_engineering_setup_read.moc"
