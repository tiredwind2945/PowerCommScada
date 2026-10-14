#include "powercommscada/project/EventInputStreamPackageCodec.h"
#include "powercommscada/project/EventInputPackageCodec.h"
#include "powercommscada/project/ProjectRevisionPackageCodec.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

#include <limits>

using namespace powercommscada;

namespace {
event::EventInputStreamCheckpoint row(quint64 nextSequence = 9007199254740993ULL)
{
    return {QStringLiteral("project-1"), QStringLiteral("node-original"),
        QStringLiteral("stream-original"), nextSequence,
        QStringLiteral("e8c71bc5-831e-4728-86aa-bcb3b2abb759")};
}
QByteArray bytes(const QJsonObject &object)
{
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}
} // namespace

class EventInputStreamPackageTest final : public QObject
{
    Q_OBJECT
private slots:
    void backupCoverageRequiresInputsAndRevisions();
    void preservesAllColumnsAndUnsignedBoundaries();
    void rejectsMalformedIdentityVersionAndSequenceAtomically();
    void rewritesProjectButRetainsOriginalHistoricalSource();
    void projectImportAndCloneDiscardOnlyValidatedWatermarks();
};

void EventInputStreamPackageTest::backupCoverageRequiresInputsAndRevisions()
{
    const auto descriptor = project::EventInputStreamPackageCodec::descriptor();
    QCOMPARE(descriptor.participantId, QStringLiteral("event.inputStreamCheckpoints"));
    QCOMPARE(descriptor.moduleId, QStringLiteral("event"));
    QCOMPARE(descriptor.schemaVersion, quint32(1));
    QCOMPARE(descriptor.coverage, QVector<project::PackageCoverage>{project::PackageCoverage::FullBackup});
    QCOMPARE(descriptor.dependencies,
        QStringList({QStringLiteral("event.inputs"), QStringLiteral("project.revisions")}));
    project::PackageParticipantRegistry registry;
    QVERIFY(registry.add(descriptor));
    QVector<project::PackageParticipantDescriptor> order;
    QVERIFY(!registry.resolveOrder(project::PackageCoverage::FullBackup, &order));
    QVERIFY(registry.add(project::ProjectPackageCodec::descriptor()));
    QVERIFY(registry.add(project::EventInputPackageCodec::descriptor()));
    QVERIFY(!registry.resolveOrder(project::PackageCoverage::FullBackup, &order));
    QVERIFY(registry.add(project::ProjectRevisionPackageCodec::descriptor()));
    QVERIFY(registry.resolveOrder(project::PackageCoverage::FullBackup, &order));
    QCOMPARE(order.last().participantId, descriptor.participantId);
}

void EventInputStreamPackageTest::preservesAllColumnsAndUnsignedBoundaries()
{
    for (const quint64 next : {quint64(1), quint64(9007199254740993ULL),
                               std::numeric_limits<quint64>::max()}) {
        const auto source = row(next);
        const auto encoded = project::EventInputStreamPackageCodec::encode(source);
        QVERIFY(!encoded.isEmpty());
        QCOMPARE(QJsonDocument::fromJson(encoded).object().value("nextSequence").toString(),
                 QString::number(next));
        std::optional<event::EventInputStreamCheckpoint> restored;
        QString error = QStringLiteral("old error");
        QVERIFY2(project::EventInputStreamPackageCodec::decode(encoded,
            project::ProjectPackageImportMode::BackupRestore, &restored, &error), qPrintable(error));
        QVERIFY(restored);
        QVERIFY(error.isEmpty());
        QCOMPARE(restored->projectId, source.projectId);
        QCOMPARE(restored->nodeId, source.nodeId);
        QCOMPARE(restored->streamId, source.streamId);
        QCOMPARE(restored->nextSequence, source.nextSequence);
        QCOMPARE(restored->checkpointId, source.checkpointId);
        QCOMPARE(project::EventInputStreamPackageCodec::encode(*restored), encoded);
    }
}

