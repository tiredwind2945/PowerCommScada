#include "powercommscada/integration/forward/RuntimeModelValidator.h"
#include "powercommscada/integration/forward/RuntimeModelBuilder.h"

#include <QTest>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QElapsedTimer>
#include <QCryptographicHash>
#include <future>

#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
#include <powercomm/app/model/projectmodeljsoncodec.h>
#endif

using powercommscada::integration::forward_::FrameworkAppRuntimeModelValidator;
using powercommscada::integration::forward_::FrameworkAppRuntimeModelBuilder;

class TestForwardRuntimeModelValidator : public QObject
{
    Q_OBJECT
private slots:
    void rejectsWhenUnavailableOrInvalid();
    void buildsInputOnlyModelAndRejectsSourceConflicts();
    void buildsCounterModelsWithoutAnalogOrPartialTimeCoercion();
    void inputProjectionCacheIsImmutableContentAddressedAndBounded();
    void projectsMoreThan4096InputBindings();
    void catalogProjectionCachePreservesExactContentAndBudgets();
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    void validatesCanonicalModelWithFramework();
#endif
};

void TestForwardRuntimeModelValidator::catalogProjectionCachePreservesExactContentAndBudgets()
{
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    using namespace powercommscada::integration::forward_;
    RuntimeModelSource source;RuntimeIec104ChannelSource channel;
    channel.channelId="catalog-cache-channel";channel.nodeId="node-1";channel.name="通道";
    channel.protocolId="iec104";channel.acquisitionRole=true;channel.enabled=true;
    channel.configured=true;channel.remoteAddress="127.0.0.1";channel.stationTimeZone="UTC";source.channels.append(channel);
    for(int i=1;i<=20000;++i){RuntimePointSource point;point.pointId=QString("catalog-cache-%1").arg(i);point.name=point.pointId;
        point.type=RuntimePointType::SinglePoint;point.inputs.append({QString("catalog-binding-%1").arg(i),channel.channelId,quint32(i),1,true});source.points.append(point);}
    const auto built=FrameworkAppRuntimeModelBuilder{}.build(source);QVERIFY2(built.valid(),qPrintable(built.diagnosticCode));
    FrameworkAppRuntimeModelValidator validator;RuntimeCatalogModelMetadata metadata;
    const auto before=validator.catalogMetadataCacheMetrics();QElapsedTimer timer;timer.start();
    QVERIFY(validator.catalogMetadata(built.modelJson,&metadata));const auto cold=timer.elapsed();
    QCOMPARE(metadata.points.size(),20000);metadata.points[0].name="modified-reader-copy";
    timer.restart();QVERIFY(validator.catalogMetadata(built.modelJson,&metadata));const auto warm=timer.elapsed();
    QCOMPARE(metadata.points.first().name,QString("catalog-cache-1"));QVERIFY(metadata.points.first().inputs.first().enabled);
    std::vector<std::future<bool>> readers;
    for(int i=0;i<4;++i)readers.push_back(std::async(std::launch::async,[&]{RuntimeCatalogModelMetadata copy;
        return validator.catalogMetadata(built.modelJson,&copy)&&copy.points.size()==20000&&copy.points.last().pointId=="catalog-cache-20000";}));
    for(auto &reader:readers)QVERIFY(reader.get());
    qInfo()<<"20k catalog projection cold/warm ms"<<cold<<warm;
    const auto loaded=validator.catalogMetadataCacheMetrics();QVERIFY(loaded.hits>=before.hits+5);
    QVERIFY(loaded.entries<=16);QVERIFY(loaded.chargedBytes<=32*1024*1024);
    const auto digest=QCryptographicHash::hash(built.modelJson,QCryptographicHash::Sha256).toHex();
    QVERIFY(validator.catalogMetadataVerified(built.modelJson,digest,&metadata));
    QCOMPARE(metadata.points.size(),20000);
    const auto verified=validator.catalogMetadataCacheMetrics();
    QVERIFY(!validator.catalogMetadataVerified(built.modelJson,QByteArray(64,'0'),&metadata));
    QVERIFY(!validator.catalogMetadataVerified(built.modelJson,QByteArray(),&metadata));
    QVERIFY(!validator.catalogMetadataVerified(built.modelJson+QByteArray(" "),digest,&metadata));
    QCOMPARE(validator.catalogMetadataCacheMetrics().hits,verified.hits);
    // Compare the previous two-hash path with the verified single-hash path
    // on the same warm, real 20k-point model; timing is evidence, not a gate.
    for(int i=0;i<5;++i) {
        qint64 previousNs=0, currentNs=0;
        const auto previous=[&] {QElapsedTimer t;t.start();
            const auto actual=QCryptographicHash::hash(built.modelJson,QCryptographicHash::Sha256).toHex();
            const bool ok=actual==digest && validator.catalogMetadata(built.modelJson,&metadata);
            previousNs=t.nsecsElapsed();return ok;};
        const auto current=[&] {QElapsedTimer t;t.start();
            const bool ok=validator.catalogMetadataVerified(built.modelJson,digest,&metadata);
            currentNs=t.nsecsElapsed();return ok;};
        if(i%2){QVERIFY(current());QVERIFY(previous());}else{QVERIFY(previous());QVERIFY(current());}
        qInfo()<<"20k warm catalog digest comparison bytes"<<built.modelJson.size()
               <<"two_hash_ns"<<previousNs<<"one_hash_ns"<<currentNs;
    }
    // Different bytes must not reuse names, source eligibility or validation.
    auto model=QJsonDocument::fromJson(built.modelJson).object();auto channels=model["channels"].toArray();
    auto changed=channels[0].toObject();changed["enabled"]=false;changed["name"]="已停用";channels[0]=changed;model["channels"]=channels;
    QVERIFY(validator.catalogMetadata(QJsonDocument(model).toJson(QJsonDocument::Compact),&metadata));
    QCOMPARE(metadata.channels.first().name,QString("已停用"));QVERIFY(!metadata.points.first().inputs.first().enabled);
    auto bindings=model["bindings"].toArray();bindings.append(bindings[0]);model["bindings"]=bindings;
    QVERIFY(!validator.catalogMetadata(QJsonDocument(model).toJson(QJsonDocument::Compact),&metadata));
    // Exercise both entry and byte eviction with small independent valid models.
    source.points=source.points.mid(0,1);
    const auto small=FrameworkAppRuntimeModelBuilder{}.build(source);QVERIFY(small.valid());
    for(int i=0;i<24;++i)QVERIFY(validator.catalogMetadata(small.modelJson+QByteArray(i,' '),&metadata));
    for(int i=0;i<5;++i)QVERIFY(validator.catalogMetadata(small.modelJson+QByteArray(4*1024*1024+i,' '),&metadata));
    const auto after=validator.catalogMetadataCacheMetrics();QVERIFY(after.entries<16);
    QVERIFY(after.chargedBytes<=32*1024*1024);QVERIFY(after.evictions>loaded.evictions);
    QVERIFY(!validator.catalogMetadata(QByteArrayLiteral("{}"),&metadata));
    QVERIFY(!validator.catalogMetadata(QByteArray(64*1024*1024+1,' '),&metadata));
#endif
}

