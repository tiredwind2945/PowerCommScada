#include "../support/central_engineering_input.h"
#include "powercommscada/project/EngineeringSetup.h"
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QSet>
#include <QTest>
#include <algorithm>
#ifdef REAL_WORKBOOK_RUNTIME_BUNDLE
#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include "../../server/forward/runtime/forwardruntimehost.h"
#include <powercomm/forwardmodel/RuntimeBundleModel.h>
#endif
using namespace powercommscada;
using namespace powercommscada::project;
namespace {
QByteArray encoded(const QJsonObject &v){return QJsonDocument(v).toJson(QJsonDocument::Compact);}
QString issueCodes(const QJsonObject &report){QStringList codes;for(const auto &v:report["issues"].toArray())codes<<v.toObject()["code"].toString();return codes.join(',');}
}
class RealWorkbookPlanningTest:public QObject {
 Q_OBJECT
private slots:
 void allWorkbooksProduceDistinctInputs(){
    const auto path=qEnvironmentVariable("POWERCOMMSCADA_REAL_WORKBOOK_DIR");
    if(path.isEmpty())QSKIP("Set POWERCOMMSCADA_REAL_WORKBOOK_DIR to the read-only input directory");
    const QDir dir(path);const auto entries=dir.entryInfoList({"*.xlsx"},QDir::Files,QDir::Name);
    QCOMPARE(entries.size(),79);
    EngineeringSnapshot s;s.project.projectId="real-workbook-capacity";s.project.name="Capacity fixture";s.revision.projectId=s.project.projectId;s.revision.revisionId="draft";
    auto input=test::centralEngineeringInput(s.project.projectId,0);input["scheme"]="forward";auto sources=input["sources"].toArray();while(sources.size()>entries.size())sources.removeLast();
    qint64 inputBytes=0;QHash<QString,int> channelOrder;
    for(qsizetype i=0;i<entries.size();++i){
       QFile file(entries[i].absoluteFilePath());QVERIFY2(file.open(QIODevice::ReadOnly),"Unable to read workbook");const auto raw=file.readAll();QVERIFY(!raw.isEmpty());inputBytes+=raw.size();
       auto source=sources[i].toObject();source["equipmentCode"]="";source["equipmentName"]="";channelOrder.insert(source["channelId"].toString(),int(i));
       auto fileObject=source["files"].toArray().at(0).toObject();fileObject["name"]=entries[i].fileName();fileObject["format"]="xlsx";fileObject["contentBase64"]=QString::fromLatin1(raw.toBase64());fileObject["sha256"]=QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex());fileObject["autoRecognize"]=true;fileObject["ioaStart"]=1;
       source["files"]=QJsonArray{fileObject};sources[i]=source;
    }
    input["sources"]=sources;s.setup={s.project.projectId,s.revision.revisionId,1,encoded(input)};
    QElapsedTimer timer;timer.start();auto automatic=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Automatic);qInfo()<<"automatic ms"<<timer.elapsed()<<"input bytes"<<inputBytes<<"issue codes"<<issueCodes(automatic.report);
    QVERIFY2(automatic.ready,qPrintable(issueCodes(automatic.report)));QCOMPARE(automatic.report["pointCount"].toInt(),168744);const auto autoSha=automatic.sha256;automatic={};
    timer.restart();auto plan=planEngineeringSetup(s,{"node-1"},EngineeringPlanDetail::Generation);qInfo()<<"generation ms"<<timer.elapsed()<<"issue codes"<<issueCodes(plan.report);
    QVERIFY2(plan.ready,qPrintable(issueCodes(plan.report)));QCOMPARE(plan.sha256,autoSha);QCOMPARE(plan.projection.channels.size(),79);QCOMPARE(plan.projection.points.size(),168744);
    QSet<QString> pointIds,bindingIds,addresses;QHash<QString,int> byChannel,analogByChannel,statusByChannel,duplicateNamesByChannel;QHash<QString,int> names;
    QVector<QVector<QString>> sourceStatus(79),sourceAnalog(79);for(int i=0;i<79;++i){sourceStatus[i].resize(1246);sourceAnalog[i].resize(890);}
    for(const auto &point:plan.projection.points){
       QVERIFY(!pointIds.contains(point.pointId));pointIds.insert(point.pointId);QCOMPARE(point.iec104Inputs.size(),1);const auto &binding=point.iec104Inputs.first();
       QVERIFY(!bindingIds.contains(binding.bindingId));bindingIds.insert(binding.bindingId);const auto address=binding.channelId+"/"+QString::number(binding.ioa);QVERIFY(!addresses.contains(address));addresses.insert(address);++byChannel[binding.channelId];
       QVERIFY(channelOrder.contains(binding.channelId));const auto channelIndex=channelOrder.value(binding.channelId);
       if(point.type==LogicalPointType::Analog){++analogByChannel[binding.channelId];QCOMPARE(binding.typeId,quint8(13));QVERIFY(binding.ioa>=0x4001&&binding.ioa<0x4001+890);sourceAnalog[channelIndex][binding.ioa-0x4001]=point.name;}
       else if(point.type==LogicalPointType::SinglePoint){++statusByChannel[binding.channelId];QCOMPARE(binding.typeId,quint8(1));QVERIFY(binding.ioa>=1&&binding.ioa<=1246);sourceStatus[channelIndex][binding.ioa-1]=point.name;}
       else QFAIL("Unexpected type");
       QVERIFY(!point.name.isEmpty());if(++names[binding.channelId+"/"+point.name]>1)++duplicateNamesByChannel[binding.channelId];
    }
    QCOMPARE(byChannel.size(),79);for(auto it=byChannel.cbegin();it!=byChannel.cend();++it){QCOMPARE(it.value(),2136);QCOMPARE(analogByChannel.value(it.key()),890);QCOMPARE(statusByChannel.value(it.key()),1246);QCOMPARE(duplicateNamesByChannel.value(it.key()),324);}
    int duplicateNames=0;for(auto n:names)if(n>1)duplicateNames+=n-1;QCOMPARE(duplicateNames,25596);
    // Independent reference: every cached B-column name, sorted by filename,
    // status then analog worksheet, in row order, UTF-8 with NUL separators.
    QCryptographicHash nameDigest(QCryptographicHash::Sha256);for(int i=0;i<79;++i)for(const auto *group:{&sourceStatus[i],&sourceAnalog[i]})for(const auto &name:*group){nameDigest.addData(name.toUtf8());nameDigest.addData(QByteArrayView("\0",1));}
    QCOMPARE(nameDigest.result().toHex(),QByteArray("405c0d0ddd1e4c152edd36265b1cc87b354458e918ffe960aa601488d7363a08"));
    QCOMPARE(plan.projection.generated["origins"].toObject().size(),168744);
    input["generated"]=plan.projection.generated;const auto setupBytes=encoded(input);QJsonObject checked;QString error;
    QVERIFY2(decodeEngineeringSetup(setupBytes,&checked,&error),qPrintable(error));
    qInfo()<<"points"<<plan.projection.points.size()<<"duplicate name entries"<<duplicateNames<<"generated setup bytes"<<setupBytes.size()<<"plan sha"<<plan.sha256;
