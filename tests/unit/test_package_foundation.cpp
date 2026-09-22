#include "powercommscada/project/PackageParticipantRegistry.h"
#include "powercommscada/project/PackageImportWorkflow.h"
#include "powercommscada/project/PackageManifest.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/project/ReferenceRewriteMap.h"

#include <QTest>
#include <QCryptographicHash>

#include <utility>

using powercommscada::project::PackageCoverage;
using powercommscada::project::PackageParticipantDescriptor;
using powercommscada::project::PackageParticipantRegistry;
using powercommscada::project::PackageEntry;
using powercommscada::project::PackageImportState;
using powercommscada::project::PackageImportWorkflow;
using powercommscada::project::PackageLimits;
using powercommscada::project::PackageManifest;
using powercommscada::project::PackageManifestCodec;
using powercommscada::project::PackageManifestValidator;
using powercommscada::project::PackageModuleRequirement;
using powercommscada::project::PackageValidationReport;
using powercommscada::project::ReferenceRewriteMap;
using powercommscada::project::Project;
using powercommscada::project::ProjectPackageCodec;
using powercommscada::project::ProjectPackageImportMode;
using powercommscada::project::ProjectStatus;

namespace {

PackageParticipantDescriptor participant(QString id, QStringList dependencies = {})
{
    return PackageParticipantDescriptor{
        id,
        id,
        1,
        std::move(dependencies),
        {PackageCoverage::FullProject, PackageCoverage::FullBackup},
    };
}

PackageManifest validManifest(const QByteArray &content)
{
    PackageManifest manifest;
    manifest.packageId = QStringLiteral("package-001");
    manifest.packageType = PackageCoverage::FullProject;
    manifest.producerVersion = QStringLiteral("0.1.0");
    manifest.sourceDeploymentId = QStringLiteral("deployment-a");
    manifest.sourceIdentityDomainId = QStringLiteral("identity-a");
    manifest.projectId = QStringLiteral("project-a");
    manifest.projectRevisionId = QStringLiteral("revision-a");
    manifest.authzVersion = QStringLiteral("17");
    manifest.exportBoundaryUtc = QDateTime::fromString(
        QStringLiteral("2026-09-21T12:00:00.000Z"), Qt::ISODateWithMs);
    manifest.modules.push_back(PackageModuleRequirement{
        QStringLiteral("project.metadata"), 1, true});
    manifest.entries.push_back(PackageEntry{
        QStringLiteral("project/projects.ndjson"),
        QStringLiteral("project.metadata"),
        1,
        static_cast<quint64>(content.size()),
        QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex(),
    });
    return manifest;
}

}  // namespace

class TestPackageFoundation : public QObject
{
    Q_OBJECT

private slots:
    void ordersParticipantsByDependency();
    void rejectsDuplicateMissingAndCyclicParticipants();
    void requiresDependenciesToCoverSelectedPackageType();
    void rewritesStableIdsWithoutUsingNames();
    void rejectsAmbiguousReferenceMappings();
    void projectPackageBackupRoundTripsExactly();
    void projectPackageImportAndCloneNeverActivate();
    void manifestRoundTripsAndVerifiesContent();
    void manifestRejectsUnsafePathsQuotasAndRequiredModules();
    void importWorkflowRequiresExplicitOptionalConfirmationAndNeverActivates();
};

void TestPackageFoundation::ordersParticipantsByDependency()
{
    PackageParticipantRegistry registry;
    QVERIFY(registry.add(participant(QStringLiteral("screens"), {QStringLiteral("project")})));
    QVERIFY(registry.add(participant(QStringLiteral("project"))));
    QVERIFY(registry.add(participant(QStringLiteral("identity"))));

    QVector<PackageParticipantDescriptor> ordered;
    QString error;
    QVERIFY2(registry.resolveOrder(PackageCoverage::FullProject, &ordered, &error),
             qPrintable(error));
    QCOMPARE(ordered.size(), 3);

    QStringList ids;
    for (const auto &item : ordered)
        ids.push_back(item.participantId);
    QVERIFY(ids.indexOf(QStringLiteral("project")) < ids.indexOf(QStringLiteral("screens")));
}

