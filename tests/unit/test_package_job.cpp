#include "powercommscada/project/PackageJob.h"
#include "powercommscada/project/PackageJobPackageCodec.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>
#include <limits>

using namespace powercommscada::project;
namespace {
const auto Hash = QCryptographicHash::hash(QByteArray("encrypted-test-artifact"), QCryptographicHash::Sha256).toHex();
PackageJob uploaded() {
    PackageJob job;
    job.jobId = "job-1"; job.operationId = "operation-1"; job.actorId = "Actor-1";
    job.artifactId = "opaque-artifact-1"; job.artifactSha256 = Hash;
    job.rowVersion = 1; job.createdAtUtc = job.updatedAtUtc = QDateTime::currentDateTimeUtc();
    return job;
}
PackageJobTransition request(const PackageJob &job, PackageJobState next) {
    PackageJobTransition r;
    r.jobId = job.jobId; r.actorId = job.actorId; r.expectedRowVersion = job.rowVersion;
    r.expectedState = job.state; r.nextState = next; return r;
}
}
class TestPackageJob : public QObject {
    Q_OBJECT
private slots:
    void requiresOwnedOpaqueArtifacts();
    void transitionsRequireCasAndAuthenticatedEvidence();
    void evidenceCannotChangeAfterStaging();
    void terminalTasksAndOverflowCannotResume();
    void archiveRoundTripHasNoArtifactOrExecutionCapability();
    void archiveRejectsUnknownFieldsVersionsAndNoncanonicalCounters();
    void isolationIsDistinctFromActivationAndLegacyArchive();
};
void TestPackageJob::requiresOwnedOpaqueArtifacts() {
    PackageJobCreate r{"job-1", "operation-1", "Actor-1", {"opaque-1", "Actor-1", Hash}, {}};
    QVERIFY(validatePackageJobCreate(r));
    r.artifact.ownerActorId = "actor-1"; QVERIFY(!validatePackageJobCreate(r));
    r.artifact.ownerActorId = r.actorId;
    for (const auto &value : {QString("/tmp/input.pcspkg"), QString("../input"), QString("file:///key"), QString("artifact\n")}) {
        r.artifact.artifactId = value; QVERIFY(!validatePackageJobCreate(r));
    }
    r.artifact.artifactId = "opaque-1"; r.artifact.encryptedSha256 = Hash.toUpper();
    QVERIFY(!validatePackageJobCreate(r));
}
void TestPackageJob::transitionsRequireCasAndAuthenticatedEvidence() {
    const auto initial = uploaded(); PackageJob job; QString error;
    auto r = request(initial, PackageJobState::Validating);
    r.actorId = "actor-1"; QVERIFY(!applyPackageJobTransition(initial, r, &job, &error));
    r = request(initial, PackageJobState::Validating); r.expectedRowVersion = 2;
    QVERIFY(!applyPackageJobTransition(initial, r, &job));
    r = request(initial, PackageJobState::Staged); QVERIFY(!applyPackageJobTransition(initial, r, &job));
    r = request(initial, PackageJobState::Validating); QVERIFY(applyPackageJobTransition(initial, r, &job));
    QCOMPARE(job.rowVersion, quint64(2)); QCOMPARE(initial.state, PackageJobState::Uploaded);
    auto staged = request(job, PackageJobState::Staged); PackageJob next;
    QVERIFY(!applyPackageJobTransition(job, staged, &next));
    staged.sourceIdentityDomainId = "source-domain"; staged.manifestSha256 = Hash;
    staged.validationReportSha256 = Hash; staged.stagingReportSha256 = Hash;
    QVERIFY(applyPackageJobTransition(job, staged, &next)); QCOMPARE(next.state, PackageJobState::Staged);
    QCOMPARE(next.rowVersion, quint64(3));
    r = request(next, PackageJobState::Committing); QVERIFY(applyPackageJobTransition(next, r, &job));
    r = request(job, PackageJobState::PendingActivation); QVERIFY(applyPackageJobTransition(job, r, &next));
    QCOMPARE(next.state, PackageJobState::PendingActivation);
    // Recording this lifecycle marker does not import a project or authorize it.
    r = request(next, PackageJobState::Committing); QVERIFY(!applyPackageJobTransition(next, r, &job));
}
void TestPackageJob::evidenceCannotChangeAfterStaging() {
    auto job = uploaded(); job.state = PackageJobState::Staged;
    job.sourceIdentityDomainId = "source-domain";
    job.manifestSha256 = job.validationReportSha256 = job.stagingReportSha256 = Hash;
    QVERIFY(validatePackageJob(job));
    auto r = request(job, PackageJobState::Committing); PackageJob next; QString error;
    r.sourceIdentityDomainId = "other-domain";
    QVERIFY(!applyPackageJobTransition(job, r, &next, &error)); QCOMPARE(error, QString("PACKAGE_JOB_EVIDENCE_IMMUTABLE"));
    r = request(job, PackageJobState::Committing); r.manifestSha256 = QByteArray(64, 'a');
    QVERIFY(!applyPackageJobTransition(job, r, &next));
    r = request(job, PackageJobState::Committing); r.stagingReportSha256 = QByteArray(64, 'b');
    QVERIFY(!applyPackageJobTransition(job, r, &next));
    r = request(job, PackageJobState::Committing); r.manifestSha256 = Hash;
    QVERIFY(applyPackageJobTransition(job, r, &next));
}
void TestPackageJob::terminalTasksAndOverflowCannotResume() {
    for (auto state : {PackageJobState::PendingActivation, PackageJobState::Rejected,
             PackageJobState::Cancelled, PackageJobState::Interrupted})
        QVERIFY(!canTransitionPackageJob(state, PackageJobState::Validating));
    auto job = uploaded(); job.rowVersion = std::numeric_limits<quint64>::max() - 1;
    auto r = request(job, PackageJobState::Validating); PackageJob next;
    QVERIFY(applyPackageJobTransition(job, r, &next)); QCOMPARE(next.rowVersion, std::numeric_limits<quint64>::max());
    r = request(next, PackageJobState::Rejected); r.rejectionCode = "INVALID_PACKAGE";
    QVERIFY(!applyPackageJobTransition(next, r, &job));
    job = uploaded(); job.state = PackageJobState::Validating;
    r = request(job, PackageJobState::Rejected); QVERIFY(!applyPackageJobTransition(job, r, &next));
    r.rejectionCode = "INVALID_PACKAGE"; QVERIFY(applyPackageJobTransition(job, r, &next));
}
void TestPackageJob::archiveRoundTripHasNoArtifactOrExecutionCapability() {
    auto job = uploaded(); job.state = PackageJobState::Interrupted;
    job.rowVersion = 9007199254740993ULL;
    const auto bytes = PackageJobPackageCodec::encode(job); QVERIFY(!bytes.isEmpty());
    const auto object = QJsonDocument::fromJson(bytes).object();
    QVERIFY(object.value("archived").toBool()); QVERIFY(!object.contains("artifactId"));
    QVERIFY(!object.contains("key")); QVERIFY(!object.contains("path")); QVERIFY(!bytes.contains(job.artifactId.toUtf8()));
    std::optional<PackageJobArchive> archive;
    QVERIFY(PackageJobPackageCodec::decode(bytes, ProjectPackageImportMode::BackupRestore, &archive));
    QVERIFY(archive); QCOMPARE(archive->originalState, PackageJobState::Interrupted);
    QCOMPARE(archive->rowVersion, job.rowVersion); QCOMPARE(PackageJobPackageCodec::encode(*archive), bytes);
    QVERIFY(PackageJobPackageCodec::decode(bytes, ProjectPackageImportMode::ProjectImport, &archive)); QVERIFY(!archive);
    QVERIFY(PackageJobPackageCodec::decode(bytes, ProjectPackageImportMode::Clone, &archive)); QVERIFY(!archive);
}
void TestPackageJob::archiveRejectsUnknownFieldsVersionsAndNoncanonicalCounters() {
    const auto object = QJsonDocument::fromJson(PackageJobPackageCodec::encode(uploaded())).object();
    const auto reject = [](const QJsonObject &wire) {
        std::optional<PackageJobArchive> archive;
        return !PackageJobPackageCodec::decode(QJsonDocument(wire).toJson(QJsonDocument::Compact), ProjectPackageImportMode::BackupRestore, &archive);
    };
    for (const auto &key : {"artifactId", "filename", "path", "key", "executionAuthorized"}) {
        auto wire = object; wire.insert(key, "untrusted"); QVERIFY(reject(wire));
    }
    auto wire = object; wire.insert("schemaVersion", 3); QVERIFY(reject(wire));
    wire = object; wire.insert("archived", false); QVERIFY(reject(wire));
    for (const auto &value : {"0", "01", "1\n", "18446744073709551616"}) {
        wire = object; wire.insert("rowVersion", value); QVERIFY(reject(wire));
    }
    wire = object; wire.insert("jobId", "job-1\n"); QVERIFY(reject(wire));
    wire = object; wire.insert("rowVersion", 1); QVERIFY(reject(wire));
    wire = object; wire.insert("artifactSha256", QString(64, QChar(0x100))); QVERIFY(reject(wire));
}
void TestPackageJob::isolationIsDistinctFromActivationAndLegacyArchive() {
    auto job = uploaded(); job.state = PackageJobState::Staged;
    job.sourceIdentityDomainId = "source-domain";
    job.manifestSha256 = job.validationReportSha256 = job.stagingReportSha256 = Hash;
    PackageJob writing, isolated;
    QVERIFY(applyPackageJobTransition(job, request(job, PackageJobState::Isolating), &writing));
    QVERIFY(applyPackageJobTransition(writing, request(writing, PackageJobState::Isolated), &isolated));
    QVERIFY(!canTransitionPackageJob(isolated.state, PackageJobState::Committing));
    QVERIFY(!canTransitionPackageJob(isolated.state, PackageJobState::PendingActivation));
    QVERIFY(canTransitionPackageJob(isolated.state, PackageJobState::Cancelled));
    auto wire = QJsonDocument::fromJson(PackageJobPackageCodec::encode(isolated)).object();
    QCOMPARE(wire.value("schemaVersion").toInt(), 2);
    std::optional<PackageJobArchive> archive;
    QVERIFY(PackageJobPackageCodec::decode(QJsonDocument(wire).toJson(QJsonDocument::Compact),
        ProjectPackageImportMode::BackupRestore, &archive));
    QVERIFY(archive); QCOMPARE(archive->originalState, PackageJobState::Isolated);
    wire.insert("schemaVersion", 1);
    QVERIFY(!PackageJobPackageCodec::decode(QJsonDocument(wire).toJson(QJsonDocument::Compact),
        ProjectPackageImportMode::BackupRestore, &archive));
    wire.insert("originalState", "staged");
    QVERIFY(PackageJobPackageCodec::decode(QJsonDocument(wire).toJson(QJsonDocument::Compact),
        ProjectPackageImportMode::BackupRestore, &archive));
    QVERIFY(archive); QCOMPARE(archive->originalState, PackageJobState::Staged);
}
QTEST_GUILESS_MAIN(TestPackageJob)
#include "test_package_job.moc"
