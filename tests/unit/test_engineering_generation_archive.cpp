#include "powercommscada/project/EngineeringGenerationArchive.h"
#include "powercommscada/project/PackageManifest.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>
using namespace powercommscada::project;

class EngineeringGenerationArchiveTest : public QObject {
    Q_OBJECT
private slots:
    void roundTripAndCoverage() {
        EngineeringGenerationOperation op{{"project", "revision", "operation", "actor", "session", QByteArray(64,'a'), QByteArray(32,'x')}};
        op.binding.expectedSetupRowVersion=11; op.binding.expectedRevisionRowVersion=33;
        const QList<EngineeringGenerationState> states{EngineeringGenerationState::Registered, EngineeringGenerationState::Committed,
            EngineeringGenerationState::Sealed, EngineeringGenerationState::Rejected, EngineeringGenerationState::EpochInvalidated};
        for (const auto state : states) {
            op.state=state; op.terminal={};
            if(state==EngineeringGenerationState::Committed) op.terminal={12,34,{}};
            if(state==EngineeringGenerationState::Rejected) op.terminal={0,0,"SOURCE_CHANGED"};
            QVERIFY(EngineeringGenerationArchiveCodec::encode(op,PackageCoverage::FullProject).isEmpty());
            QVERIFY(EngineeringGenerationArchiveCodec::encode(op,PackageCoverage::SanitizedTemplate).isEmpty());
            const auto raw=EngineeringGenerationArchiveCodec::encode(op,PackageCoverage::FullBackup); QVERIFY(!raw.isEmpty());
            std::optional<EngineeringGenerationArchive> archived;
            QVERIFY(EngineeringGenerationArchiveCodec::decode(raw,ProjectPackageImportMode::BackupRestore,&archived));
            QVERIFY(archived); QCOMPARE(archived->state,state); QCOMPARE(archived->binding.recoveryEpoch,op.binding.recoveryEpoch);
            QCOMPARE(archived->binding.requestSha256,op.binding.requestSha256); QCOMPARE(archived->terminal.setupRowVersion,op.terminal.setupRowVersion);
            QCOMPARE(archived->binding.expectedSetupRowVersion,quint64(11)); QCOMPARE(archived->binding.expectedRevisionRowVersion,quint64(33));
            QCOMPARE(archived->terminal.revisionRowVersion,op.terminal.revisionRowVersion); QCOMPARE(archived->terminal.rejectionCode,op.terminal.rejectionCode);
            QVERIFY(EngineeringGenerationArchiveCodec::decode(raw,ProjectPackageImportMode::Clone,&archived)); QVERIFY(!archived);
            QVERIFY(EngineeringGenerationArchiveCodec::decode(raw,ProjectPackageImportMode::ProjectImport,&archived)); QVERIFY(!archived);
        }
    }
    void malformedIsRejected() {
        EngineeringGenerationOperation op{{"project", "revision", "operation", "actor", "session", QByteArray(64,'a'), QByteArray(32,'x')}};
        op.binding.expectedSetupRowVersion=11; op.binding.expectedRevisionRowVersion=33;
        const auto raw=EngineeringGenerationArchiveCodec::encode(op,PackageCoverage::FullBackup); QVERIFY(!raw.isEmpty());
        const auto original=QJsonDocument::fromJson(raw).object();
        const QList<QPair<QString,QJsonValue>> changes{{"schemaVersion",2},{"unexpected",true},{"state","unknown"},
            {"recoveryEpoch","not base64"},{"requestSha256",QString(64,'A')},{"setupRowVersion","01"},
            {"setupRowVersion","1"},{"expectedRevisionRowVersion","0"},{"expectedSetupRowVersion","18446744073709551615"},
            {"rejectionCode","CODE"},{"sessionId",QString()}};
        for (const auto &change : changes) {
            auto object=original; object[change.first]=change.second;
            std::optional<EngineeringGenerationArchive> archived;
            QVERIFY(!EngineeringGenerationArchiveCodec::decode(QJsonDocument(object).toJson(QJsonDocument::Compact),ProjectPackageImportMode::BackupRestore,&archived));
        }
        auto object=original; object.remove("state"); std::optional<EngineeringGenerationArchive> archived;
        QVERIFY(!EngineeringGenerationArchiveCodec::decode(QJsonDocument(object).toJson(QJsonDocument::Compact),ProjectPackageImportMode::BackupRestore,&archived));
        QVERIFY(EngineeringGenerationArchiveCodec::decode(raw,ProjectPackageImportMode::BackupRestore,&archived)); QVERIFY(archived);
        QVERIFY(!EngineeringGenerationArchiveCodec::decode("bad",ProjectPackageImportMode::BackupRestore,&archived)); QVERIFY(!archived);
        QVERIFY(!EngineeringGenerationArchiveCodec::decode(raw,static_cast<ProjectPackageImportMode>(99),&archived));
        op.state=EngineeringGenerationState::Committed; op.terminal={12,34,{}};
        auto committed=QJsonDocument::fromJson(EngineeringGenerationArchiveCodec::encode(op,PackageCoverage::FullBackup)).object();
        committed["revisionRowVersion"]="35";
        QVERIFY(!EngineeringGenerationArchiveCodec::decode(QJsonDocument(committed).toJson(QJsonDocument::Compact),ProjectPackageImportMode::BackupRestore,&archived));
    }
    void snapshotEvidenceMustMatch() {
        EngineeringGenerationOperation op{{"project", "revision", "operation", "actor", "session", QByteArray(64,'a'), QByteArray(32,'x')}};
        op.binding.expectedSetupRowVersion=11; op.binding.expectedRevisionRowVersion=33;
        QVERIFY(EngineeringGenerationArchiveCodec::validateSnapshotEvidence(op,u"project",{}));
        QVERIFY(!EngineeringGenerationArchiveCodec::validateSnapshotEvidence(op,u"other-project",{}));
        EngineeringOperationRecord receipt{"project","revision","operation","actor","generate",QByteArray(64,'a'),12,34,QDateTime::currentDateTimeUtc()};
        QVERIFY(!EngineeringGenerationArchiveCodec::validateSnapshotEvidence(op,u"project",receipt));
        op.state=EngineeringGenerationState::Committed; op.terminal={12,34,{}};
        QVERIFY(!EngineeringGenerationArchiveCodec::validateSnapshotEvidence(op,u"project",{}));
        QVERIFY(EngineeringGenerationArchiveCodec::validateSnapshotEvidence(op,u"project",receipt));
        auto wrong=receipt; wrong.requestSha256=QByteArray(64,'b'); QVERIFY(!EngineeringGenerationArchiveCodec::validateSnapshotEvidence(op,u"project",wrong));
        wrong=receipt; wrong.action="save"; QVERIFY(!EngineeringGenerationArchiveCodec::validateSnapshotEvidence(op,u"project",wrong));
        wrong=receipt; wrong.revisionId="other-revision"; QVERIFY(!EngineeringGenerationArchiveCodec::validateSnapshotEvidence(op,u"project",wrong));
        wrong=receipt; wrong.setupRowVersion=13; QVERIFY(!EngineeringGenerationArchiveCodec::validateSnapshotEvidence(op,u"project",wrong));
        wrong=receipt; wrong.actorUserId="other-actor"; QVERIFY(!EngineeringGenerationArchiveCodec::validateSnapshotEvidence(op,u"project",wrong));
    }
    void candidateManifestCompatibility() {
        PackageParticipantRegistry registry; QVERIFY(registerProductionPackageParticipants(&registry));
        const auto candidate=EngineeringGenerationArchiveCodec::candidateDescriptor(); QVERIFY(registry.add(candidate));
        QVector<PackageParticipantDescriptor> ordered; QVERIFY(registry.resolveOrder(PackageCoverage::FullBackup,&ordered));
        const QByteArray row("{}\n"); const auto rowHash=QCryptographicHash::hash(row,QCryptographicHash::Sha256).toHex();
        const auto emptyHash=QCryptographicHash::hash(QByteArray{},QCryptographicHash::Sha256).toHex();
        PackageManifest m; m.packageId="package-001"; m.formatVersion=2; m.packageType=PackageCoverage::FullBackup;
        m.scope=PackageScope::Instance; m.producerVersion="0.1.0"; m.sourceDeploymentId="deployment-a"; m.sourceIdentityDomainId="identity-a";
        m.exportBoundaryUtc=QDateTime::fromString("2026-09-21T12:00:00.000Z",Qt::ISODateWithMs);
        m.security={true,"AES-256-GCM","package.key.v1"}; m.externalSecretRefs={"identity.password.pepper.v1"};
        m.projects={{"project-a","revision-a",1,{{"revision-a",1,rowHash}},rowHash}}; m.identitySnapshot={1,0,0,rowHash,rowHash};
        m.sourceSchemaVersion=58;
        for (const auto &d : productionPackageParticipantDescriptors()) {
            if (d.introducedSourceSchemaVersion>m.sourceSchemaVersion) continue;
            const quint64 count=d.participantId==u"project.metadata"||d.participantId==u"project.revisions"||d.participantId==u"identity.accounts" ? 1 : 0;
            const auto hash=count?rowHash:emptyHash;
            m.modules.append({d.participantId,productionPackageParticipantSchemaVersion(d,m.sourceSchemaVersion),true});
            m.entries.append({"records/"+d.participantId+".ndjson",d.participantId,count,count?quint64(row.size()):0,hash});
            m.watermarks.append({d.participantId,{},{},{},0,count,hash});
        }
        const auto oldReport=PackageManifestValidator::validate(m,registry); QVERIFY2(oldReport.isValid(),qPrintable(oldReport.errors.join(';')));
        m.sourceSchemaVersion=60; QVERIFY(!PackageManifestValidator::validate(m,registry).isValid());
        m.modules.append({candidate.participantId,1,true});
        m.entries.append({"records/"+candidate.participantId+".ndjson",candidate.participantId,0,0,emptyHash});
        m.watermarks.append({candidate.participantId,{},{},{},0,0,emptyHash});
        const auto newReport=PackageManifestValidator::validate(m,registry); QVERIFY2(newReport.isValid(),qPrintable(newReport.errors.join(';')));
        m.sourceSchemaVersion=58; QVERIFY(!PackageManifestValidator::validate(m,registry).isValid());
    }
};
QTEST_APPLESS_MAIN(EngineeringGenerationArchiveTest)
#include "test_engineering_generation_archive.moc"
