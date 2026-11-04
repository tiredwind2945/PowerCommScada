#include "powercommscada/project/ForwardingConfigurationPackageCodec.h"
#include "powercommscada/project/ForwardingOperationPackageCodec.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QTest>

using namespace powercommscada::project;
namespace {
ForwardingConfiguration sourceConfiguration()
{
    ForwardingConfiguration configuration;
    configuration.projectId = QStringLiteral("project-1");
    ForwardingDestination destination;
    destination.destinationId = QStringLiteral("destination-1");
    destination.name = QStringLiteral("上级点流");
    destination.nodeId = QStringLiteral("node-1");
    destination.enabled = true;
    destination.protocol = ForwardingProtocol::UdpSender;
    ForwardingUdpSenderSettings settings;
    settings.remoteAddress = QStringLiteral("127.0.0.1");
    settings.remotePort = 39991;
    settings.localAddress = QStringLiteral("127.0.0.1");
    settings.maximumPendingBatches = 128;
    destination.udpSender = settings;
    destination.sendPolicy.mode = ForwardingSendMode::ChangeOrPeriodic;
    destination.sendPolicy.intervalMs = 2000;
    configuration.destinations.append(destination);
    ForwardingMapping mapping;
    mapping.mappingId = QStringLiteral("mapping-1");
    mapping.destinationId = destination.destinationId;
    mapping.sourcePointId = QStringLiteral("point-1");
    mapping.expectedPointType = LogicalPointType::DoublePoint;
    mapping.enabled = true;
    mapping.udpAddress = ForwardingUdpAddress{QStringLiteral("breaker.position")};
    configuration.mappings.append(mapping);
    return configuration;
}
ForwardingConfigurationRecord sourceRecord()
{
    const auto bytes = encodeForwardingConfiguration(sourceConfiguration());
    return {QStringLiteral("project-1"), QStringLiteral("revision-1"), 9007199254740993ULL,
        bytes, QCryptographicHash::hash(bytes, QCryptographicHash::Sha256)};
}
ReferenceRewriteMap cloneRewrites(bool point = true)
{
    ReferenceRewriteMap rewrites;
    rewrites.add(u"project", u"project-1", u"project-copy");
    rewrites.add(u"projectRevision", u"revision-1", u"revision-copy");
    rewrites.add(u"forwardingDestination", u"destination-1", u"destination-copy");
    rewrites.add(u"forwardingMapping", u"mapping-1", u"mapping-copy");
    rewrites.add(u"forwardNode", u"node-1", u"node-copy");
    if (point) rewrites.add(u"logicalPoint", u"point-1", u"point-copy");
    return rewrites;
}
QByteArray encode(const QJsonObject &value) { return QJsonDocument(value).toJson(QJsonDocument::Compact); }
}

class ForwardingPackageTest : public QObject
{
    Q_OBJECT
private slots:
    void rangesBackupCloneAndImportPreserveReferences() {
        auto c=sourceConfiguration();c.mappings.clear();auto &d=c.destinations[0];
        d.protocol=ForwardingProtocol::Iec104Server;d.udpSender.reset();d.iec104Server=ForwardingIec104ServerSettings{};
        c.iec104Ranges.append({"range-1",d.destinationId,"channel-1",1,1,100000,1,1,true});
        auto bytes=encodeForwardingConfiguration(c);ForwardingConfigurationRecord r{"project-1","revision-1",1,bytes,QCryptographicHash::hash(bytes,QCryptographicHash::Sha256)};
        const auto package=ForwardingConfigurationPackageCodec::encode(r);QVERIFY(!package.isEmpty());
        ForwardingConfigurationRecord restored;QVERIFY(ForwardingConfigurationPackageCodec::decode(package,ProjectPackageImportMode::BackupRestore,{},&restored));QCOMPARE(restored.configurationJson,bytes);
        auto rewrites=cloneRewrites();rewrites.add(u"forwardingRange",u"range-1",u"range-copy");rewrites.add(u"channel",u"channel-1",u"channel-copy");
        QVERIFY(ForwardingConfigurationPackageCodec::decode(package,ProjectPackageImportMode::Clone,rewrites,&restored));
        QVERIFY(decodeForwardingConfiguration(restored.configurationJson,&c));QCOMPARE(c.iec104Ranges[0].rangeId,QString("range-copy"));
        QCOMPARE(c.iec104Ranges[0].sourceChannelId,QString("channel-copy"));QVERIFY(!c.iec104Ranges[0].enabled);QVERIFY(c.destinations[0].nodeId.isEmpty());
        QVERIFY(!ForwardingConfigurationPackageCodec::decode(package,ProjectPackageImportMode::Clone,cloneRewrites(),&restored));
    }
    void backupPreservesExactConfigurationAndVersions();
    void projectImportDisablesAndUnassignsPhysicalOutputs();
    void cloneRewritesStableReferencesThenRequiresAssignment();
    void rejectCorruptionAndIncompleteMappingsAtomically();
    void operationBackupIsEvidenceOnly();
    void participantDependenciesAndCoverage();
};