void TestForwardRuntimeModelValidator::projectsMoreThan4096InputBindings()
{
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    using namespace powercommscada::integration::forward_;
    RuntimeModelSource source;RuntimeIec104ChannelSource channel;
    channel.channelId="channel-1";channel.nodeId="node-1";channel.name="Source";
    channel.protocolId="iec104";channel.acquisitionRole=true;channel.enabled=true;
    channel.configured=true;channel.remoteAddress="127.0.0.1";channel.stationTimeZone="UTC";source.channels.append(channel);
    for(int i=1;i<=5000;++i){RuntimePointSource point;point.pointId=QString("point-%1").arg(i);point.name=point.pointId;
        point.type=RuntimePointType::SinglePoint;point.inputs.append({QString("binding-%1").arg(i),channel.channelId,quint32(i),1,true});source.points.append(point);}
    const auto built=FrameworkAppRuntimeModelBuilder{}.build(source);QVERIFY2(built.valid(),qPrintable(built.diagnosticCode));
    const auto nativeBindings=QJsonDocument::fromJson(built.modelJson).object().value("bindings").toArray();
    QCOMPARE(nativeBindings.size(),5000);QVERIFY(nativeBindings.first().toObject().value("enabled").toBool());
    QCOMPARE(nativeBindings.first().toObject().value("mode").toInt(-1),0);
    QHash<QString,PublishedInputBinding> projected;QVERIFY(FrameworkAppRuntimeModelValidator{}.inputBindings(built.modelJson,&projected));
    QCOMPARE(projected.size(),5000);QCOMPARE(projected["point-5000"].bindingId,QString("binding-5000"));QCOMPARE(projected["point-5000"].ioa,quint32(5000));
#endif
}

