#include "powercommscada/project/PackageParticipantRegistry.h"
#include "powercommscada/project/ForwardNodePackageCodec.h"
#include "powercommscada/project/PackageImportWorkflow.h"
#include "powercommscada/project/PackageManifest.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/project/ProjectRevisionPackageCodec.h"
#include "powercommscada/project/LogicalPointPackageCodec.h"
#include "powercommscada/project/ChannelPackageCodec.h"
#include "powercommscada/project/NodeRuntimeArtifactPackageCodec.h"
#include "powercommscada/project/PublicationTaskPackageCodec.h"
#include "powercommscada/project/PointCheckpointPackageCodec.h"
#include "powercommscada/project/ReferenceRewriteMap.h"

#include <QTest>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>

#include <utility>
#include <limits>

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
using powercommscada::project::PackageScope;
using powercommscada::project::PackageWatermarkSummary;
using powercommscada::project::productionPackageParticipantDescriptors;
using powercommscada::project::registerProductionPackageParticipants;
using powercommscada::project::ReferenceRewriteMap;
using powercommscada::project::Project;
using powercommscada::project::ProjectPackageCodec;
using powercommscada::project::ProjectPackageImportMode;
using powercommscada::project::ProjectRevision;
using powercommscada::project::ProjectRevisionPackageCodec;
using powercommscada::project::ProjectRevisionStatus;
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