void ForwardingPackageTest::backupPreservesExactConfigurationAndVersions()
{
    const auto source = sourceRecord();
    QString error;
    QVERIFY2(validateForwardingConfigurationRecord(source, &error), qPrintable(error));
    for (auto coverage : {PackageCoverage::FullProject, PackageCoverage::FullBackup}) {
        const auto payload = ForwardingConfigurationPackageCodec::encode(source, coverage);
        QVERIFY(!payload.isEmpty());
        ForwardingConfigurationRecord restored;
        QVERIFY2(ForwardingConfigurationPackageCodec::decode(payload, ProjectPackageImportMode::BackupRestore, {}, &restored, &error), qPrintable(error));
        QCOMPARE(restored.configurationJson, source.configurationJson);
        QCOMPARE(restored.rowVersion, source.rowVersion);
        QCOMPARE(restored.sha256, source.sha256);
        ForwardingConfiguration configuration;
        QVERIFY(decodeForwardingConfiguration(restored.configurationJson, &configuration));
        QVERIFY(configuration.destinations.first().enabled);
        QCOMPARE(configuration.destinations.first().nodeId, QStringLiteral("node-1"));
        QCOMPARE(configuration.mappings.first().expectedPointType, LogicalPointType::DoublePoint);
        QCOMPARE(configuration.mappings.first().udpAddress->key, QStringLiteral("breaker.position"));
    }
}

void ForwardingPackageTest::projectImportDisablesAndUnassignsPhysicalOutputs()
{
    ForwardingConfigurationRecord restored;
    QVERIFY(ForwardingConfigurationPackageCodec::decode(ForwardingConfigurationPackageCodec::encode(sourceRecord()),
        ProjectPackageImportMode::ProjectImport, {}, &restored));
    QCOMPARE(restored.projectId, QStringLiteral("project-1"));
    QCOMPARE(restored.rowVersion, 1ULL);
    QVERIFY(restored.sha256 != sourceRecord().sha256);
    ForwardingConfiguration configuration;
    QVERIFY(decodeForwardingConfiguration(restored.configurationJson, &configuration));
    QVERIFY(!configuration.destinations.first().enabled);
    QVERIFY(configuration.destinations.first().nodeId.isEmpty());
    QVERIFY(!configuration.mappings.first().enabled);
    QCOMPARE(configuration.destinations.first().udpSender->remoteAddress, QStringLiteral("127.0.0.1"));
    QCOMPARE(configuration.mappings.first().sourcePointId, QStringLiteral("point-1"));
}

void ForwardingPackageTest::cloneRewritesStableReferencesThenRequiresAssignment()
{
    ForwardingConfigurationRecord restored;
    QString error;
    QVERIFY2(ForwardingConfigurationPackageCodec::decode(ForwardingConfigurationPackageCodec::encode(sourceRecord()),
        ProjectPackageImportMode::Clone, cloneRewrites(), &restored, &error), qPrintable(error));
    QCOMPARE(restored.projectId, QStringLiteral("project-copy"));
    QCOMPARE(restored.revisionId, QStringLiteral("revision-copy"));
    QCOMPARE(restored.rowVersion, 1ULL);
    ForwardingConfiguration configuration;
    QVERIFY(decodeForwardingConfiguration(restored.configurationJson, &configuration));
    QCOMPARE(configuration.projectId, restored.projectId);
    QCOMPARE(configuration.destinations.first().destinationId, QStringLiteral("destination-copy"));
    QVERIFY(!configuration.destinations.first().enabled);
    QVERIFY(configuration.destinations.first().nodeId.isEmpty());
    QCOMPARE(configuration.mappings.first().mappingId, QStringLiteral("mapping-copy"));
    QCOMPARE(configuration.mappings.first().destinationId, QStringLiteral("destination-copy"));
    QCOMPARE(configuration.mappings.first().sourcePointId, QStringLiteral("point-copy"));
    QVERIFY(!configuration.mappings.first().enabled);
    QCOMPARE(configuration.mappings.first().udpAddress->key, QStringLiteral("breaker.position"));
}