void TestForwardRuntimeModelValidator::inputProjectionCacheIsImmutableContentAddressedAndBounded()
{
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    using namespace powercommscada::integration::forward_;
    RuntimeModelSource source;RuntimeIec104ChannelSource channel;
    channel.channelId="cache-channel";channel.nodeId="cache-node";channel.name="Cache";
    channel.protocolId="iec104";channel.acquisitionRole=true;channel.enabled=true;
    channel.configured=true;channel.remoteAddress="127.0.0.1";channel.stationTimeZone="UTC";
    source.channels.append(channel);
    RuntimePointSource point;point.pointId="cache-point";point.name="Cache";point.type=RuntimePointType::SinglePoint;
    point.inputs.append({"cache-binding","cache-channel",100,1,true});source.points.append(point);
    FrameworkAppRuntimeModelValidator validator;QByteArray last;
    const auto before=validator.inputBindingCacheMetrics();
    for(int i=0;i<24;++i){
        source.points[0].inputs[0].ioa=100+i;
        const auto built=FrameworkAppRuntimeModelBuilder{}.build(source);QVERIFY2(built.valid(),qPrintable(built.diagnosticCode));
        QHash<QString,PublishedInputBinding> projected;QVERIFY(validator.inputBindings(built.modelJson,&projected));
        QCOMPARE(projected["cache-point"].ioa,quint32(100+i));projected["cache-point"].bindingId="modified-reader-copy";
        QVERIFY(validator.inputBindings(built.modelJson,&projected));QCOMPARE(projected["cache-point"].bindingId,QString("cache-binding"));
        last=built.modelJson;
    }
    const auto after=validator.inputBindingCacheMetrics();QVERIFY(after.entries<=16);QVERIFY(after.chargedBytes<=32*1024*1024);
    QVERIFY(after.hits>=before.hits+24);QVERIFY(after.evictions>before.evictions);
    // Valid JSON whitespace changes exact bytes without adding model points;
    // this exercises the byte budget independently of the entry-count budget.
    const auto small=last;
    for(int i=0;i<5;++i){
        last=small+QByteArray(4*1024*1024+i,' ');QHash<QString,PublishedInputBinding> projected;
        QVERIFY(validator.inputBindings(last,&projected));QCOMPARE(projected["cache-point"].ioa,quint32(123));
    }
    const auto large=validator.inputBindingCacheMetrics();QVERIFY(large.entries<16);
    QVERIFY(large.chargedBytes<=32*1024*1024);QVERIFY(large.evictions>after.evictions);
    last[0]='[';QHash<QString,PublishedInputBinding> rejected;QVERIFY(!validator.inputBindings(last,&rejected));QVERIFY(rejected.isEmpty());
#endif
}

void TestForwardRuntimeModelValidator::buildsCounterModelsWithoutAnalogOrPartialTimeCoercion()
{
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    using namespace powercommscada::integration::forward_;
    RuntimeModelSource source;
    RuntimeIec104ChannelSource channel;
    channel.channelId="channel-1";channel.nodeId="node-1";channel.name="Counter";
    channel.protocolId="iec104";channel.acquisitionRole=true;channel.enabled=true;
    channel.configured=true;channel.remoteAddress="127.0.0.1";channel.stationTimeZone="UTC";
    source.channels.append(channel);
    RuntimePointSource point;point.pointId="counter-1";point.name="Counter";point.unit=QStringLiteral("次");
    point.type=RuntimePointType::Counter;point.inputs.append({"binding-1","channel-1",101,15,true});
    source.points.append(point);
    for (quint8 typeId : {15,37}) {
        source.points[0].inputs[0].typeId=typeId;
        const auto built=FrameworkAppRuntimeModelBuilder{}.build(source);
        QVERIFY2(built.valid(),qPrintable(built.diagnosticCode));
        QHash<QString,PublishedInputBinding> bindings;
        QVERIFY(FrameworkAppRuntimeModelValidator{}.inputBindings(built.modelJson,&bindings));
        QCOMPARE(bindings["counter-1"].valueKind,QString("int64"));
        QCOMPARE(bindings["counter-1"].typeId,typeId);
        RuntimeCatalogModelMetadata metadata;
        QVERIFY(FrameworkAppRuntimeModelValidator{}.catalogMetadata(built.modelJson,&metadata));
        QCOMPARE(metadata.points.first().valueKind,QString("counter"));
        source.points[0].type=RuntimePointType::Analog;
        QVERIFY(!FrameworkAppRuntimeModelBuilder{}.build(source).valid());
        source.points[0].type=RuntimePointType::Counter;
    }
    for (quint8 typeId : {13,16,35,36}) {
        source.points[0].inputs[0].typeId=typeId;
        QVERIFY(!FrameworkAppRuntimeModelBuilder{}.build(source).valid());
    }
#endif
}

