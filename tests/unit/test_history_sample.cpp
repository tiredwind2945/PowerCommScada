#include "powercommscada/history/HistorySample.h"
#include "powercommscada/project/HistorySamplePackageCodec.h"
#include "powercommscada/project/PackageParticipantRegistry.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QTest>
#include <limits>

using namespace powercommscada;

namespace {
history::HistorySample sample()
{
    history::HistorySample result;
    result.identity = {QStringLiteral("project-1"), QStringLiteral("node-1"),
                       QStringLiteral("instance-1"), QStringLiteral("revision-1"),
                       QStringLiteral("stream-1")};
    result.sessionEpoch = 7;
    result.sequence = 9007199254740993ULL;
    result.point.pointId = QStringLiteral("point-1");
    result.point.bindingId = QStringLiteral("binding-1");
    result.point.channelId = QStringLiteral("channel-1");
    result.point.sourceGeneration = 9;
    result.point.value = quint64{9007199254740997ULL};
    result.point.quality.validity = realtime::Validity::Suspect;
    result.point.quality.freshness = realtime::Freshness::Fresh;
    result.point.quality.raw = realtime::RawQuality{QStringLiteral("iec104"), 0x41};
    result.point.sourceTime = realtime::SourceInstant{{123, 456000000},
        realtime::TimePrecision::Millisecond, false};
    result.point.receivedTime = {124, 789123456};
    return result;
}
}

class TestHistorySample : public QObject
{
    Q_OBJECT
private slots:
    void calculatedSourceRoundTripsWithoutAcquisitionIdentity();
    void rawSampleRoundTripsWithoutTypeTimeOrQualityLoss();
    void counterHistoryBackupPreservesSignedValueBcrAndMissingSourceTime();
    void rejectsInvalidAndTamperedSamples();
    void backupRoundTripsAndImportDropsState();
};

void TestHistorySample::calculatedSourceRoundTripsWithoutAcquisitionIdentity()
{
    const QJsonObject good{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}};
    QJsonObject input{{"schemaVersion",1},{"sourceKind","calculated"},{"projectId","project-1"},{"configRevision","revision-1"},{"pointId","calculated-1"},{"definitionSha256",QString(64,'a')},{"executionId","execution-1"},{"sequence","9007199254740993"},{"availability","current"},
        {"value",QJsonObject{{"kind","int64"},{"value","9223372036854775807"}}},{"quality",good},{"sourceTime",QJsonValue::Null},{"calculatedAt",QJsonObject{{"seconds","124"},{"nanos",789123456}}},{"dependencies",QJsonArray{"point-1"}},{"evidence",QJsonArray{}},{"errorCode",""}};
    history::HistorySample source,restored;QVERIFY(history::HistorySampleCodec::fromCalculated(input,&source));
    QVERIFY(source.identity.nodeId.isEmpty());QVERIFY(source.point.bindingId.isEmpty());QVERIFY(source.sessionEpoch==0);
    QByteArray bytes;QVERIFY(history::HistorySampleCodec::encode(source,&bytes));QVERIFY(bytes.startsWith("PCSHc001"));QVERIFY(history::HistorySampleCodec::decode(bytes,&restored));QCOMPARE(*restored.calculated,input);QCOMPARE(std::get<qint64>(restored.point.value),std::numeric_limits<qint64>::max());
    QVERIFY(project::HistorySamplePackageCodec::encode(source).isEmpty());const auto payload=project::HistorySamplePackageCodec::encodeCalculated(source);QVERIFY(!payload.isEmpty());
    std::optional<history::HistorySample> archived;QVERIFY(project::HistorySamplePackageCodec::decodeCalculated(payload,project::ProjectPackageImportMode::BackupRestore,&archived));QVERIFY(archived);QCOMPARE(*archived->calculated,input);
    QVERIFY(project::HistorySamplePackageCodec::decodeCalculated(payload,project::ProjectPackageImportMode::Clone,&archived));QVERIFY(!archived);
    source.identity.nodeId="fake-center";QVERIFY(!history::HistorySampleCodec::encode(source,&bytes));
    input["nodeId"]="fake-center";QVERIFY(!history::HistorySampleCodec::fromCalculated(input,&source));input.remove("nodeId");
    input["value"]=QJsonValue::Null;input["availability"]="unavailable";input["errorCode"]="CALCULATION_INPUT_MISSING";auto bad=good;bad["validity"]="bad";bad["freshness"]="unknown";input["quality"]=bad;
    QVERIFY(history::HistorySampleCodec::fromCalculated(input,&source));QVERIFY(history::HistorySampleCodec::encode(source,&bytes));QVERIFY(history::HistorySampleCodec::decode(bytes,&restored));QVERIFY((*restored.calculated)["value"].isNull());
    bytes[bytes.size()-2]^=1;QVERIFY(!history::HistorySampleCodec::decode(bytes,&restored));
}