void ForwardingPackageTest::rejectCorruptionAndIncompleteMappingsAtomically()
{
    const auto payload = ForwardingConfigurationPackageCodec::encode(sourceRecord());
    ForwardingConfigurationRecord restored = sourceRecord();
    const auto original = restored.configurationJson;
    QVERIFY(!ForwardingConfigurationPackageCodec::decode(payload, ProjectPackageImportMode::Clone, cloneRewrites(false), &restored));
    QCOMPARE(restored.configurationJson, original);
    const auto package = QJsonDocument::fromJson(payload).object();
    for (const auto &change : {QJsonObject{{"schemaVersion", 2}}, QJsonObject{{"rowVersion", "01"}}, QJsonObject{{"rowVersion", "0"}},
        QJsonObject{{"rowVersion", "18446744073709551616"}}, QJsonObject{{"unknown", true}},
        QJsonObject{{"contentSha256", QString(64, QLatin1Char('0'))}}}) {
        auto invalid = package;
        for (auto it = change.begin(); it != change.end(); ++it) invalid.insert(it.key(), it.value());
        QVERIFY(!ForwardingConfigurationPackageCodec::decode(encode(invalid), ProjectPackageImportMode::BackupRestore, {}, &restored));
        QCOMPARE(restored.configurationJson, original);
    }
    auto invalid = package;
    auto configuration = invalid.value("configuration").toObject();
    configuration["activeRevision"] = QStringLiteral("revision-1");
    invalid["configuration"] = configuration;
    QVERIFY(!ForwardingConfigurationPackageCodec::decode(encode(invalid), ProjectPackageImportMode::ProjectImport, {}, &restored));
}

void ForwardingPackageTest::operationBackupIsEvidenceOnly()
{
    ForwardingOperationRecord source{QStringLiteral("project-1"), QStringLiteral("revision-1"),
        QStringLiteral("operation-1"), QStringLiteral("user-1"), QByteArray(32, 'r'), QByteArray(32, 'c'),
        9007199254740993ULL, 9007199254740995ULL,
        QDateTime::fromString(QStringLiteral("2026-10-13T00:00:00.123Z"), Qt::ISODateWithMs)};
    const auto payload = ForwardingOperationPackageCodec::encode(source);
    QVERIFY(!payload.isEmpty());
    std::optional<ForwardingOperationRecord> restored;
    QVERIFY(ForwardingOperationPackageCodec::decode(payload, ProjectPackageImportMode::BackupRestore, &restored));
    QVERIFY(restored);
    QCOMPARE(restored->configurationRowVersion, source.configurationRowVersion);
    QCOMPARE(restored->revisionRowVersion, source.revisionRowVersion);
    QCOMPARE(restored->actorUserId, source.actorUserId);
    QCOMPARE(restored->requestSha256, source.requestSha256);
    QCOMPARE(restored->contentSha256, source.contentSha256);
    QCOMPARE(restored->createdAtUtc, source.createdAtUtc);
    for (auto mode : {ProjectPackageImportMode::ProjectImport, ProjectPackageImportMode::Clone}) {
        restored = source;
        QVERIFY(ForwardingOperationPackageCodec::decode(payload, mode, &restored));
        QVERIFY(!restored);
    }
    auto invalid = QJsonDocument::fromJson(payload).object();
    invalid["createdAt"] = QStringLiteral("2026-10-13T08:00:00.123+08:00");
    QVERIFY(!ForwardingOperationPackageCodec::decode(encode(invalid), ProjectPackageImportMode::BackupRestore, &restored));
    source.contentSha256 = QByteArray("short");
    QVERIFY(ForwardingOperationPackageCodec::encode(source).isEmpty());
}

void ForwardingPackageTest::participantDependenciesAndCoverage()
{
    const auto configuration = ForwardingConfigurationPackageCodec::descriptor();
    const auto operations = ForwardingOperationPackageCodec::descriptor();
    QCOMPARE(configuration.participantId, QStringLiteral("project.forwardingConfiguration"));
    QVERIFY(configuration.dependencies.contains(QStringLiteral("project.revisions")));
    QVERIFY(configuration.dependencies.contains(QStringLiteral("project.logicalPoints")));
    QVERIFY(configuration.dependencies.contains(QStringLiteral("project.channels")));
    QCOMPARE(configuration.coverage.size(), 2);
    auto missing = sourceRecord(); missing.rowVersion = 0;
    QVERIFY(ForwardingConfigurationPackageCodec::encode(missing).isEmpty());
    QVERIFY(ForwardingConfigurationPackageCodec::encode(sourceRecord(), PackageCoverage::SanitizedTemplate).isEmpty());
    QCOMPARE(operations.coverage, QVector<PackageCoverage>{PackageCoverage::FullBackup});
    QVERIFY(operations.dependencies.contains(configuration.participantId));
    QVERIFY(operations.dependencies.contains(QStringLiteral("identity.accounts")));
}

QTEST_GUILESS_MAIN(ForwardingPackageTest)
#include "test_forwarding_package.moc"