void TestForwardRuntimeModelValidator::rejectsWhenUnavailableOrInvalid()
{
    const FrameworkAppRuntimeModelValidator validator;
    const auto invalid = validator.validate(QByteArrayLiteral("{\"schemaVersion\":5}"));
    QVERIFY(!invalid.valid);
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    QVERIFY(validator.available());
    QCOMPARE(invalid.diagnosticCode, QStringLiteral("FRAMEWORK_MODEL_DECODE_FAILED"));
#else
    QVERIFY(!validator.available());
    QCOMPARE(invalid.diagnosticCode, QStringLiteral("FRAMEWORK_APP_VALIDATOR_UNAVAILABLE"));
#endif
}

void TestForwardRuntimeModelValidator::buildsInputOnlyModelAndRejectsSourceConflicts()
{
    using namespace powercommscada::integration::forward_;
    RuntimeModelSource source;
    RuntimeIec104ChannelSource channel;
    channel.channelId = QStringLiteral("channel-1");
    channel.nodeId = QStringLiteral("node-1");
    channel.name = QStringLiteral("IEC104 输入");
    channel.protocolId = QStringLiteral("iec104");
    channel.acquisitionRole = true;
    channel.enabled = true;
    channel.configured = true;
    channel.remoteAddress = QStringLiteral("127.0.0.1");
    channel.stationTimeZone = QStringLiteral("UTC");
    source.channels.append(channel);
    RuntimePointSource point;
    point.pointId = QStringLiteral("point-1");
    point.name = QStringLiteral("状态点");
    point.type = RuntimePointType::SinglePoint;
    point.inputs.append({QStringLiteral("binding-1"), channel.channelId, 10, 1, true});
    source.points.append(point);
    const FrameworkAppRuntimeModelBuilder builder;
    const auto built = builder.build(source);
#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
    QVERIFY2(built.valid(), qPrintable(built.diagnosticCode));
    QVERIFY(FrameworkAppRuntimeModelValidator{}.validate(built.modelJson).valid);
    point.pointId = QStringLiteral("point-2");
    point.inputs[0].bindingId = QStringLiteral("binding-2");
    source.points.append(point);
    QCOMPARE(builder.build(source).diagnosticCode,
             QStringLiteral("MODEL_INPUT_ADDRESS_CONFLICT"));
    source.points[1].inputs[0].ioa = 11;
    source.points[0].inputs.append({QStringLiteral("binding-3"),
        channel.channelId, 12, 1, true});
    QCOMPARE(builder.build(source).diagnosticCode,
             QStringLiteral("MODEL_POINT_MULTIPLE_WRITERS"));
    source.points[0].inputs.removeLast();
    auto otherNode = channel;
    otherNode.channelId = QStringLiteral("channel-2");
    otherNode.nodeId = QStringLiteral("node-2");
    otherNode.remoteAddress = QStringLiteral("127.0.0.2");
    source.channels.append(otherNode);
    QCOMPARE(builder.build(source).diagnosticCode,
             QStringLiteral("MODEL_MULTIPLE_NODES_UNSUPPORTED"));
    source.points[1].inputs[0].channelId = otherNode.channelId;
    const auto nodeOne = builder.build(source, QStringLiteral("node-1"));
    const auto nodeTwo = builder.build(source, QStringLiteral("node-2"));
    QVERIFY2(nodeOne.valid(), qPrintable(nodeOne.diagnosticCode));
    QVERIFY2(nodeTwo.valid(), qPrintable(nodeTwo.diagnosticCode));
    const auto nodeOneJson = QJsonDocument::fromJson(nodeOne.modelJson).object();
    const auto nodeTwoJson = QJsonDocument::fromJson(nodeTwo.modelJson).object();
    QCOMPARE(nodeOneJson.value(QStringLiteral("channels")).toArray().size(), 1);
    QCOMPARE(nodeOneJson.value(QStringLiteral("points")).toArray().size(), 1);
    QCOMPARE(nodeTwoJson.value(QStringLiteral("channels")).toArray().size(), 1);
    QCOMPARE(nodeTwoJson.value(QStringLiteral("points")).toArray().size(), 1);
    QVERIFY(!nodeOne.modelJson.contains(QByteArrayLiteral("channel-2")));
    QVERIFY(!nodeTwo.modelJson.contains(QByteArrayLiteral("channel-1")));
    source.points[0].inputs.append({QStringLiteral("binding-3"),
        otherNode.channelId, 12, 1, true});
    QCOMPARE(builder.build(source, QStringLiteral("node-1")).diagnosticCode,
             QStringLiteral("MODEL_POINT_MULTIPLE_WRITERS"));
    source.points[0].inputs.removeLast();
    source.channels[1].remoteAddress = channel.remoteAddress;
    QCOMPARE(builder.build(source, QStringLiteral("node-1")).diagnosticCode,
             QStringLiteral("MODEL_DUPLICATE_ACQUISITION"));
#else
    QCOMPARE(built.diagnosticCode,
             QStringLiteral("FRAMEWORK_APP_BUILDER_UNAVAILABLE"));
#endif
}