void TestHistorySample::rawSampleRoundTripsWithoutTypeTimeOrQualityLoss()
{
    const auto source = sample();
    QByteArray bytes;
    QString error;
    QVERIFY2(history::HistorySampleCodec::encode(source, &bytes, &error), qPrintable(error));
    history::HistorySample restored;
    QVERIFY2(history::HistorySampleCodec::decode(bytes, &restored, &error), qPrintable(error));
    QCOMPARE(restored.identity.projectId, source.identity.projectId);
    QCOMPARE(restored.sessionEpoch, source.sessionEpoch);
    QCOMPARE(restored.sequence, source.sequence);
    QCOMPARE(std::get<quint64>(restored.point.value),
             std::get<quint64>(source.point.value));
    QCOMPARE(restored.point.quality.validity, realtime::Validity::Suspect);
    QCOMPARE(restored.point.quality.raw->bits, quint64{0x41});
    QCOMPARE(restored.point.sourceTime->instant.seconds, qint64{123});
    QCOMPARE(restored.point.sourceTime->instant.nanos, quint32{456000000});
    QVERIFY(!restored.point.sourceTime->trusted);
    QCOMPARE(restored.point.receivedTime.nanos, quint32{789123456});
}

void TestHistorySample::counterHistoryBackupPreservesSignedValueBcrAndMissingSourceTime()
{
    for (qint64 value : {qint64(-2147483648LL),qint64(16777217),qint64(2147483647)}) {
        for (int bits : {0,31,63,127,255}) {
            auto source=sample();source.point.value=value;
            source.point.quality={bits&128?realtime::Validity::Bad:realtime::Validity::Good,
                realtime::Freshness::Fresh,false,false,realtime::RawQuality{"iec104-bcr",quint64(bits)}};
            source.point.sourceTime.reset();
            const auto payload=project::HistorySamplePackageCodec::encode(source);QVERIFY(!payload.isEmpty());
            std::optional<history::HistorySample> restored;
            QVERIFY(project::HistorySamplePackageCodec::decode(payload,project::ProjectPackageImportMode::BackupRestore,&restored));
            QVERIFY(restored);QCOMPARE(std::get<qint64>(restored->point.value),value);
            QCOMPARE(restored->point.quality.raw->protocol,QString("iec104-bcr"));
            QCOMPARE(restored->point.quality.raw->bits,quint64(bits));
            QVERIFY(!restored->point.sourceTime);QCOMPARE(restored->point.receivedTime.nanos,source.point.receivedTime.nanos);
        }
    }
}

void TestHistorySample::rejectsInvalidAndTamperedSamples()
{
    auto source = sample();
    QByteArray bytes;
    source.point.receivedTime.nanos = 1000000000;
    QVERIFY(!history::HistorySampleCodec::encode(source, &bytes));
    source = sample();
    QVERIFY(history::HistorySampleCodec::encode(source, &bytes));
    bytes[bytes.size() / 2] = static_cast<char>(bytes.at(bytes.size() / 2) ^ 0x01);
    history::HistorySample restored;
    QVERIFY(!history::HistorySampleCodec::decode(bytes, &restored));
}

void TestHistorySample::backupRoundTripsAndImportDropsState()
{
    const QByteArray payload = project::HistorySamplePackageCodec::encode(sample());
    QVERIFY(!payload.isEmpty());
    std::optional<history::HistorySample> restored;
    QString error;
    QVERIFY2(project::HistorySamplePackageCodec::decode(payload,
        project::ProjectPackageImportMode::BackupRestore, &restored, &error),
        qPrintable(error));
    QVERIFY(restored.has_value());
    QCOMPARE(restored->sequence, sample().sequence);
    QJsonObject altered = QJsonDocument::fromJson(payload).object();
    altered.insert(QStringLiteral("pointId"), QStringLiteral("point-other"));
    QVERIFY(!project::HistorySamplePackageCodec::decode(
        QJsonDocument(altered).toJson(QJsonDocument::Compact),
        project::ProjectPackageImportMode::BackupRestore, &restored, &error));
    QVERIFY(project::HistorySamplePackageCodec::decode(payload,
        project::ProjectPackageImportMode::ProjectImport, &restored, &error));
    QVERIFY(!restored.has_value());
    QVERIFY(project::HistorySamplePackageCodec::decode(payload,
        project::ProjectPackageImportMode::Clone, &restored, &error));
    QVERIFY(!restored.has_value());
    QCOMPARE(project::HistorySamplePackageCodec::descriptor().participantId,
             QStringLiteral("history.samples"));
    project::PackageParticipantRegistry registry;
    QVERIFY(registry.add(project::ProjectPackageCodec::descriptor()));
    QVERIFY(registry.add(project::HistorySamplePackageCodec::descriptor()));
    QVector<project::PackageParticipantDescriptor> ordered;
    QVERIFY(registry.resolveOrder(project::PackageCoverage::FullBackup, &ordered));
    QCOMPARE(ordered.back().participantId, QStringLiteral("history.samples"));
    QVERIFY(registry.resolveOrder(project::PackageCoverage::FullProject, &ordered));
    QCOMPARE(ordered.size(), qsizetype{1});
}

QTEST_MAIN(TestHistorySample)
#include "test_history_sample.moc"