#ifdef REAL_WORKBOOK_RUNTIME_BUNDLE
    if(qEnvironmentVariableIsSet("POWERCOMMSCADA_REAL_WORKBOOK_BUNDLE")) {
       using namespace powercommscada::integration::forward_;
       RuntimeModelSource runtime;runtime.projectId=s.project.projectId;
       for(const auto &channel:plan.projection.channels){
          QVERIFY(channel.iec104Client);RuntimeIec104ChannelSource target;target.channelId=channel.channelId;target.name=channel.channelId;target.nodeId=channel.nodeId;target.protocolId=channel.protocolId;target.enabled=channel.enabled;target.acquisitionRole=true;target.configured=true;
          target.remoteAddress=channel.iec104Client->remoteAddress;target.port=channel.iec104Client->port;target.commonAddress=channel.iec104Client->commonAddress;target.stationTimeZone=channel.iec104Client->stationTimeZone;runtime.channels.append(target);
       }
       quint32 outputAddress=1;
       for(const auto &point:plan.projection.points){
          const auto &binding=point.iec104Inputs.first();RuntimePointSource target;target.pointId=point.pointId;target.name=point.name;target.unit=point.unit;target.type=point.type==LogicalPointType::Analog?RuntimePointType::Analog:RuntimePointType::SinglePoint;
          target.inputs.append({binding.bindingId,binding.channelId,binding.ioa,binding.typeId,binding.enabled});
          target.rangeOutputs.append({QString("output-%1").arg(outputAddress),"upstream",outputAddress,binding.typeId,true});++outputAddress;runtime.points.append(target);
       }
       const QJsonObject destination{{"destinationId","upstream"},{"name","Output"},{"nodeId","node-1"},{"enabled",true},{"protocol","iec104Server"},{"qualityLossPolicy","allowWithDiagnostic"},
         {"sendPolicy",QJsonObject{{"mode","onChange"},{"deadband",0},{"intervalMs",1000},{"durable",false}}},
         {"iec104Server",QJsonObject{{"listenAddress","127.0.0.1"},{"port",12404},{"commonAddress",1},{"maximumConnections",4},{"independentSessions",false},{"interrogationEnabled",true},{"clockSynchronizationEnabled",false},{"stationTimeZone","UTC"}}}};
       runtime.forwardingConfigurationJson=encoded(QJsonObject{{"schemaVersion",1},{"projectId",s.project.projectId},{"destinations",QJsonArray{destination}},{"mappings",QJsonArray{}}});
       plan={};checked={};input={};s.setup.setupJson.clear();pointIds.clear();bindingIds.clear();addresses.clear();names.clear();sourceStatus.clear();sourceAnalog.clear();
       if(qEnvironmentVariableIsSet("POWERCOMMSCADA_REAL_WORKBOOK_SINGLE_MODEL")) {
          if(qEnvironmentVariableIsSet("POWERCOMMSCADA_REAL_WORKBOOK_EXPAND_200K")) {
             QHash<QString,QString> extraChannels;
             const qsizetype additional=200000-runtime.points.size();
             for(qsizetype i=0;i<additional;++i) {
                auto point=runtime.points.at(i);auto &binding=point.inputs[0];const auto oldChannel=binding.channelId;
                if(!extraChannels.contains(oldChannel)) {
                   auto channel=std::find_if(runtime.channels.cbegin(),runtime.channels.cend(),[&](const auto &c){return c.channelId==oldChannel;});
                   QVERIFY(channel!=runtime.channels.cend());auto extra=*channel;extra.channelId+=QStringLiteral("-expanded");extra.name=extra.channelId;++extra.port;
                   extraChannels.insert(oldChannel,extra.channelId);runtime.channels.append(extra);
                }
                point.pointId+=QStringLiteral("-expanded");binding.bindingId+=QStringLiteral("-expanded");binding.channelId=extraChannels.value(oldChannel);
                point.rangeOutputs[0].mappingId+=QStringLiteral("-expanded");point.rangeOutputs[0].ioa+=168744;runtime.points.append(point);
             }
             QCOMPARE(runtime.points.size(),200000);
             qInfo()<<"expanded synthetic input points"<<runtime.points.size()<<"channels"<<runtime.channels.size();
          }
          timer.restart();const auto model=FrameworkAppRuntimeModelBuilder{}.build(runtime,u"node-1");
          qInfo()<<"real-input single model bytes"<<model.modelJson.size()<<"build and validation ms"<<timer.elapsed()<<"diagnostic"<<model.diagnosticCode;
          QVERIFY2(model.valid(),qPrintable(model.diagnosticCode));
          QVERIFY(model.modelJson.size()>47*1024*1024);
          QVERIFY(model.modelJson.size()<=256*1024*1024);
          if(qEnvironmentVariableIsSet("POWERCOMMSCADA_REAL_WORKBOOK_RUNTIME_LOAD")) {
             runtime={};timer.restart();PowerCommForwarder::ForwardRuntimeHost host;
             const auto loaded=host.load(model.modelJson,{},true);
             qInfo()<<"single-model Forward load ms"<<timer.elapsed()<<"ok"<<bool(loaded);
             QVERIFY2(loaded,qPrintable(loaded ? QString{} : loaded.error().message));
          }
          return;
       }
       timer.restart();const auto bundle=FrameworkAppRuntimeModelBuilder{}.buildRealtimeBundle(runtime,u"draft",1,u"node-1",nullptr,&error);
       QVERIFY2(bundle,qPrintable(error));qsizetype totalBytes=0;for(const auto &block:bundle->blocks)totalBytes+=block.size();
       qInfo()<<"real-input bundle bytes"<<totalBytes<<"blocks"<<bundle->blocks.size()<<"build ms"<<timer.elapsed();
       timer.restart();const auto decoded=PowerComm::ForwardModel::decodeRuntimeBundleModel(*bundle,&error);QVERIFY2(decoded,qPrintable(error));
       QCOMPARE(decoded->model.channels.size(),80);QCOMPARE(decoded->model.points.size(),168744*2);QCOMPARE(decoded->model.mappings.size(),168744);qInfo()<<"bundle decode ms"<<timer.elapsed();
    }
#endif
 }
};
QTEST_GUILESS_MAIN(RealWorkbookPlanningTest)
#include "test_engineering_real_workbooks.moc"