PackageManifest validInstanceManifest(quint32 sourceSchemaVersion = 30)
{
    const QByteArray record("{}\n");
    const auto emptyHash = QCryptographicHash::hash(QByteArray{}, QCryptographicHash::Sha256).toHex();
    const auto recordHash = QCryptographicHash::hash(record, QCryptographicHash::Sha256).toHex();
    auto manifest = validManifest(record);
    manifest.formatVersion = PackageManifest::CurrentFormatVersion;
    manifest.packageType = PackageCoverage::FullBackup;
    manifest.scope = PackageScope::Instance;
    manifest.sourceSchemaVersion = sourceSchemaVersion;
    manifest.externalSecretRefs = {QStringLiteral("identity.password.pepper.v1")};
    manifest.projectId.clear(); manifest.projectRevisionId.clear(); manifest.authzVersion.clear();
    manifest.security = {true, QStringLiteral("AES-256-GCM"), QStringLiteral("package.key.v1")};
    manifest.projects = {{QStringLiteral("project-a"), QStringLiteral("revision-a"), 9007199254740993ULL,
        {{QStringLiteral("revision-a"), 18446744073709551615ULL, recordHash}}, recordHash}};
    manifest.identitySnapshot = {1, 0, 0, recordHash, recordHash};
    manifest.modules.clear(); manifest.entries.clear();
    for (const auto &descriptor : productionPackageParticipantDescriptors()) {
        if (descriptor.introducedSourceSchemaVersion > sourceSchemaVersion) continue;
        manifest.modules.append({descriptor.participantId, productionPackageParticipantSchemaVersion(descriptor,manifest.sourceSchemaVersion), true});
        const quint64 count = descriptor.participantId == u"project.metadata"
            || descriptor.participantId == u"project.revisions" || descriptor.participantId == u"identity.accounts" ? 1 : 0;
        manifest.entries.append({QStringLiteral("records/") + descriptor.participantId + QStringLiteral(".ndjson"),
            descriptor.participantId, count, count ? quint64(record.size()) : 0, count ? recordHash : emptyHash});
        manifest.watermarks.append({descriptor.participantId, {}, {}, {}, 0, count, count ? recordHash : emptyHash});
    }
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
    void projectRevisionPackageRoundTripsAndImportStaysDraft();
    void logicalPointPackageRoundTripsAndRewritesReferences();
    void channelPackageDisablesImportedPhysicalBindings();
    void nodeRuntimeArtifactBackupRoundTripsAndImportDropsBytes();
    void publicationTaskBackupRoundTripsAndImportDropsRecord();
    void pointCheckpointBackupRoundTripsAndImportDropsState();
    void manifestRoundTripsAndVerifiesContent();
    void manifestRejectsUnsafePathsQuotasAndRequiredModules();
    void productionRegistryIsCompleteAndAtomic();
    void instanceManifestRoundTripsExactSnapshotsAndZeroParticipants();
    void sourceMigrationVersionGatesNewCompleteBackupParticipants();
    void forwardNodeBackupRetainsEvidenceButDoesNotRestoreTrust();
    void inheritedAuthorizationVersionRejectsOldConsumers();
    void instanceManifestRejectsIncompleteAndMismatchedClaims();
    void legacyManifestCannotClaimInstanceScope();
    void manifestRejectsMalformedFieldsAndCanonicalCounts();
    void watermarkIdentityIncludesNodeAndCountsMatch();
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

void TestPackageFoundation::projectRevisionPackageRoundTripsAndImportStaysDraft()
{
    const QDateTime now = QDateTime::fromString(
        QStringLiteral("2026-09-23T10:20:30.123Z"), Qt::ISODateWithMs);
    ProjectRevision source;
    source.revisionId = QStringLiteral("revision-source");
    source.projectId = QStringLiteral("project-source");
    source.basedOnRevisionId = QStringLiteral("revision-base");
    source.revisionNumber = 7;
    source.status = ProjectRevisionStatus::Published;
    source.changeNote = QStringLiteral("模拟工程第七版");
    source.rowVersion = 3;
    source.forwardRuntimeModelJson = QByteArrayLiteral(
        "{\"schemaVersion\":6,\"channels\":[]}");
    source.forwardRuntimeModelSha256 = QCryptographicHash::hash(
        source.forwardRuntimeModelJson, QCryptographicHash::Sha256).toHex();
    source.forwardRuntimeSourceRowVersion = 3;
    QVERIFY(source.hasCurrentForwardRuntimeArtifact());
    source.createdAtUtc = now;
    source.updatedAtUtc = now.addSecs(60);
    const QByteArray payload = ProjectRevisionPackageCodec::encode(source);

    ProjectRevision restored;
    QString error;
    QVERIFY2(ProjectRevisionPackageCodec::decode(
                 payload, ProjectPackageImportMode::BackupRestore, {},
                 &restored, &error), qPrintable(error));
    QVERIFY(restored == source);

    QJsonObject legacy = QJsonDocument::fromJson(payload).object();
    legacy.insert(QStringLiteral("schemaVersion"), 1);
    legacy.remove(QStringLiteral("forwardRuntimeModelBase64"));
    legacy.remove(QStringLiteral("forwardRuntimeModelSha256"));
    legacy.remove(QStringLiteral("forwardRuntimeSourceRowVersion"));
    ProjectRevision legacyRestored;
    QVERIFY2(ProjectRevisionPackageCodec::decode(
                 QJsonDocument(legacy).toJson(QJsonDocument::Compact),
                 ProjectPackageImportMode::BackupRestore, {},
                 &legacyRestored, &error), qPrintable(error));
    QVERIFY(legacyRestored.forwardRuntimeModelJson.isEmpty());
    QCOMPARE(legacyRestored.rowVersion, source.rowVersion);

    QJsonObject tampered = QJsonDocument::fromJson(payload).object();
    tampered.insert(QStringLiteral("forwardRuntimeModelSha256"),
                    QString(64, QLatin1Char('0')));
    QVERIFY(!ProjectRevisionPackageCodec::decode(
        QJsonDocument(tampered).toJson(QJsonDocument::Compact),
        ProjectPackageImportMode::BackupRestore, {}, &restored, &error));
    QVERIFY(error.contains(QStringLiteral("来源记录无效")));

    ProjectRevision imported;
    QVERIFY2(ProjectRevisionPackageCodec::decode(
                 payload, ProjectPackageImportMode::ProjectImport, {},
                 &imported, &error), qPrintable(error));
    QCOMPARE(imported.status, ProjectRevisionStatus::Draft);
    QCOMPARE(imported.rowVersion, quint64{1});
    QVERIFY(imported.forwardRuntimeModelJson.isEmpty());
    QVERIFY(!imported.hasCurrentForwardRuntimeArtifact());
    QCOMPARE(imported.revisionId, source.revisionId);

    ReferenceRewriteMap rewrites;
    QVERIFY(rewrites.add(QStringLiteral("project"), source.projectId,
                         QStringLiteral("project-clone")));
    QVERIFY(rewrites.add(QStringLiteral("projectRevision"), source.revisionId,
                         QStringLiteral("revision-clone")));
    QVERIFY(rewrites.add(QStringLiteral("projectRevision"), source.basedOnRevisionId,
                         QStringLiteral("revision-base-clone")));
    ProjectRevision cloned;
    QVERIFY2(ProjectRevisionPackageCodec::decode(
                 payload, ProjectPackageImportMode::Clone, rewrites,
                 &cloned, &error), qPrintable(error));
    QCOMPARE(cloned.projectId, QStringLiteral("project-clone"));
    QCOMPARE(cloned.revisionId, QStringLiteral("revision-clone"));
    QCOMPARE(cloned.basedOnRevisionId, QStringLiteral("revision-base-clone"));
    QCOMPARE(cloned.status, ProjectRevisionStatus::Draft);
    QVERIFY(cloned.forwardRuntimeModelJson.isEmpty());

    ReferenceRewriteMap incomplete;
    QVERIFY(incomplete.add(QStringLiteral("project"), source.projectId,
                           QStringLiteral("project-clone")));
    QVERIFY(incomplete.add(QStringLiteral("projectRevision"), source.revisionId,
                           QStringLiteral("revision-clone")));
    QVERIFY(!ProjectRevisionPackageCodec::decode(
        payload, ProjectPackageImportMode::Clone, incomplete, &cloned, &error));
    QVERIFY(error.contains(QStringLiteral("基线")));

    PackageParticipantRegistry registry;
    QVERIFY(registry.add(ProjectPackageCodec::descriptor()));
    QVERIFY(registry.add(ProjectRevisionPackageCodec::descriptor()));
    QVector<PackageParticipantDescriptor> order;
    QVERIFY(registry.resolveOrder(PackageCoverage::FullBackup, &order));
    QCOMPARE(order.size(), qsizetype{2});
    QCOMPARE(order.front().participantId, QStringLiteral("project.metadata"));
    QCOMPARE(order.back().participantId, QStringLiteral("project.revisions"));
}

void TestPackageFoundation::logicalPointPackageRoundTripsAndRewritesReferences()
{
    using namespace powercommscada::project;
    LogicalPoint source;
    source.projectId = QStringLiteral("project-a");
    source.revisionId = QStringLiteral("revision-a");
    source.pointId = QStringLiteral("point-a");
    source.type = LogicalPointType::DoublePoint;
    source.name = QStringLiteral("断路器位置");
    source.iec104Inputs.append({
        QStringLiteral("binding-a"), QStringLiteral("channel-a"), 512, 3, true});
    source.historyPolicy = powercommscada::history::HistoryRecordPolicy{};
    source.historyPolicy->periodicMillis = 1000;
    source.rowVersion = 3;
    source.createdAtUtc = QDateTime::fromString(QStringLiteral("2026-09-21T12:00:00.000Z"), Qt::ISODateWithMs);
    source.updatedAtUtc = source.createdAtUtc;
    const QByteArray payload = LogicalPointPackageCodec::encode(source);
    LogicalPoint restored;
    QString error;
    QVERIFY2(LogicalPointPackageCodec::decode(payload, ProjectPackageImportMode::BackupRestore,
                                              {}, &restored, &error), qPrintable(error));
    QCOMPARE(restored, source);
    QJsonObject legacyPoint = QJsonDocument::fromJson(payload).object();
    legacyPoint.insert(QStringLiteral("schemaVersion"), 1);
    legacyPoint.remove(QStringLiteral("iec104Inputs"));
    legacyPoint.remove(QStringLiteral("historyPolicy"));
    legacyPoint.remove(QStringLiteral("stateSemantics"));
    LogicalPoint legacyRestored;
    QVERIFY2(LogicalPointPackageCodec::decode(
                 QJsonDocument(legacyPoint).toJson(QJsonDocument::Compact),
                 ProjectPackageImportMode::BackupRestore, {},
                 &legacyRestored, &error), qPrintable(error));
    QVERIFY(legacyRestored.iec104Inputs.isEmpty());
    QVERIFY(!legacyRestored.historyPolicy);
    QJsonObject v2Point = QJsonDocument::fromJson(payload).object();
    v2Point.insert(QStringLiteral("schemaVersion"), 2);
    v2Point.remove(QStringLiteral("historyPolicy"));
    v2Point.remove(QStringLiteral("stateSemantics"));
    QVERIFY(LogicalPointPackageCodec::decode(
        QJsonDocument(v2Point).toJson(QJsonDocument::Compact),
        ProjectPackageImportMode::BackupRestore, {}, &legacyRestored, &error));
    QVERIFY(!legacyRestored.historyPolicy);
    QJsonObject v3Point = QJsonDocument::fromJson(payload).object();
    v3Point.insert(QStringLiteral("schemaVersion"), 3);
    v3Point.remove(QStringLiteral("stateSemantics"));
    QVERIFY(LogicalPointPackageCodec::decode(QJsonDocument(v3Point).toJson(QJsonDocument::Compact),
        ProjectPackageImportMode::BackupRestore, {}, &legacyRestored, &error));
    QVERIFY(legacyRestored.historyPolicy);
    QVERIFY(!legacyRestored.stateSemantics);
    auto statePoint = source;
    statePoint.type = LogicalPointType::SinglePoint;
    statePoint.iec104Inputs[0].typeId = 1;
    statePoint.stateSemantics = SinglePointStateSemantics{QStringLiteral("未断线"), QStringLiteral("断线")};
    const auto statePayload = LogicalPointPackageCodec::encode(statePoint);
    QVERIFY(!statePayload.isEmpty());
    QVERIFY(LogicalPointPackageCodec::decode(statePayload, ProjectPackageImportMode::BackupRestore, {}, &restored, &error));
    QVERIFY(restored == statePoint);
    auto legacySemantics = QJsonDocument::fromJson(statePayload).object();
    auto oldMapping = legacySemantics.value(QStringLiteral("stateSemantics")).toObject();
    oldMapping.remove(QStringLiteral("origin"));
    oldMapping.remove(QStringLiteral("ruleVersion"));
    oldMapping.remove(QStringLiteral("category"));
    legacySemantics.insert(QStringLiteral("stateSemantics"), oldMapping);
    QVERIFY(LogicalPointPackageCodec::decode(QJsonDocument(legacySemantics).toJson(QJsonDocument::Compact),
        ProjectPackageImportMode::BackupRestore, {}, &restored, &error));
    QCOMPARE(restored.stateSemantics->origin, QStringLiteral("manual"));
    statePoint.stateSemantics->origin = QStringLiteral("default");
    QVERIFY(!validateLogicalPoint(statePoint)); // default needs version and category evidence
    statePoint.stateSemantics->ruleVersion = QStringLiteral("v1");
    statePoint.stateSemantics->category = QStringLiteral("disconnection");
    QVERIFY(LogicalPointPackageCodec::decode(LogicalPointPackageCodec::encode(statePoint),
        ProjectPackageImportMode::BackupRestore, {}, &restored, &error));
    QVERIFY(restored.stateSemantics == statePoint.stateSemantics);
    auto wrongType = statePoint;
    wrongType.type = LogicalPointType::DoublePoint;
    QVERIFY(!validateLogicalPoint(wrongType));
    auto doublePoint=source;SinglePointStateSemantics explicitState;explicitState.openValue="on";explicitState.closedValue="off";doublePoint.stateSemantics=explicitState;
    QVERIFY(LogicalPointPackageCodec::decode(LogicalPointPackageCodec::encode(doublePoint),ProjectPackageImportMode::BackupRestore,{},&restored,&error));
    QVERIFY(restored==doublePoint);
    auto enumPoint=doublePoint;enumPoint.type=LogicalPointType::Enumeration;enumPoint.iec104Inputs.clear();enumPoint.stateSemantics->openValue="A";enumPoint.stateSemantics->closedValue="B";
    QVERIFY(LogicalPointPackageCodec::decode(LogicalPointPackageCodec::encode(enumPoint),ProjectPackageImportMode::BackupRestore,{},&restored,&error));
    QVERIFY(restored==enumPoint);
    statePoint.stateSemantics->trueText = QStringLiteral("  ");
    QVERIFY(!validateLogicalPoint(statePoint));
    statePoint.stateSemantics->trueText = QStringLiteral("断\n线");
    QVERIFY(!validateLogicalPoint(statePoint));
    QJsonObject invalidPoint = QJsonDocument::fromJson(payload).object();
    QJsonArray invalidInputs = invalidPoint.value(
        QStringLiteral("iec104Inputs")).toArray();
    QJsonObject invalidInput = invalidInputs.at(0).toObject();
    invalidInput.insert(QStringLiteral("typeId"), 1);
    invalidInputs.replace(0, invalidInput);
    invalidPoint.insert(QStringLiteral("iec104Inputs"), invalidInputs);
    QVERIFY(!LogicalPointPackageCodec::decode(
        QJsonDocument(invalidPoint).toJson(QJsonDocument::Compact),
        ProjectPackageImportMode::ProjectImport, {}, &restored, &error));
    QJsonObject invalidHistory = QJsonDocument::fromJson(payload).object();
    QJsonObject policy = invalidHistory.value(QStringLiteral("historyPolicy")).toObject();
    policy.insert(QStringLiteral("floatDeadband"), 0.5);
    invalidHistory.insert(QStringLiteral("historyPolicy"), policy);
    QVERIFY(!LogicalPointPackageCodec::decode(
        QJsonDocument(invalidHistory).toJson(QJsonDocument::Compact),
        ProjectPackageImportMode::ProjectImport, {}, &restored, &error));
    QJsonObject missingHistory = QJsonDocument::fromJson(payload).object();
    missingHistory.remove(QStringLiteral("historyPolicy"));
    QVERIFY(!LogicalPointPackageCodec::decode(
        QJsonDocument(missingHistory).toJson(QJsonDocument::Compact),
        ProjectPackageImportMode::ProjectImport, {}, &restored, &error));
    QVERIFY(LogicalPointPackageCodec::decode(payload, ProjectPackageImportMode::ProjectImport,
                                             {}, &restored, &error));
    QCOMPARE(restored.rowVersion, quint64{1});
    QCOMPARE(restored.type, LogicalPointType::DoublePoint);
    QCOMPARE(restored.iec104Inputs.size(), qsizetype{1});
    QVERIFY(!restored.iec104Inputs.first().enabled);
    QVERIFY(restored.historyPolicy);
    QVERIFY(restored.historyPolicy->periodicMillis
        == source.historyPolicy->periodicMillis);
    ReferenceRewriteMap rewrites;
    QVERIFY(rewrites.add(QStringLiteral("project"), source.projectId, QStringLiteral("project-b")));
    QVERIFY(rewrites.add(QStringLiteral("projectRevision"), source.revisionId, QStringLiteral("revision-b")));
    QVERIFY(rewrites.add(QStringLiteral("logicalPoint"), source.pointId, QStringLiteral("point-b")));
    QVERIFY(rewrites.add(QStringLiteral("channel"), QStringLiteral("channel-a"),
                         QStringLiteral("channel-b")));
    QVERIFY(rewrites.add(QStringLiteral("sourceBinding"), QStringLiteral("binding-a"),
                         QStringLiteral("binding-b")));
    QVERIFY(LogicalPointPackageCodec::decode(payload, ProjectPackageImportMode::Clone,
                                             rewrites, &restored, &error));
    QCOMPARE(restored.projectId, QStringLiteral("project-b"));
    QCOMPARE(restored.revisionId, QStringLiteral("revision-b"));
    QCOMPARE(restored.pointId, QStringLiteral("point-b"));
    QCOMPARE(restored.iec104Inputs.first().channelId, QStringLiteral("channel-b"));
    QCOMPARE(restored.iec104Inputs.first().bindingId, QStringLiteral("binding-b"));
    QVERIFY(!restored.iec104Inputs.first().enabled);
    QVERIFY(restored.historyPolicy == source.historyPolicy);
    ReferenceRewriteMap missing;
    QVERIFY(!LogicalPointPackageCodec::decode(payload, ProjectPackageImportMode::Clone,
                                              missing, &restored, &error));
    const QByteArray sanitized = LogicalPointPackageCodec::encode(
        source, PackageCoverage::SanitizedTemplate);
    QVERIFY(!sanitized.contains(QByteArrayLiteral("channel-a")));
    QVERIFY2(LogicalPointPackageCodec::decode(
                 sanitized, ProjectPackageImportMode::BackupRestore, {},
                 &restored, &error), qPrintable(error));
    QVERIFY(restored.iec104Inputs.isEmpty());
    PackageParticipantRegistry registry;
    QVERIFY(registry.add(ProjectPackageCodec::descriptor()));
    QVERIFY(registry.add(ProjectRevisionPackageCodec::descriptor()));
    QVERIFY(registry.add(ChannelPackageCodec::descriptor()));
    QVERIFY(registry.add(LogicalPointPackageCodec::descriptor()));
    QVector<PackageParticipantDescriptor> ordered;
    QVERIFY(registry.resolveOrder(PackageCoverage::FullBackup, &ordered));
    QCOMPARE(ordered.back().participantId, QStringLiteral("project.logicalPoints"));
    QCOMPARE(ordered.at(ordered.size() - 2).participantId,
             QStringLiteral("project.channels"));
}

void TestPackageFoundation::nodeRuntimeArtifactBackupRoundTripsAndImportDropsBytes()
{
    using namespace powercommscada::project;
    NodeRuntimeArtifact source;
    source.projectId = QStringLiteral("project-a");
    source.revisionId = QStringLiteral("revision-a");
    source.nodeId = QStringLiteral("node-a");
    source.sourceRowVersion = 7;
    source.modelJson = QByteArrayLiteral("{\"schemaVersion\":6,\"channels\":[]}");
    source.modelSha256 = QCryptographicHash::hash(
        source.modelJson, QCryptographicHash::Sha256).toHex();
    source.rowVersion = 2;
    source.createdAtUtc = QDateTime::fromString(
        QStringLiteral("2026-09-24T12:00:00.000Z"), Qt::ISODateWithMs);
    source.updatedAtUtc = source.createdAtUtc;
    const QByteArray payload = NodeRuntimeArtifactPackageCodec::encode(source);
    QVERIFY(!payload.isEmpty());
    std::optional<NodeRuntimeArtifact> restored;
    QString error;
    QVERIFY2(NodeRuntimeArtifactPackageCodec::decode(
        payload, ProjectPackageImportMode::BackupRestore, &restored, &error),
        qPrintable(error));
    QVERIFY(restored.has_value());
    QCOMPARE(*restored, source);
    QCOMPARE(restored->currentFor(7), true);
    QCOMPARE(restored->currentFor(8), false);
    QJsonObject tampered = QJsonDocument::fromJson(payload).object();
    tampered.insert(QStringLiteral("modelSha256"), QString(64, QLatin1Char('0')));
    QVERIFY(!NodeRuntimeArtifactPackageCodec::decode(
        QJsonDocument(tampered).toJson(QJsonDocument::Compact),
        ProjectPackageImportMode::ProjectImport, &restored, &error));
    QVERIFY(NodeRuntimeArtifactPackageCodec::decode(
        payload, ProjectPackageImportMode::ProjectImport, &restored, &error));
    QVERIFY(!restored.has_value());
    QVERIFY(NodeRuntimeArtifactPackageCodec::decode(
        payload, ProjectPackageImportMode::Clone, &restored, &error));
    QVERIFY(!restored.has_value());
    PackageParticipantRegistry registry;
    QVERIFY(registry.add(ProjectPackageCodec::descriptor()));
    QVERIFY(registry.add(ProjectRevisionPackageCodec::descriptor()));
    QVERIFY(registry.add(ChannelPackageCodec::descriptor()));
    QVERIFY(registry.add(LogicalPointPackageCodec::descriptor()));
    QVERIFY(registry.add(NodeRuntimeArtifactPackageCodec::descriptor()));
    QVector<PackageParticipantDescriptor> ordered;
    QVERIFY(registry.resolveOrder(PackageCoverage::FullBackup, &ordered));
    QCOMPARE(ordered.back().participantId,
             QStringLiteral("project.nodeRuntimeArtifacts"));
    QVERIFY(registry.resolveOrder(PackageCoverage::FullProject, &ordered));
    QCOMPARE(ordered.size(), qsizetype{4});
}

void TestPackageFoundation::publicationTaskBackupRoundTripsAndImportDropsRecord()
{
    using namespace powercommscada::project;
    PublicationTask source;
    source.publicationId = QStringLiteral("publication-a");
    source.projectId = QStringLiteral("project-a");
    source.revisionId = QStringLiteral("revision-a");
    source.nodeId = QStringLiteral("node-a");
    source.initiatedBy = QStringLiteral("user-a");
    source.sourceRowVersion = 7;
    source.artifactRowVersion = 2;
    source.modelSha256 = QByteArray(64, 'a');
    source.rowVersion = 1;
    source.createdAtUtc = QDateTime::fromString(
        QStringLiteral("2026-09-24T12:00:00.000Z"), Qt::ISODateWithMs);
    source.updatedAtUtc = source.createdAtUtc;
    const QByteArray payload = PublicationTaskPackageCodec::encode(source);
    QVERIFY(!payload.isEmpty());
    std::optional<PublicationTask> restored;
    QString error;
    QVERIFY2(PublicationTaskPackageCodec::decode(
        payload, ProjectPackageImportMode::BackupRestore, &restored, &error),
        qPrintable(error));
    QVERIFY(restored.has_value());
    QCOMPARE(*restored, source);
    for (const auto status : {PublicationTaskStatus::Preparing,
                              PublicationTaskStatus::Prepared,
                              PublicationTaskStatus::Activating,
                              PublicationTaskStatus::NodeAppliedPendingCommit,
                              PublicationTaskStatus::Completed,
                              PublicationTaskStatus::Rejected,
                              PublicationTaskStatus::Failed,
                              PublicationTaskStatus::ActualUnknown,
                              PublicationTaskStatus::Expired}) {
        source.status = status;
        QVERIFY(PublicationTaskPackageCodec::decode(
            PublicationTaskPackageCodec::encode(source),
            ProjectPackageImportMode::BackupRestore, &restored, &error));
        QVERIFY(restored.has_value());
        QCOMPARE(*restored, source);
    }
    source.status = PublicationTaskStatus::PendingAuthorization;
    QVERIFY(canTransitionPublicationTask(source.status,
                                         PublicationTaskStatus::Preparing));
    QVERIFY(!canTransitionPublicationTask(source.status,
                                          PublicationTaskStatus::Completed));
    QVERIFY(canTransitionPublicationTask(PublicationTaskStatus::Activating,
                                         PublicationTaskStatus::ActualUnknown));
    QVERIFY(!canTransitionPublicationTask(PublicationTaskStatus::Completed,
                                          PublicationTaskStatus::Preparing));
    QJsonObject legacy = QJsonDocument::fromJson(payload).object();
    legacy.remove(QStringLiteral("artifactFormat"));
    legacy.insert(QStringLiteral("schemaVersion"), 1);
    QVERIFY(PublicationTaskPackageCodec::decode(
        QJsonDocument(legacy).toJson(QJsonDocument::Compact),
        ProjectPackageImportMode::BackupRestore, &restored, &error));
    QCOMPARE(*restored, source);
    legacy.insert(QStringLiteral("schemaVersion"), 2);
    QVERIFY(PublicationTaskPackageCodec::decode(
        QJsonDocument(legacy).toJson(QJsonDocument::Compact),
        ProjectPackageImportMode::BackupRestore, &restored, &error));
    QCOMPARE(*restored, source);
    legacy.insert(QStringLiteral("schemaVersion"), 1);
    legacy.insert(QStringLiteral("status"), QStringLiteral("preparing"));
    QVERIFY(!PublicationTaskPackageCodec::decode(
        QJsonDocument(legacy).toJson(QJsonDocument::Compact),
        ProjectPackageImportMode::BackupRestore, &restored, &error));
    QJsonObject tampered = QJsonDocument::fromJson(payload).object();
    tampered.insert(QStringLiteral("expectedActualRevision"), 7);
    QVERIFY(!PublicationTaskPackageCodec::decode(
        QJsonDocument(tampered).toJson(QJsonDocument::Compact),
        ProjectPackageImportMode::ProjectImport, &restored, &error));
    tampered = QJsonDocument::fromJson(payload).object();
    tampered.insert(QStringLiteral("status"), QStringLiteral("authorized"));
    QVERIFY(!PublicationTaskPackageCodec::decode(
        QJsonDocument(tampered).toJson(QJsonDocument::Compact),
        ProjectPackageImportMode::ProjectImport, &restored, &error));
    QVERIFY(PublicationTaskPackageCodec::decode(
        payload, ProjectPackageImportMode::ProjectImport, &restored, &error));
    QVERIFY(!restored.has_value());
    QVERIFY(PublicationTaskPackageCodec::decode(
        payload, ProjectPackageImportMode::Clone, &restored, &error));
    QVERIFY(!restored.has_value());
    PackageParticipantRegistry registry;
    QVERIFY(registry.add(ProjectPackageCodec::descriptor()));
    QVERIFY(registry.add(ProjectRevisionPackageCodec::descriptor()));
    QVERIFY(registry.add(ChannelPackageCodec::descriptor()));
    QVERIFY(registry.add(LogicalPointPackageCodec::descriptor()));
    QVERIFY(registry.add(NodeRuntimeArtifactPackageCodec::descriptor()));
    QVERIFY(registry.add(PublicationTaskPackageCodec::descriptor()));
    QVector<PackageParticipantDescriptor> ordered;
    QVERIFY(registry.resolveOrder(PackageCoverage::FullBackup, &ordered));
    QCOMPARE(ordered.back().participantId,
             QStringLiteral("project.publicationTasks"));
    QVERIFY(registry.resolveOrder(PackageCoverage::FullProject, &ordered));
    QCOMPARE(ordered.size(), qsizetype{4});
}

void TestPackageFoundation::pointCheckpointBackupRoundTripsAndImportDropsState()
{
    using namespace powercommscada;
    realtime::PointPartitionSnapshot snapshot;
    snapshot.identity = {QStringLiteral("project-a"), QStringLiteral("node-a"),
                         QStringLiteral("instance-a"), QStringLiteral("revision-a"),
                         QStringLiteral("stream-a")};
    snapshot.snapshotId = QStringLiteral("snapshot-a");
    snapshot.sessionEpoch = 9;
    snapshot.nextSequence = 17;
    realtime::PointCheckpoint source;
    QVERIFY(realtime::makePointCheckpoint(snapshot, &source));
    const QByteArray payload = project::PointCheckpointPackageCodec::encode(source);
    QVERIFY(!payload.isEmpty());
    std::optional<realtime::PointCheckpoint> restored;
    QString error;
    QVERIFY2(project::PointCheckpointPackageCodec::decode(
        payload, project::ProjectPackageImportMode::BackupRestore,
        &restored, &error), qPrintable(error));
    QVERIFY(restored.has_value());
    QCOMPARE(restored->checkpointId, source.checkpointId);
    QCOMPARE(restored->encodedSnapshot, source.encodedSnapshot);
    realtime::PointPartitionSnapshot stale;
    QVERIFY(realtime::validatePointCheckpoint(*restored, &stale));
    QCOMPARE(stale.availability, realtime::PartitionAvailability::Stale);
    QJsonObject tampered = QJsonDocument::fromJson(payload).object();
    tampered.insert(QStringLiteral("checkpointId"), QString(64, QLatin1Char('0')));
    QVERIFY(!project::PointCheckpointPackageCodec::decode(
        QJsonDocument(tampered).toJson(QJsonDocument::Compact),
        project::ProjectPackageImportMode::BackupRestore, &restored, &error));
    QVERIFY(project::PointCheckpointPackageCodec::decode(
        payload, project::ProjectPackageImportMode::ProjectImport, &restored, &error));
    QVERIFY(!restored.has_value());
    QVERIFY(project::PointCheckpointPackageCodec::decode(
        payload, project::ProjectPackageImportMode::Clone, &restored, &error));
    QVERIFY(!restored.has_value());
    PackageParticipantRegistry registry;
    QVERIFY(registry.add(ProjectPackageCodec::descriptor()));
    QVERIFY(registry.add(project::PointCheckpointPackageCodec::descriptor()));
    QVector<PackageParticipantDescriptor> ordered;
    QVERIFY(registry.resolveOrder(PackageCoverage::FullBackup, &ordered));
    QCOMPARE(ordered.back().participantId, QStringLiteral("realtime.pointCheckpoints"));
    QVERIFY(registry.resolveOrder(PackageCoverage::FullProject, &ordered));
    QCOMPARE(ordered.size(), qsizetype{1});
}

void TestPackageFoundation::channelPackageDisablesImportedPhysicalBindings()
{
    using namespace powercommscada::project;
    Channel source;
    source.projectId = QStringLiteral("project-a");
    source.revisionId = QStringLiteral("revision-a");
    source.channelId = QStringLiteral("channel-a");
    source.nodeId = QStringLiteral("node-physical-a");
    source.role = ChannelRole::Bidirectional;
    source.protocolId = QStringLiteral("iec104");
    Iec104ClientSettings settings;
    settings.remoteAddress = QStringLiteral("192.0.2.4");
    settings.stationTimeZone = QStringLiteral("UTC");
    source.iec104Client = settings;
    source.enabled = true;
    source.rowVersion = 3;
    source.createdAtUtc = QDateTime::fromString(QStringLiteral("2026-09-21T12:00:00.000Z"), Qt::ISODateWithMs);
    source.updatedAtUtc = source.createdAtUtc;
    const QByteArray payload = ChannelPackageCodec::encode(source);
    Channel restored;
    QString error;
    QVERIFY2(ChannelPackageCodec::decode(payload, ProjectPackageImportMode::BackupRestore,
                                         {}, &restored, &error), qPrintable(error));
    QCOMPARE(restored, source);
    QJsonObject legacyChannel = QJsonDocument::fromJson(payload).object();
    legacyChannel.insert(QStringLiteral("schemaVersion"), 1);
    legacyChannel.remove(QStringLiteral("protocolConfig"));
    Channel legacyRestored;
    QVERIFY2(ChannelPackageCodec::decode(
                 QJsonDocument(legacyChannel).toJson(QJsonDocument::Compact),
                 ProjectPackageImportMode::BackupRestore, {},
                 &legacyRestored, &error), qPrintable(error));
    QVERIFY(!legacyRestored.iec104Client);
    QJsonObject invalidChannel = QJsonDocument::fromJson(payload).object();
    QJsonObject invalidConfig = invalidChannel.value(
        QStringLiteral("protocolConfig")).toObject();
    invalidConfig.insert(QStringLiteral("remoteAddress"),
                         QStringLiteral("not-an-ip"));
    invalidChannel.insert(QStringLiteral("protocolConfig"), invalidConfig);
    QVERIFY(!ChannelPackageCodec::decode(
        QJsonDocument(invalidChannel).toJson(QJsonDocument::Compact),
        ProjectPackageImportMode::ProjectImport, {}, &restored, &error));
    QVERIFY(ChannelPackageCodec::decode(payload, ProjectPackageImportMode::ProjectImport,
                                        {}, &restored, &error));
    QVERIFY(!restored.enabled);
    QVERIFY(!restored.iec104Client);
    QCOMPARE(restored.nodeId, QStringLiteral("unassigned"));
    QCOMPARE(restored.rowVersion, quint64{1});
    ReferenceRewriteMap rewrites;
    QVERIFY(rewrites.add(QStringLiteral("project"), source.projectId, QStringLiteral("project-b")));
    QVERIFY(rewrites.add(QStringLiteral("projectRevision"), source.revisionId, QStringLiteral("revision-b")));
    QVERIFY(rewrites.add(QStringLiteral("channel"), source.channelId, QStringLiteral("channel-b")));
    QVERIFY(ChannelPackageCodec::decode(payload, ProjectPackageImportMode::Clone,
                                        rewrites, &restored, &error));
    QCOMPARE(restored.projectId, QStringLiteral("project-b"));
    QCOMPARE(restored.revisionId, QStringLiteral("revision-b"));
    QCOMPARE(restored.channelId, QStringLiteral("channel-b"));
    QVERIFY(!restored.enabled);
    QVERIFY(!restored.iec104Client);
    QCOMPARE(restored.nodeId, QStringLiteral("unassigned"));
    QVERIFY(!ChannelPackageCodec::decode(payload, ProjectPackageImportMode::Clone,
                                         {}, &restored, &error));
    const QByteArray sanitized = ChannelPackageCodec::encode(
        source, PackageCoverage::SanitizedTemplate);
    QVERIFY(!sanitized.contains(QByteArrayLiteral("192.0.2.4")));
    QVERIFY2(ChannelPackageCodec::decode(
                 sanitized, ProjectPackageImportMode::BackupRestore, {},
                 &restored, &error), qPrintable(error));
    QVERIFY(!restored.iec104Client);
    QVERIFY(!restored.enabled);
    QCOMPARE(restored.nodeId, QStringLiteral("unassigned"));
    PackageParticipantRegistry registry;
    QVERIFY(registry.add(ProjectPackageCodec::descriptor()));
    QVERIFY(registry.add(ProjectRevisionPackageCodec::descriptor()));
    QVERIFY(registry.add(ChannelPackageCodec::descriptor()));
    QVector<PackageParticipantDescriptor> ordered;
    QVERIFY(registry.resolveOrder(PackageCoverage::FullBackup, &ordered));
    QCOMPARE(ordered.back().participantId, QStringLiteral("project.channels"));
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

void TestPackageFoundation::productionRegistryIsCompleteAndAtomic()
{
    PackageParticipantRegistry registry;
    QString error;
    QVERIFY2(registerProductionPackageParticipants(&registry, &error), qPrintable(error));
    QCOMPARE(registry.descriptors().size(), qsizetype(74));
    QVector<PackageParticipantDescriptor> ordered;
    QVERIFY2(registry.resolveOrder(PackageCoverage::FullBackup, &ordered, &error), qPrintable(error));
    QCOMPARE(ordered.size(), qsizetype(74));
    QSet<QString> seen;
    for (const auto &descriptor : ordered) {
        QVERIFY(!seen.contains(descriptor.participantId));
        for (const auto &dependency : descriptor.dependencies) QVERIFY(seen.contains(dependency));
        seen.insert(descriptor.participantId);
    }
    QVERIFY(seen.contains(QStringLiteral("event.inputStreamCheckpoints")));
    QVERIFY(seen.contains(QStringLiteral("equipment.pointAssignments")));
    QVERIFY(seen.contains(QStringLiteral("equipment.scopeSecurity")));
    QVERIFY(seen.contains(QStringLiteral("equipment.scopePlans")));
    QVERIFY(seen.contains(QStringLiteral("equipment.scopeOperations")));
    for(const auto &id:{"project.calculationConfiguration","project.calculationOperations","alarm.recoveryObservationStreams",
        "alarm.recoveryObservations","alarm.recoveryObservationBoundaries","alarm.recoveryObservationOperations",
        "alarm.recoveryObservationInstallations","history.retention","history.calculatedSamples",
        "project.publicationBatches","project.publicationBatchNodes","project.publicationBatchOperations",
        "alarm.observationMonoHeads","alarm.observationMonoBoundaries","history.retentionTasks",
        "statistics.runs","statistics.batches","statistics.intervals","statistics.edges","statistics.totals"})
        QVERIFY2(seen.contains(QString::fromLatin1(id)),id);
    QVERIFY(!registerProductionPackageParticipants(&registry, &error));
    QCOMPARE(registry.descriptors().size(), qsizetype(74));
    QVERIFY(registry.resolveOrder(PackageCoverage::FullProject, &ordered, &error));
    for (const auto &descriptor : ordered) { QVERIFY(descriptor.coverage.contains(PackageCoverage::FullProject)); QVERIFY(!descriptor.participantId.startsWith(u"statistics.")); }
}

void TestPackageFoundation::instanceManifestRoundTripsExactSnapshotsAndZeroParticipants()
{
    PackageParticipantRegistry registry;
    QVERIFY(registerProductionPackageParticipants(&registry));
    const auto source = validInstanceManifest();
    PackageManifest decoded;
    QString error;
    const auto encoded = PackageManifestCodec::encode(source);
    QVERIFY2(PackageManifestCodec::decode(encoded, {}, &decoded, &error), qPrintable(error));
    QCOMPARE(decoded.scope, PackageScope::Instance);
    QCOMPARE(decoded.formatVersion, quint32(2));
    QCOMPARE(decoded.projects.first().projectRowVersion, quint64(9007199254740993ULL));
    QCOMPARE(decoded.projects.first().revisions.first().rowVersion, std::numeric_limits<quint64>::max());
    QCOMPARE(decoded.identitySnapshot.accountCount, quint64(1));
    QCOMPARE(decoded.sourceSchemaVersion, quint32(30));
    QCOMPARE(decoded.externalSecretRefs, QStringList{QStringLiteral("identity.password.pepper.v1")});
    const auto report = PackageManifestValidator::validate(decoded, registry);
    QVERIFY2(report.isValid(), qPrintable(report.errors.join(u';')));
    QCOMPARE(report.totalRecords, quint64(3));
    QCOMPARE(decoded.entries.size(), qsizetype(31));
    QCOMPARE(PackageManifestCodec::encode(decoded), encoded);
}

void TestPackageFoundation::sourceMigrationVersionGatesNewCompleteBackupParticipants()
{
    PackageParticipantRegistry registry; QVERIFY(registerProductionPackageParticipants(&registry));
    auto old = validInstanceManifest(30);
    QCOMPARE(old.modules.size(), qsizetype(31));
    PackageManifest decoded; QString error;
    QVERIFY(PackageManifestCodec::decode(PackageManifestCodec::encode(old), {}, &decoded, &error));
    QVERIFY2(PackageManifestValidator::validate(decoded, registry).isValid(), qPrintable(error));
    auto incompleteNew = old; incompleteNew.sourceSchemaVersion = 31;
    QVERIFY(!PackageManifestValidator::validate(incompleteNew, registry).isValid());
    auto current = validInstanceManifest(31);
    QCOMPARE(current.modules.size(), qsizetype(32));
    const auto report = PackageManifestValidator::validate(current, registry);
    QVERIFY2(report.isValid(), qPrintable(report.errors.join(u';')));
    QCOMPARE(current.entries.last().participantId, QStringLiteral("project.packageJobs"));
    QCOMPARE(current.entries.last().recordCount, quint64(0));
    current.sourceSchemaVersion = 30;
    QVERIFY(!PackageManifestValidator::validate(current, registry).isValid());
    auto missingIsolation = validInstanceManifest(31); missingIsolation.sourceSchemaVersion = 32;
    QVERIFY(!PackageManifestValidator::validate(missingIsolation, registry).isValid());
    auto withIsolation = validInstanceManifest(32);
    QCOMPARE(withIsolation.modules.size(), qsizetype(33));
    QVERIFY(PackageManifestValidator::validate(withIsolation, registry).isValid());
    withIsolation.sourceSchemaVersion = 31;
    QVERIFY(!PackageManifestValidator::validate(withIsolation, registry).isValid());
    auto withControlRecovery=validInstanceManifest(36);
    QCOMPARE(withControlRecovery.modules.size(),qsizetype(36));
    QVERIFY(PackageManifestValidator::validate(withControlRecovery,registry).isValid());
    auto incomplete36=validInstanceManifest(35);incomplete36.sourceSchemaVersion=36;
    QVERIFY(!PackageManifestValidator::validate(incomplete36,registry).isValid());
}

void TestPackageFoundation::forwardNodeBackupRetainsEvidenceButDoesNotRestoreTrust()
{
    using powercommscada::project::ForwardNodePackageCodec;
    const QJsonObject credential{{"schemaVersion",1},{"nodeId","node-1"},{"machineIdentityId","machine-1"},
        {"certificateSha256",QString(64,'a')},{"enabled",true},{"managed",true},{"rowVersion","42"},
        {"authzVersion","13"},{"createdAt","2026-11-03T12:00:00.123456Z"},{"updatedAt","2026-11-03T12:00:01.654321Z"}};
    const QJsonObject grant{{"schemaVersion",1},{"nodeId","node-1"},{"projectId","project-a"},
        {"enabled",true},{"rowVersion","7"},{"createdAt","2026-11-03T12:00:00.123456Z"},{"updatedAt","2026-11-03T12:00:01.654321Z"}};
    for(const auto &entry:QVector<QPair<QString,QJsonObject>>{{"credentials",credential},{"projectGrants",grant}}){
        const auto bytes=QJsonDocument(entry.second).toJson(QJsonDocument::Compact);
        std::optional<QJsonObject> restored;
        QVERIFY(ForwardNodePackageCodec::decode(entry.first,bytes,ProjectPackageImportMode::BackupRestore,&restored));
        QVERIFY(restored); QCOMPARE(restored->value("enabled").toBool(),false);
        QCOMPARE(restored->value("createdAt"),entry.second.value("createdAt"));
        QVERIFY(ForwardNodePackageCodec::decode(entry.first,bytes,ProjectPackageImportMode::Clone,&restored));
        QVERIFY(!restored);
        auto broken=entry.second;broken["rowVersion"]="0";
        QVERIFY(!ForwardNodePackageCodec::decode(entry.first,QJsonDocument(broken).toJson(QJsonDocument::Compact),ProjectPackageImportMode::BackupRestore,&restored));
    }
    auto bad=credential;bad["certificateSha256"]=QString(64,'A');std::optional<QJsonObject> out;
    QVERIFY(!ForwardNodePackageCodec::decode(u"credentials",QJsonDocument(bad).toJson(QJsonDocument::Compact),ProjectPackageImportMode::BackupRestore,&out));
    PackageParticipantRegistry registry;QVERIFY(registerProductionPackageParticipants(&registry));
    auto old=validInstanceManifest(51);old.sourceSchemaVersion=52;
    QVERIFY(!PackageManifestValidator::validate(old,registry).isValid());
    const auto current=validInstanceManifest(52);
    QVERIFY(PackageManifestValidator::validate(current,registry).isValid());
}

void TestPackageFoundation::instanceManifestRejectsIncompleteAndMismatchedClaims()
{
    PackageParticipantRegistry registry;
    QVERIFY(registerProductionPackageParticipants(&registry));
    const auto rejected = [&](const PackageManifest &manifest) {
        return !PackageManifestValidator::validate(manifest, registry).isValid();
    };
    auto candidate = validInstanceManifest();
    candidate.modules.removeLast(); QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.entries.removeLast(); QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.modules.last().required = false; QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.watermarks.removeLast(); QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.identitySnapshot.accountCount = 2; QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.projectId = "project-a"; QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.packageType = PackageCoverage::FullProject; QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.security.encrypted = false; QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.security.algorithm = "unverified"; QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.projects.first().activeRevisionId = "unlisted"; QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.projects.append(candidate.projects.first()); QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.modules.last().schemaVersion = 999; QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.modules.append({"unknown.required", 1, true}); QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.entries.last().sha256 = QByteArray(64, '0'); QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.watermarks.last().recordCount = 1; QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.watermarks.last().contentSha256 = QByteArray(64, '0'); QVERIFY(rejected(candidate));
    candidate = validInstanceManifest();
    for (auto &watermark : candidate.watermarks)
        if (watermark.participantId == u"identity.accounts") watermark.contentSha256 = QByteArray(64, '0');
    QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.sourceSchemaVersion = 0; QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.externalSecretRefs.append(candidate.externalSecretRefs.first()); QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.externalSecretRefs = {QStringLiteral("secret bytes\n")}; QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.producerVersion = QString(65, u'x'); QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.producerVersion = QStringLiteral(" \n"); QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.security.keyReference = QString(257, u'x'); QVERIFY(rejected(candidate));
    candidate = validInstanceManifest(); candidate.security.keyReference = QStringLiteral(" \n"); QVERIFY(rejected(candidate));
    PackageParticipantRegistry subset;
    QVERIFY(subset.add(ProjectPackageCodec::descriptor()));
    QVERIFY(!PackageManifestValidator::validate(validInstanceManifest(), subset).isValid());
}

void TestPackageFoundation::legacyManifestCannotClaimInstanceScope()
{
    auto source = validManifest(QByteArrayLiteral("record"));
    PackageManifest decoded;
    QString error;
    QVERIFY(PackageManifestCodec::decode(PackageManifestCodec::encode(source), {}, &decoded));
    QCOMPARE(decoded.formatVersion, quint32(1));
    QCOMPARE(decoded.scope, PackageScope::Project);
    source.scope = PackageScope::Instance;
    QVERIFY(!PackageManifestCodec::decode(PackageManifestCodec::encode(source), {}, &decoded, &error));
    QVERIFY(error.contains(QStringLiteral("旧格式")));
    PackageParticipantRegistry registry;
    QVERIFY(registry.add(ProjectPackageCodec::descriptor()));
    QVERIFY(!PackageManifestValidator::validate(source, registry).isValid());
    auto wire = QJsonDocument::fromJson(PackageManifestCodec::encode(validManifest(QByteArrayLiteral("record")))).object();
    wire.insert("projects", QJsonArray{});
    QVERIFY(!PackageManifestCodec::decode(QJsonDocument(wire).toJson(), {}, &decoded));
}

void TestPackageFoundation::manifestRejectsMalformedFieldsAndCanonicalCounts()
{
    const auto source = QJsonDocument::fromJson(PackageManifestCodec::encode(validInstanceManifest())).object();
    PackageManifest decoded;
    const auto rejected = [&](const QJsonObject &wire) {
        return !PackageManifestCodec::decode(QJsonDocument(wire).toJson(), {}, &decoded);
    };
    auto wire = source; wire.insert("formatVersion", 2.5); QVERIFY(rejected(wire));
    wire = source; auto security = wire["security"].toObject(); security["encrypted"] = "true";
    wire["security"] = security; QVERIFY(rejected(wire));
    wire = source; auto modules = wire["modules"].toArray(); auto module = modules.first().toObject();
    module["required"] = "true"; modules[0] = module; wire["modules"] = modules; QVERIFY(rejected(wire));
    wire = source; auto entries = wire["entries"].toArray(); auto entry = entries.first().toObject();
    entry["recordCount"] = "01"; entries[0] = entry; wire["entries"] = entries; QVERIFY(rejected(wire));
    wire = source; auto projects = wire["projects"].toArray(); auto project = projects.first().toObject();
    project["projectRowVersion"] = 1; projects[0] = project; wire["projects"] = projects; QVERIFY(rejected(wire));
    wire = source; auto identity = wire["identitySnapshot"].toObject(); identity["accountCount"] = "18446744073709551616";
    wire["identitySnapshot"] = identity; QVERIFY(rejected(wire));
    wire = source; wire.insert("unexpected", false); QVERIFY(rejected(wire));
    wire = source; wire.insert("sourceSchemaVersion", "30"); QVERIFY(rejected(wire));
    wire = source; wire.insert("sourceSchemaVersion", 1.5); QVERIFY(rejected(wire));
    wire = source; wire.insert("externalSecretRefs", QJsonArray{true}); QVERIFY(rejected(wire));
}

void TestPackageFoundation::watermarkIdentityIncludesNodeAndCountsMatch()
{
    PackageParticipantRegistry registry;
    QVERIFY(registerProductionPackageParticipants(&registry));
    auto manifest = validInstanceManifest();
    const QString id("event.inputStreamCheckpoints");
    const auto hash = QCryptographicHash::hash(QByteArrayLiteral("records"), QCryptographicHash::Sha256).toHex();
    for (auto &entry : manifest.entries) if (entry.participantId == id) {
        entry.recordCount = 2; entry.uncompressedBytes = 7; entry.sha256 = hash;
    }
    for (qsizetype i = 0; i < manifest.watermarks.size(); ++i)
        if (manifest.watermarks.at(i).participantId == id) { manifest.watermarks.removeAt(i); break; }
    manifest.watermarks.append({id, "project-a", "node-a", "stream-a", 9007199254740993ULL, 1, hash});
    manifest.watermarks.append({id, "project-a", "node-b", "stream-a", 2, 1, hash});
    const auto report = PackageManifestValidator::validate(manifest, registry);
    QVERIFY2(report.isValid(), qPrintable(report.errors.join(u';')));
    PackageManifest decoded;
    QVERIFY(PackageManifestCodec::decode(PackageManifestCodec::encode(manifest), {}, &decoded));
    QCOMPARE(decoded.watermarks.at(decoded.watermarks.size() - 2).nextSequence, quint64(9007199254740993ULL));
    manifest.watermarks.last().nodeId = "node-a";
    QVERIFY(!PackageManifestValidator::validate(manifest, registry).isValid());
    manifest.watermarks.last().nodeId = "node-b"; manifest.watermarks.last().projectId = "outside";
    QVERIFY(!PackageManifestValidator::validate(manifest, registry).isValid());
}

void TestPackageFoundation::inheritedAuthorizationVersionRejectsOldConsumers()
{
    PackageParticipantRegistry current;QVERIFY(registerProductionPackageParticipants(&current));
    auto modern=validInstanceManifest(37);auto old=validInstanceManifest(36);
    auto identityVersion=[](const auto &manifest){for(const auto &module:manifest.modules)if(module.participantId==u"identity.authorization")return module.schemaVersion;return quint32(0);};
    QCOMPARE(identityVersion(modern),quint32(3));QCOMPARE(identityVersion(old),quint32(2));
    auto report=PackageManifestValidator::validate(modern,current);QVERIFY2(report.isValid(),qPrintable(report.errors.join(u';')));
    QVERIFY(PackageManifestValidator::validate(old,current).isValid());
    PackageParticipantRegistry legacy;
    for(auto descriptor:productionPackageParticipantDescriptors()){if(descriptor.participantId==u"identity.authorization")descriptor.schemaVersion=2;QVERIFY(legacy.add(descriptor));}
    QVERIFY(!PackageManifestValidator::validate(modern,legacy).isValid());
    for(auto &module:modern.modules)if(module.participantId==u"identity.authorization")module.schemaVersion=2;
    QVERIFY(!PackageManifestValidator::validate(modern,current).isValid());
    for(auto &module:old.modules)if(module.participantId==u"identity.authorization")module.schemaVersion=3;
    QVERIFY(!PackageManifestValidator::validate(old,current).isValid());
}

QTEST_APPLESS_MAIN(TestPackageFoundation)

#include "test_package_foundation.moc"