void TestPackageFoundation::rejectsDuplicateMissingAndCyclicParticipants()
{
    PackageParticipantRegistry duplicate;
    QString error;
    QVERIFY(duplicate.add(participant(QStringLiteral("project"))));
    QVERIFY(!duplicate.add(participant(QStringLiteral("project")), &error));
    QVERIFY(error.contains(QStringLiteral("重复")));

    PackageParticipantRegistry missing;
    QVERIFY(missing.add(participant(QStringLiteral("screens"), {QStringLiteral("project")})));
    QVector<PackageParticipantDescriptor> ordered;
    QVERIFY(!missing.resolveOrder(PackageCoverage::FullProject, &ordered, &error));
    QVERIFY(error.contains(QStringLiteral("缺少")));

    PackageParticipantRegistry cyclic;
    QVERIFY(cyclic.add(participant(QStringLiteral("a"), {QStringLiteral("b")})));
    QVERIFY(cyclic.add(participant(QStringLiteral("b"), {QStringLiteral("a")})));
    QVERIFY(!cyclic.resolveOrder(PackageCoverage::FullProject, &ordered, &error));
    QVERIFY(error.contains(QStringLiteral("循环")));
}

void TestPackageFoundation::requiresDependenciesToCoverSelectedPackageType()
{
    PackageParticipantDescriptor projectOnly = participant(QStringLiteral("project"));
    projectOnly.coverage = {PackageCoverage::FullProject};

    PackageParticipantDescriptor runtime = participant(QStringLiteral("runtime"),
                                                       {QStringLiteral("project")});
    runtime.coverage = {PackageCoverage::FullBackup};

    PackageParticipantRegistry registry;
    QVERIFY(registry.add(std::move(projectOnly)));
    QVERIFY(registry.add(std::move(runtime)));

    QVector<PackageParticipantDescriptor> ordered;
    QString error;
    QVERIFY(!registry.resolveOrder(PackageCoverage::FullBackup, &ordered, &error));
    QVERIFY(error.contains(QStringLiteral("当前包类型")));
}

void TestPackageFoundation::rewritesStableIdsWithoutUsingNames()
{
    ReferenceRewriteMap rewrites;
    QString error;
    QVERIFY2(rewrites.add(QStringLiteral("point"), QStringLiteral("point-source-1"),
                          QStringLiteral("point-target-9"), &error),
             qPrintable(error));
    QVERIFY(rewrites.contains(QStringLiteral("point"), QStringLiteral("point-source-1")));
    QCOMPARE(rewrites.rewrite(QStringLiteral("point"), QStringLiteral("point-source-1")),
             QStringLiteral("point-target-9"));
    QCOMPARE(rewrites.size(), qsizetype{1});
    QVERIFY(!rewrites.contains(QStringLiteral("equipment"),
                               QStringLiteral("point-source-1")));
}

void TestPackageFoundation::rejectsAmbiguousReferenceMappings()
{
    ReferenceRewriteMap rewrites;
    QString error;
    QVERIFY(rewrites.add(QStringLiteral("point"), QStringLiteral("source-a"),
                         QStringLiteral("target-a")));
    QVERIFY(!rewrites.add(QStringLiteral("point"), QStringLiteral("source-a"),
                          QStringLiteral("target-b"), &error));
    QVERIFY(error.contains(QStringLiteral("重复")));
    QVERIFY(!rewrites.add(QStringLiteral("point"), QStringLiteral("source-b"),
                          QStringLiteral("target-a"), &error));
    QVERIFY(error.contains(QStringLiteral("同一目标")));

    // 不同对象类型可使用相同字符串 ID，不会被误合并。
    QVERIFY(rewrites.add(QStringLiteral("equipment"), QStringLiteral("source-b"),
                         QStringLiteral("target-a")));
    const QString reservedType =
        QStringLiteral("point") + QChar(0x001f) + QStringLiteral("extra");
    QVERIFY(!rewrites.add(reservedType, QStringLiteral("source-c"),
                          QStringLiteral("target-c"), &error));
    QVERIFY(error.contains(QStringLiteral("保留")));
}