#if defined(POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION)
void TestForwardRuntimeModelValidator::validatesCanonicalModelWithFramework()
{
    using namespace PowerComm::App;
    const FrameworkAppRuntimeModelValidator validator;
    ProjectModel model;
    const auto encoded = ProjectModelJsonCodec::encode(model);
    QVERIFY(encoded);
    QVERIFY(validator.validate(encoded.value()).valid);

    QByteArray noncanonical = encoded.value();
    noncanonical.append(' ');
    QCOMPARE(validator.validate(noncanonical).diagnosticCode,
             QStringLiteral("FRAMEWORK_MODEL_NOT_CANONICAL"));

    auto badExtension = QJsonDocument::fromJson(encoded.value()).object();
    badExtension["scadaDerivedInputs"] = QJsonObject{{"schemaVersion", 1}, {"routes", QJsonArray{}}};
    QCOMPARE(validator.validate(QJsonDocument(badExtension).toJson(QJsonDocument::Compact)).diagnosticCode,
             QStringLiteral("MODEL_DERIVED_EXTENSION_INVALID"));

    model.points.append(PointDefinition{});
    const auto invalidPoint = ProjectModelJsonCodec::encode(model);
    QVERIFY(invalidPoint);
    QCOMPARE(validator.validate(invalidPoint.value()).diagnosticCode,
             QStringLiteral("FRAMEWORK_MODEL_STATIC_INVALID"));

    model.points.clear();
    ChannelDefinition channel;
    channel.id = {QStringLiteral("channel-1")};
    channel.name = QStringLiteral("IEC61850 测试通道");
    channel.protocol = ProtocolKind::Iec61850;
    channel.role = ChannelRole::Client;
    Iec61850ClientConfig config;
    config.remoteAddress = QStringLiteral("127.0.0.1");
    config.expectedIed = QStringLiteral("IED1");
    config.defaultAccessPoint = QStringLiteral("AP1");
    config.scdResourceId = QStringLiteral("scd-1");
    channel.config = config;
    model.channels.append(channel);
    const auto missingResource = ProjectModelJsonCodec::encode(model);
    QVERIFY(missingResource);
    QCOMPARE(validator.validate(missingResource.value()).diagnosticCode,
             QStringLiteral("FRAMEWORK_MODEL_RESOURCE_UNRESOLVED"));
}
#endif

QTEST_APPLESS_MAIN(TestForwardRuntimeModelValidator)
#include "test_forward_runtime_model_validator.moc"
