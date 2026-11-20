#include "powercommscada/realtime/PointPartitionStore.h"
#include "powercommscada/realtime/PointPartitionCheckpointCodec.h"
#include "powercommscada/project/PointCheckpointPackageCodec.h"
#include <QTest>
#include <stdexcept>

using namespace powercommscada;
using namespace realtime;
namespace {
PointState sample(QString id, QString binding, QString channel, quint64 generation = 1) {
    PointState point;
    point.pointId = id; point.bindingId = binding; point.channelId = channel;
    point.sourceGeneration = generation; point.value = true;
    point.quality = {Validity::Good, Freshness::Fresh}; point.receivedTime = {100, 0};
    return point;
}
PointPartitionSnapshot initial() {
    PointPartitionSnapshot snapshot;
    snapshot.identity = {"project", "node", "instance", "revision", "stream"};
    snapshot.sessionEpoch = 1; snapshot.snapshotId = "snapshot"; snapshot.nextSequence = 10;
    const QVector<PowerComm::ForwardWire::PointCoverageBinding> bindings{
        {"healthy", "h", "channel-a", "iec104", "boolean", 1},
        {"missing", "m", "channel-a", "iec104", "boolean", 1},
        {"other", "o", "channel-b", "iec104", "boolean", 1},
        {"sibling", "m", "channel-a", "iec104", "boolean", 1}};
    snapshot.coverage = PointCoverageSnapshot{
        PowerComm::ForwardWire::pointCoverageCatalogDigest(u"project", u"revision", u"node", bindings), {}};
    for (const auto &binding : bindings) {
        const bool observed = binding.pointId == "healthy" || binding.pointId == "other";
        snapshot.coverage->entries.insert(binding.pointId, {binding,
            observed ? PointAvailability::Current : PointAvailability::MissingFirstValue, 10});
        if (observed) {
            snapshot.points.insert(binding.pointId, sample(binding.pointId, binding.bindingId, binding.channelId));
            snapshot.sourceGenerations.insert(binding.bindingId, 1);
        }
    }
    return snapshot;
}
PointEvidenceBatch batch(const PointPartitionStore &store, QVector<PointEvidenceChange> changes) {
    auto view = store.readView();
    return {view.identity(), view.sessionEpoch(), view.catalogDigest(), std::move(changes)};
}
}
class PointCoverageTest : public QObject {
    Q_OBJECT
private slots:
    void summaryCountsUsableInputsWithoutMaterializing() {
        PointPartitionStore store;QVERIFY(store.installSnapshot(initial()));QCOMPARE(store.readView().usablePointCount(),2);
        auto p=sample("healthy","h","channel-a");p.quality.validity=Validity::Bad;
        QVERIFY(store.applyEvidence(batch(store,{{10,PointEvidenceKind::Observation,"healthy",PointAvailability::Current,p}})));
        QCOMPARE(store.readView().usablePointCount(),1);QCOMPARE(store.metrics().materializations,quint64(0));
        QVERIFY(store.readView().evidence(u"healthy")->observation.has_value());store.markStale();QCOMPARE(store.readView().usablePointCount(),0);
    }
    void indexedScopesIncludeOnlyActualGenerationChanges() {
        PointPartitionStore store;QVERIFY(store.installSnapshot(initial()));
        const auto view=store.readView();
        const auto asSet=[](const QVector<QString> &ids){return QSet<QString>(ids.begin(),ids.end());};
        const PointEvidenceChange channel{10,PointEvidenceKind::ChannelUnavailable,"channel-a",PointAvailability::ChannelDisconnected,{}};
        QCOMPARE(asSet(view.affectedPoints(channel)),QSet<QString>({"healthy","missing","sibling"}));
        const PointEvidenceChange first{10,PointEvidenceKind::Baseline,"missing",PointAvailability::Current,sample("missing","m","channel-a")};
        QCOMPARE(asSet(view.affectedPoints(first)),QSet<QString>({"missing","sibling"}));
        QVERIFY(store.applyEvidence(batch(store,{first})));
        auto repeat=first;repeat.sequence=11;
        QCOMPARE(asSet(store.readView().affectedPoints(repeat)),QSet<QString>({"missing"}));
        repeat.observation->sourceGeneration=2;
        QCOMPARE(asSet(store.readView().affectedPoints(repeat)),QSet<QString>({"missing","sibling"}));
        const auto materialized=view.materializeSnapshot();
        QCOMPARE(asSet(PointPartitionView(materialized).affectedPoints(channel)),asSet(view.affectedPoints(channel)));
        QCOMPARE(store.metrics().materializations,quint64(1));
    }
    void admissionPrecedesAtomicRootCommit_data() {
        QTest::addColumn<int>("mode");QTest::newRow("accepted")<<0;QTest::newRow("rejected")<<1;
        QTest::newRow("throw")<<2;QTest::newRow("revoked")<<3;QTest::newRow("invalid-tail")<<4;
    }
    void admissionPrecedesAtomicRootCommit() {
        QFETCH(int,mode);PointPartitionStore store;QVERIFY(store.installSnapshot(initial()));
        auto input=batch(store,{{10,PointEvidenceKind::Baseline,"missing",PointAvailability::Current,sample("missing","m","channel-a")}});
        if(mode==4)input.changes.append({12,PointEvidenceKind::PointUnavailable,"healthy",PointAvailability::SourceUnavailable,{}});
        bool called=false,sawPreceding=false;
        const auto accepted=store.admitEvidence(input,[&](const auto &received,const auto &before){
            called=true;sawPreceding=received.changes.size()==input.changes.size()
                &&before.nextSequence()==10&&store.readView().nextSequence()==10
                &&!store.readView().point(u"missing")&&!before.point(u"missing");
            if(mode==2)throw std::runtime_error("injected");
            if(mode==3)store.markStale();
            return mode!=1;
        });
        QCOMPARE(accepted,mode==0);QCOMPARE(called,mode!=4);if(called)QVERIFY(sawPreceding);
        QCOMPARE(store.readView().nextSequence(),quint64(mode==0?11:10));
        QCOMPARE(store.readView().pointCount(),mode==0?3:2);
        QCOMPARE(store.readView().availability(),mode==3?PartitionAvailability::Stale:PartitionAvailability::Current);
    }
    void missingIsExplicitAndQualityIsIndependent() {
        PointPartitionStore store; auto snapshot = initial();
        snapshot.points["healthy"].quality.validity = Validity::Bad;
        QVERIFY(store.installSnapshot(snapshot));
        auto view = store.readView();
        QCOMPARE(view.pointCount(), 2); QCOMPARE(view.coveredPointCount(), 4);
        QVERIFY(view.evidence(u"missing")); QVERIFY(!view.evidence(u"missing")->observation);
        QVERIFY(!view.evidence(u"missing")->available()); QVERIFY(!view.point(u"missing"));
        QVERIFY(!view.evidence(u"unknown"));
        QVERIFY(view.evidence(u"healthy")->available());
        QCOMPARE(view.point(u"healthy")->quality.validity, Validity::Bad);
        QVERIFY(!view.asStale().evidence(u"healthy")->available());
        QVERIFY(view.evidence(u"healthy")->available());
        auto copy = view.materializeSnapshot();
        QCOMPARE(copy->points.size(), 2); QCOMPARE(copy->coverage->entries.size(), 4);
        QVERIFY(!copy->sourceGenerations.contains("m"));
    }
    void firstValueAndChannelRecoveryKeepHealthyEvidence() {
        PointPartitionStore store; QVERIFY(store.installSnapshot(initial()));
        auto old = store.readView();
        QVERIFY(store.applyEvidence(batch(store, {{10, PointEvidenceKind::Baseline, "missing",
            PointAvailability::Current, sample("missing", "m", "channel-a")}})));
        QVERIFY(!old.point(u"missing"));
        QCOMPARE(store.readView().snapshotId(), old.snapshotId());
        QCOMPARE(store.readView().sessionEpoch(), old.sessionEpoch());
        QCOMPARE(store.readView().evidence(u"healthy")->baselineSequence, 10);
        QVERIFY(store.applyEvidence(batch(store, {{11, PointEvidenceKind::ChannelUnavailable, "channel-a",
            PointAvailability::ChannelDisconnected, {}}})));
        const auto disconnected = store.readView();
        QVERIFY(!disconnected.evidence(u"healthy")->available());
        QVERIFY(disconnected.evidence(u"healthy")->observation);
        QCOMPARE(disconnected.evidence(u"healthy")->observation->quality.freshness, Freshness::Fresh);
        QCOMPARE(disconnected.evidence(u"sibling")->availability, PointAvailability::ChannelDisconnected);
        QVERIFY(!disconnected.evidence(u"sibling")->observation);
        QVERIFY(disconnected.evidence(u"other")->available());
        QVERIFY(!store.applyEvidence(batch(store, {{12, PointEvidenceKind::Observation, "healthy",
            PointAvailability::Current, sample("healthy", "h", "channel-a")}})));
        QCOMPARE(store.readView().nextSequence(), 12);
        QVERIFY(store.applyEvidence(batch(store, {{12, PointEvidenceKind::Baseline, "healthy",
            PointAvailability::Current, sample("healthy", "h", "channel-a", 2)}})));
        QCOMPARE(store.readView().evidence(u"healthy")->baselineSequence, 12);
        QCOMPARE(store.readView().evidence(u"other")->baselineSequence, 10);
        QVERIFY(!store.readView().point(u"missing"));
        QCOMPARE(store.metrics().lastCopiedPages, 1);
    }
    void generationAndInvalidBatchNeverPartiallyCommit() {
        PointPartitionStore store; QVERIFY(store.installSnapshot(initial()));
        QVERIFY(store.applyEvidence(batch(store, {
            {10, PointEvidenceKind::Baseline, "missing", PointAvailability::Current, sample("missing", "m", "channel-a")},
            {11, PointEvidenceKind::Baseline, "sibling", PointAvailability::Current, sample("sibling", "m", "channel-a")}})));
        QVERIFY(store.applyEvidence(batch(store, {{12, PointEvidenceKind::Baseline, "missing",
            PointAvailability::Current, sample("missing", "m", "channel-a", 2)}})));
        QCOMPARE(store.readView().evidence(u"sibling")->availability, PointAvailability::AwaitingBaseline);
        QCOMPARE(store.readView().evidence(u"sibling")->observation->sourceGeneration, 1);
        QVERIFY(!store.applyEvidence(batch(store, {
            {13, PointEvidenceKind::PointUnavailable, "healthy", PointAvailability::SourceUnavailable, {}},
            {14, PointEvidenceKind::Baseline, "sibling", PointAvailability::Current, sample("sibling", "m", "channel-a", 1)}})));
        QCOMPARE(store.readView().nextSequence(), 13);
        QVERIFY(store.readView().evidence(u"healthy")->available());
        auto wrong = batch(store, {{13, PointEvidenceKind::PointUnavailable, "missing", PointAvailability::SourceUnavailable, {}}});
        ++wrong.sessionEpoch; QVERIFY(!store.applyEvidence(wrong));
        --wrong.sessionEpoch; wrong.catalogDigest[0] ^= 1; QVERIFY(!store.applyEvidence(wrong));
        wrong.catalogDigest = store.readView().catalogDigest(); wrong.changes[0].sequence = 14;
        QVERIFY(!store.applyEvidence(wrong));
        PointPartitionBatch legacy{store.readView().identity(), 1, {{13, sample("healthy", "h", "channel-a")}}};
        QVERIFY(!store.applyUpdates(legacy));
        store.markStale(); QVERIFY(!store.readView().evidence(u"other")->available());
        QVERIFY(!store.applyEvidence(batch(store, {{13, PointEvidenceKind::Baseline, "sibling",
            PointAvailability::Current, sample("sibling", "m", "channel-a", 2)}})));
    }
    void coverageDigestAndCheckpointCannotInventValues() {
        auto snapshot = initial(); PointPartitionStore store;
        auto invalid = snapshot; invalid.coverage->entries.remove("missing");
        QVERIFY(!store.installSnapshot(invalid));
        invalid = snapshot; invalid.coverage->entries["missing"].availability = PointAvailability::Current;
        QVERIFY(!store.installSnapshot(invalid));
        invalid = snapshot; invalid.sourceGenerations.insert("m", 1); QVERIFY(!store.installSnapshot(invalid));
        QVERIFY(store.installSnapshot(snapshot));
        QVERIFY(store.applyEvidence(batch(store, {{10, PointEvidenceKind::ChannelUnavailable,
            "channel-a", PointAvailability::ChannelDisconnected, {}}})));
        QByteArray bytes; QString error;
        QVERIFY2(PointPartitionCheckpointCodec::encode(*store.readSnapshot(), &bytes, &error), qPrintable(error));
        QCOMPARE(bytes.left(8), QByteArray("PCSRv002"));
        PointPartitionSnapshot restored;
        QVERIFY2(PointPartitionCheckpointCodec::decode(bytes, &restored, &error), qPrintable(error));
        QCOMPARE(restored.availability, PartitionAvailability::Stale);
        QCOMPARE(restored.points.size(), 2); QCOMPARE(restored.coverage->entries.size(), 4);
        PointPartitionStore target; QVERIFY(target.restoreStale(restored));
        QCOMPARE(target.readView().sessionEpoch(), 0);
        QVERIFY(!target.readView().evidence(u"other")->available());
        QVERIFY(!target.readView().evidence(u"missing")->observation);
        PointCheckpoint checkpoint;
        QVERIFY(makePointCheckpoint(*store.readSnapshot(), &checkpoint));
        const auto package = project::PointCheckpointPackageCodec::encode(checkpoint);
        QVERIFY(!package.isEmpty()); std::optional<PointCheckpoint> decoded;
        QVERIFY(project::PointCheckpointPackageCodec::decode(package, project::ProjectPackageImportMode::BackupRestore, &decoded, &error));
        QVERIFY(decoded); QCOMPARE(decoded->encodedSnapshot, checkpoint.encodedSnapshot);
        snapshot.coverage.reset();
        QVERIFY(PointPartitionCheckpointCodec::encode(snapshot, &bytes));
        QCOMPARE(bytes.left(8), QByteArray("PCSRv001"));
        QVERIFY(PointPartitionCheckpointCodec::decode(bytes, &restored)); QVERIFY(!restored.coverage);
        bytes[bytes.size()-1] ^= 1; QVERIFY(!PointPartitionCheckpointCodec::decode(bytes, &restored));
    }
};
QTEST_GUILESS_MAIN(PointCoverageTest)
#include "test_point_coverage.moc"