void EventInputStreamPackageTest::rejectsMalformedIdentityVersionAndSequenceAtomically()
{
    const auto encoded = project::EventInputStreamPackageCodec::encode(row());
    const auto original = QJsonDocument::fromJson(encoded).object();
    std::optional<event::EventInputStreamCheckpoint> result = row(5);
    const auto before = project::EventInputStreamPackageCodec::encode(*result);
    const auto reject = [&](const QByteArray &payload) {
        QString error;
        QVERIFY(!project::EventInputStreamPackageCodec::decode(payload,
            project::ProjectPackageImportMode::BackupRestore, &result, &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(result);
        QCOMPARE(project::EventInputStreamPackageCodec::encode(*result), before);
    };
    for (const auto &value : {QJsonValue("0"), QJsonValue("01"), QJsonValue("+1"),
                              QJsonValue("-1"), QJsonValue("1 "), QJsonValue("1\n"),
                              QJsonValue("18446744073709551616"), QJsonValue(1), QJsonValue()}) {
        auto corrupt = original;
        corrupt["nextSequence"] = value;
        reject(bytes(corrupt));
    }
    for (const auto &field : {"projectId", "nodeId", "streamId", "checkpointId"}) {
        for (const QString &value : {QString(), QStringLiteral("bad id"),
             QStringLiteral("id\n"), QString(65, 'a'), QStringLiteral("中文")}) {
            auto corrupt = original;
            corrupt[field] = value;
            reject(bytes(corrupt));
        }
        auto missing = original;
        missing.remove(field);
        reject(bytes(missing));
    }
    for (const auto &version : {QJsonValue(2), QJsonValue(1.5), QJsonValue("1")}) {
        auto corrupt = original;
        corrupt["schemaVersion"] = version;
        reject(bytes(corrupt));
    }
    for (const auto &extra : {"configRevision", "sourceGeneration", "retainedStart",
                             "sessionEpoch", "instanceId", "trustedRealtime"}) {
        auto corrupt = original;
        corrupt[extra] = "forged";
        reject(bytes(corrupt));
    }
    auto wrongType = original;
    wrongType["recordType"] = "eventInputPage";
    reject(bytes(wrongType));
    reject("{");
    reject("[]");
    reject({});
    reject(QByteArray(project::EventInputStreamPackageCodec::MaximumRecordBytes + 1, ' '));
    QVERIFY(!project::EventInputStreamPackageCodec::decode(encoded,
        project::ProjectPackageImportMode::BackupRestore, nullptr));
    QVERIFY(!project::EventInputStreamPackageCodec::decode(encoded,
        static_cast<project::ProjectPackageImportMode>(-1), &result));
    QCOMPARE(project::EventInputStreamPackageCodec::encode(*result), before);
    auto invalid = row(0);
    QVERIFY(project::EventInputStreamPackageCodec::encode(invalid).isEmpty());
    invalid = row(); invalid.nodeId = "bad node";
    QVERIFY(project::EventInputStreamPackageCodec::encode(invalid).isEmpty());
}

void EventInputStreamPackageTest::rewritesProjectButRetainsOriginalHistoricalSource()
{
    project::ReferenceRewriteMap rewrites;
    QVERIFY(rewrites.add(u"project", u"project-1", u"project-archive"));
    QVERIFY(rewrites.add(u"forwardNode", u"node-original", u"node-new"));
    QVERIFY(rewrites.add(u"eventStream", u"stream-original", u"stream-new"));
    std::optional<event::EventInputStreamCheckpoint> restored;
    QVERIFY(project::EventInputStreamPackageCodec::decode(
        project::EventInputStreamPackageCodec::encode(row()),
        project::ProjectPackageImportMode::BackupRestore, rewrites, &restored));
    QVERIFY(restored);
    QCOMPARE(restored->projectId, QStringLiteral("project-archive"));
    QCOMPARE(restored->nodeId, row().nodeId);
    QCOMPARE(restored->streamId, row().streamId);
    QCOMPARE(restored->checkpointId, row().checkpointId);
    QCOMPARE(restored->nextSequence, row().nextSequence);
    const auto original = project::EventInputStreamPackageCodec::encode(*restored);
    project::ReferenceRewriteMap invalid;
    QVERIFY(invalid.add(u"project", u"project-1", u"invalid project"));
    QVERIFY(!project::EventInputStreamPackageCodec::decode(
        project::EventInputStreamPackageCodec::encode(row()),
        project::ProjectPackageImportMode::BackupRestore, invalid, &restored));
    QCOMPARE(project::EventInputStreamPackageCodec::encode(*restored), original);
}

void EventInputStreamPackageTest::projectImportAndCloneDiscardOnlyValidatedWatermarks()
{
    const auto encoded = project::EventInputStreamPackageCodec::encode(row());
    for (const auto mode : {project::ProjectPackageImportMode::ProjectImport,
                           project::ProjectPackageImportMode::Clone}) {
        std::optional<event::EventInputStreamCheckpoint> result = row();
        auto bad = QJsonDocument::fromJson(encoded).object();
        bad["nextSequence"] = "0";
        QVERIFY(!project::EventInputStreamPackageCodec::decode(bytes(bad), mode, &result));
        QVERIFY(result);
        QVERIFY(project::EventInputStreamPackageCodec::decode(encoded, mode, &result));
        QVERIFY(!result);
    }
}

QTEST_GUILESS_MAIN(EventInputStreamPackageTest)
#include "test_event_input_stream_package.moc"