void TestPackageFoundation::projectPackageBackupRoundTripsExactly()
{
    const QDateTime now = QDateTime::fromString(
        QStringLiteral("2026-09-21T10:20:30.123Z"), Qt::ISODateWithMs);
    const Project source{
        QStringLiteral("project-a"),
        QStringLiteral("中文工程 A"),
        ProjectStatus::Active,
        QStringLiteral("revision-7"),
        9,
        now,
        now.addSecs(60),
    };

    Project restored;
    QString error;
    QVERIFY2(ProjectPackageCodec::decode(
                 ProjectPackageCodec::encode(source),
                 ProjectPackageImportMode::BackupRestore, {}, &restored, &error),
             qPrintable(error));
    QVERIFY(restored == source);

    const auto descriptor = ProjectPackageCodec::descriptor();
    QCOMPARE(descriptor.participantId, QStringLiteral("project.metadata"));
    QVERIFY(descriptor.coverage.contains(PackageCoverage::FullProject));
    QVERIFY(descriptor.coverage.contains(PackageCoverage::FullBackup));
    QVERIFY(descriptor.coverage.contains(PackageCoverage::SanitizedTemplate));
    PackageParticipantRegistry registry;
    QVERIFY(registry.add(descriptor));
}

void TestPackageFoundation::projectPackageImportAndCloneNeverActivate()
{
    const QDateTime now = QDateTime::currentDateTimeUtc();
    const Project source{
        QStringLiteral("project-source"),
        QStringLiteral("Imported project"),
        ProjectStatus::Active,
        QStringLiteral("revision-source"),
        12,
        now,
        now,
    };
    const QByteArray payload = ProjectPackageCodec::encode(source);

    Project imported;
    QString error;
    QVERIFY2(ProjectPackageCodec::decode(payload,
                                         ProjectPackageImportMode::ProjectImport, {},
                                         &imported, &error),
             qPrintable(error));
    QCOMPARE(imported.projectId, source.projectId);
    QCOMPARE(imported.status, ProjectStatus::PendingActivation);
    QVERIFY(imported.activeRevisionId.isEmpty());
    QCOMPARE(imported.rowVersion, quint64{1});

    ReferenceRewriteMap rewrites;
    QVERIFY(rewrites.add(QStringLiteral("project"), source.projectId,
                         QStringLiteral("project-clone")));
    QVERIFY(rewrites.add(QStringLiteral("projectRevision"), source.activeRevisionId,
                         QStringLiteral("revision-clone")));
    Project cloned;
    QVERIFY2(ProjectPackageCodec::decode(payload, ProjectPackageImportMode::Clone,
                                         rewrites, &cloned, &error),
             qPrintable(error));
    QCOMPARE(cloned.projectId, QStringLiteral("project-clone"));
    QCOMPARE(cloned.status, ProjectStatus::PendingActivation);
    QVERIFY(cloned.activeRevisionId.isEmpty());

    ReferenceRewriteMap missingRevision;
    QVERIFY(missingRevision.add(QStringLiteral("project"), source.projectId,
                                QStringLiteral("project-clone-2")));
    QVERIFY(!ProjectPackageCodec::decode(payload, ProjectPackageImportMode::Clone,
                                         missingRevision, &cloned, &error));
    QVERIFY(error.contains(QStringLiteral("修订")));
}

void TestPackageFoundation::manifestRoundTripsAndVerifiesContent()
{
    const QByteArray content = QByteArrayLiteral("{\"projectId\":\"project-a\"}\n");
    const PackageManifest source = validManifest(content);
    const QByteArray json = PackageManifestCodec::encode(source);

    PackageManifest decoded;
    QString error;
    QVERIFY2(PackageManifestCodec::decode(json, {}, &decoded, &error),
             qPrintable(error));
    QCOMPARE(decoded.packageId, source.packageId);
    QCOMPARE(decoded.entries.size(), qsizetype{1});
    QCOMPARE(decoded.entries.front().recordCount, quint64{1});

    PackageParticipantRegistry registry;
    QVERIFY(registry.add(ProjectPackageCodec::descriptor()));
    const auto report = PackageManifestValidator::validate(decoded, registry);
    QVERIFY2(report.isValid(), qPrintable(report.errors.join(QStringLiteral("; "))));
    QCOMPARE(report.totalBytes, static_cast<quint64>(content.size()));
    QCOMPARE(report.totalRecords, quint64{1});
    QVERIFY2(PackageManifestValidator::verifyEntryContent(
                 decoded.entries.front(), content, &error),
             qPrintable(error));
    QVERIFY(!PackageManifestValidator::verifyEntryContent(
        decoded.entries.front(), QByteArrayLiteral("tampered"), &error));
    QVERIFY(error.contains(QStringLiteral("字节数"))
            || error.contains(QStringLiteral("摘要")));
}

void TestPackageFoundation::manifestRejectsUnsafePathsQuotasAndRequiredModules()
{
    const QByteArray content = QByteArrayLiteral("payload");
    PackageManifest manifest = validManifest(content);
    manifest.entries.push_back(PackageEntry{
        QStringLiteral("PROJECT/PROJECTS.NDJSON"),
        QStringLiteral("unknown.required"),
        999,
        999,
        QByteArray(64, '0'),
    });
    manifest.entries.push_back(PackageEntry{
        QStringLiteral("../assets/escape.bin"),
        QStringLiteral("project.metadata"),
        0,
        1,
        QByteArray(64, '0'),
    });
    manifest.modules.push_back(
        PackageModuleRequirement{QStringLiteral("unknown.required"), 1, true});

    PackageLimits limits;
    limits.maximumEntryBytes = 100;
    limits.maximumTotalRecords = 10;
    PackageParticipantRegistry registry;
    QVERIFY(registry.add(ProjectPackageCodec::descriptor()));
    const auto report = PackageManifestValidator::validate(manifest, registry, limits);
    QVERIFY(!report.isValid());
    QVERIFY(report.errors.join(QStringLiteral("; ")).contains(QStringLiteral("不安全")));
    QVERIFY(report.errors.join(QStringLiteral("; ")).contains(QStringLiteral("大小写冲突")));
    QVERIFY(report.errors.join(QStringLiteral("; ")).contains(QStringLiteral("必需模块")));
    QVERIFY(report.errors.join(QStringLiteral("; ")).contains(QStringLiteral("上限")));
}

void TestPackageFoundation::importWorkflowRequiresExplicitOptionalConfirmationAndNeverActivates()
{
    const QByteArray content = QByteArrayLiteral("payload");
    PackageManifest manifest = validManifest(content);
    manifest.modules.push_back(
        PackageModuleRequirement{QStringLiteral("future.optional"), 9, false});

    PackageParticipantRegistry registry;
    QVERIFY(registry.add(ProjectPackageCodec::descriptor()));
    const auto report = PackageManifestValidator::validate(manifest, registry);
    QVERIFY(report.isValid());
    QCOMPARE(report.optionalParticipantsRequiringConfirmation,
             QStringList{QStringLiteral("future.optional")});

    PackageImportWorkflow workflow(QStringLiteral("import-job-1"), manifest.packageId);
    QString error;
    QVERIFY(!workflow.acceptValidation(report, {}, &error));
    QCOMPARE(workflow.state(), PackageImportState::Uploaded);
    QVERIFY(error.contains(QStringLiteral("明确确认")));
    QVERIFY(workflow.acceptValidation(
        report, QSet<QString>{QStringLiteral("future.optional")}, &error));
    QCOMPARE(workflow.state(), PackageImportState::Validated);

    const QByteArray stagedDigest =
        QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex();
    QVERIFY(workflow.markStaged(stagedDigest, &error));
    QCOMPARE(workflow.state(), PackageImportState::Staged);
    QVERIFY(workflow.beginCommit(&error));
    QCOMPARE(workflow.state(), PackageImportState::Committing);
    QVERIFY(!workflow.cancel(&error));
    QVERIFY(workflow.finishCommit(&error));
    QCOMPARE(workflow.state(), PackageImportState::DataImportedPendingActivation);
    QVERIFY(!workflow.cancel(&error));

    PackageValidationReport rejectedReport;
    rejectedReport.errors.push_back(QStringLiteral("bad package"));
    PackageImportWorkflow rejected(QStringLiteral("import-job-2"), manifest.packageId);
    QVERIFY(!rejected.acceptValidation(rejectedReport, {}, &error));
    QCOMPARE(rejected.state(), PackageImportState::Rejected);
}

QTEST_APPLESS_MAIN(TestPackageFoundation)

#include "test_package_foundation.moc"
