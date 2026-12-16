#include "powercommscada/project/PublicationPreparationGate.h"
#include "powercommscada/integration/forward/RuntimeModelBuilder.h"

#include <QCryptographicHash>
#include <QTest>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>

using namespace powercommscada;

namespace {
const QDateTime now = QDateTime::fromString(
    QStringLiteral("2026-09-24T12:00:00.000Z"), Qt::ISODateWithMs);

project::CurrentPublicationSource source()
{
    project::CurrentPublicationSource result;
    result.task.publicationId = QStringLiteral("publication-1");
    result.task.projectId = QStringLiteral("project-1");
    result.task.revisionId = QStringLiteral("revision-1");
    result.task.nodeId = QStringLiteral("node-1");
    result.task.initiatedBy = QStringLiteral("user-1");
    result.task.sourceRowVersion = 4;
    result.task.artifactRowVersion = 2;
    result.task.activationRequired = true;
    result.task.createdAtUtc = now.addSecs(-60);
    result.task.updatedAtUtc = result.task.createdAtUtc;
    result.artifact.projectId = result.task.projectId;
    result.artifact.revisionId = result.task.revisionId;
    result.artifact.nodeId = result.task.nodeId;
    result.artifact.sourceRowVersion = 4;
    result.artifact.rowVersion = 2;
    result.artifact.modelJson = QByteArrayLiteral("{\"schemaVersion\":6,\"channels\":[]}");
    result.artifact.modelSha256 = QCryptographicHash::hash(
        result.artifact.modelJson, QCryptographicHash::Sha256).toHex();
    result.artifact.createdAtUtc = now.addSecs(-60);
    result.artifact.updatedAtUtc = result.artifact.createdAtUtc;
    result.task.modelSha256 = result.artifact.modelSha256;
    result.projectRowVersion = 3;
    result.revisionRowVersion = 4;
    return result;
}

class FakeTasks final : public project::IPublicationTaskRepository
{
public:
    project::CurrentPublicationSource current = source();
    int reads = 0;
    bool stampValid = true;
    QByteArray witnessedPumpModel;
    void rememberPumpObservationCapability(QStringView, QByteArrayView model) override
    { witnessedPumpModel = model.toByteArray(); }

    persistence::DbResult<project::PublicationRecoverySummary>
    reconcileInterrupted() override
    { return persistence::DbResult<project::PublicationRecoverySummary>::success({}); }

    persistence::DbResult<QHash<QString, QString>> activeRevisions(
        const QSet<QString> &) override
    { return persistence::DbResult<QHash<QString, QString>>::success({}); }

    persistence::DbResult<project::PublicationTask> createPending(
        QStringView, const project::NodeRuntimeArtifact &, QStringView,
        QStringView, bool) override
    { return persistence::DbResult<project::PublicationTask>::failure({}); }
    persistence::DbResult<project::PublicationTask> createPendingFromStored(
        const project::PublicationTaskCreationRequest &, QStringView) override
    { return persistence::DbResult<project::PublicationTask>::failure({}); }
    persistence::DbResult<std::optional<project::PublicationTask>> find(
        QStringView id) override
    {
        if (id != current.task.publicationId)
            return persistence::DbResult<std::optional<project::PublicationTask>>::success(std::nullopt);
        return persistence::DbResult<std::optional<project::PublicationTask>>::success(current.task);
    }
    persistence::DbResult<void> verifyBundleStamp(const project::PublicationBundleStamp &stamp) override
    {
        const auto &task = current.task;
        if (!stampValid || !current.runtimeBundle || stamp.publicationId != task.publicationId
            || stamp.taskStatus != task.status || stamp.taskRowVersion != task.rowVersion
            || stamp.projectRowVersion != current.projectRowVersion
            || stamp.sourceRowVersion != current.revisionRowVersion
            || stamp.artifactRowVersion != current.runtimeBundle->rowVersion
            || stamp.manifestSha256 != task.modelSha256
            || stamp.planSha256 != current.runtimeBundle->bundle.manifest.planSha256)
            return persistence::DbResult<void>::failure({persistence::DbErrorCode::Conflict, {}, QStringLiteral("STAMP_CHANGED"), false});
        return persistence::DbResult<void>::success();
    }
    persistence::DbResult<project::PublicationTask> expire(
        QStringView, quint64) override
    { return persistence::DbResult<project::PublicationTask>::failure({}); }
    persistence::DbResult<project::PublicationTask> transition(
        QStringView, project::PublicationTaskStatus,
        project::PublicationTaskStatus, quint64) override
    { return persistence::DbResult<project::PublicationTask>::failure({}); }
    persistence::DbResult<project::PublicationTask> commitAppliedSingleNode(
        QStringView, quint64, quint64, QStringView) override
    { return persistence::DbResult<project::PublicationTask>::failure({}); }
    persistence::DbResult<project::CurrentPublicationSource> loadCurrentSource(
        QStringView id, project::PublicationTaskStatus =
            project::PublicationTaskStatus::PendingAuthorization) override
    {
        ++reads;
        if (id != current.task.publicationId)
            return persistence::DbResult<project::CurrentPublicationSource>::failure(
                {persistence::DbErrorCode::NotFound, {}, {}, false});
        return persistence::DbResult<project::CurrentPublicationSource>::success(current);
    }
    persistence::DbResult<project::CurrentPublicationSource> loadCurrentSourceBounded(
        QStringView id, project::PublicationTaskStatus status,
        const PowerComm::ForwardWire::RuntimeBundleBudget &budget) override
    {
        auto lease = budget.tryAcquire(PowerComm::ForwardWire::RuntimeBundleBudget::MaximumBytes);
        if (!lease)
            return persistence::DbResult<project::CurrentPublicationSource>::failure(
                {persistence::DbErrorCode::Unavailable, {}, QStringLiteral("BUDGET_EXHAUSTED"), false});
        auto loaded = loadCurrentSource(id, status);
        if (!loaded) return loaded;
        auto result = loaded.value();
        if (result.runtimeBundle)
            result.runtimeBundle->publicationLease = std::move(lease);
        return persistence::DbResult<project::CurrentPublicationSource>::success(std::move(result));
    }
    persistence::DbResult<project::CurrentPublicationSource> loadCurrentLegacyDispatchSource(
        QStringView id, project::PublicationTaskStatus status) override
    {
        if (current.runtimeBundle)
            return persistence::DbResult<project::CurrentPublicationSource>::failure({
                persistence::DbErrorCode::Unavailable, {}, QStringLiteral("PUBLICATION_BUNDLE_NOT_READY"), false});
        return loadCurrentSource(id,status);
    }
    persistence::DbResult<project::CurrentPublicationSource> loadReconciliationSourceBounded(
        QStringView id, const PowerComm::ForwardWire::RuntimeBundleBudget &budget) override
    { return loadCurrentSourceBounded(id,project::PublicationTaskStatus::ActualUnknown,budget); }
};

identity::CurrentSessionResult session()
{
    identity::UserAccount user;
    user.userId = QStringLiteral("user-1");
    user.username = QStringLiteral("operator");
    user.normalizedUsername = QStringLiteral("operator");
    user.displayName = QStringLiteral("Operator");
    user.authzVersion = 3;
    const auto issued = identity::SessionTokenService{}.issue(user, now.addSecs(-60));
    Q_ASSERT(issued);
    identity::CurrentSessionSuccess success;
    success.user = user;
    success.session = issued->record;
    success.authorization.authzVersion = 3;
    identity::RoleBinding binding;
    binding.subjectId = user.userId;
    binding.roleId = QStringLiteral("publisher");
    binding.projectId = QStringLiteral("project-1");
    binding.scopeType = identity::ScopeType::Project;
    binding.scopeId = QStringLiteral("project-1");
    binding.permissions = {QStringLiteral("project.publish"),
                           QStringLiteral("project.activate")};
    success.authorization.bindings.append(binding);
    return {identity::CurrentSessionOutcome::Success,
            identity::CurrentSessionDiagnostic::None, std::move(success), now};
}

integration::forward_::ForwardWelcome nodeSession()
{
    integration::forward_::ForwardWelcome result;
    result.nodeId = QStringLiteral("node-1");
    result.instanceId = QStringLiteral("instance-1");
    result.sessionEpoch = 3;
    result.negotiatedCapabilities.insert(QStringLiteral("pointSnapshotCompactV2"));
    result.maxBatchBytes = 4096;
    result.expectedConfigRevisions.insert(QStringLiteral("project-1"),
                                           QString{});
    return result;
}

const QSet<QString> capabilities{QStringLiteral("configFirstApply"), QStringLiteral("pointSnapshotCompactV2")};

class AcceptModel final : public integration::forward_::IRuntimeModelValidator
{
public:
    integration::forward_::RuntimeModelValidation validate(
        QByteArrayView) const override
    { return {true, {}}; }
};
} // namespace

class TestPublicationPreparationGate : public QObject
{
    Q_OBJECT
private slots:
    void pointDependencyCapabilityBindsPreparedPublication(){
        FakeTasks tasks;project::PublicationPreparationGate gate(tasks);auto node=nodeSession();auto declared=capabilities;
        auto legacy=gate.authorize(u"publication-1",session(),node,declared,now);QVERIFY(legacy);QVERIFY(!legacy.value().publication.requiredCapabilities.contains("pointDependencyIsolationV1"));
        node.negotiatedCapabilities.insert("pointDependencyIsolationV1");
        QVERIFY(!gate.authorize(u"publication-1",session(),node,declared,now));
        declared.insert("pointDependencyIsolationV1");auto current=gate.authorize(u"publication-1",session(),node,declared,now);QVERIFY(current);
        QVERIFY(current.value().publication.requiredCapabilities.contains("pointDependencyIsolationV1"));
    }
    void pumpStatisticsRequiresActualV2BeforeAuthorization();
    void acceptsCurrentSourceAndSession();
    void derivedModelRequiresBothDeclaredAndNegotiatedCapability();
    void ev8000ModelRequiresBothDeclaredAndNegotiatedCapability();
    void combinedModelRequiresEveryCapability();
    void validatedModelMatchesBytesAndClearsOnFailure();
    void reconciliationRequiresCurrentPermissionAndCapability();
    void requiresReplacementCapabilityAtEveryPhase();
    void rejectsChangedSessionAndPermissions();
    void rejectsNodeAndSourceChanges();
    void bundleRequiresExactSourceAndNegotiatedCapabilities();
    void extendedBundleRequiresCompactCapability();
    void legacyRequiresNegotiatedCompactSnapshotAtAnySize();
};

void TestPublicationPreparationGate::validatedModelMatchesBytesAndClearsOnFailure()
{
    auto artifact = source().artifact;
    QJsonObject decoded{{QStringLiteral("stale"), true}};
    QVERIFY(project::validateNodeRuntimeArtifact(artifact, nullptr, &decoded));
    QCOMPARE(decoded, QJsonDocument::fromJson(artifact.modelJson).object());
    artifact.modelJson.append(' '); // Keep the old digest: the actual bytes changed.
    QVERIFY(!project::validateNodeRuntimeArtifact(artifact, nullptr, &decoded));
    QVERIFY(decoded.isEmpty());
}

void TestPublicationPreparationGate::legacyRequiresNegotiatedCompactSnapshotAtAnySize()
{
    for (const int count : {1, 4097}) {
        FakeTasks tasks;QJsonArray bindings;
        for(int i=0;i<count;++i)bindings.append(QJsonObject{{"enabled",true},{"mode",0}});
        tasks.current.artifact.modelJson=QJsonDocument(QJsonObject{{"schemaVersion",6},{"bindings",bindings}}).toJson(QJsonDocument::Compact);
        tasks.current.artifact.modelSha256=QCryptographicHash::hash(tasks.current.artifact.modelJson,QCryptographicHash::Sha256).toHex();
        tasks.current.task.modelSha256=tasks.current.artifact.modelSha256;
        project::PublicationPreparationGate gate(tasks);auto node=nodeSession();auto declared=capabilities;
        declared.remove("pointSnapshotCompactV2");node.negotiatedCapabilities.remove("pointSnapshotCompactV2");
        auto result=gate.authorize(u"publication-1",session(),node,declared,now);QVERIFY(!result);
        QCOMPARE(result.error().diagnosticCode,QStringLiteral("PUBLICATION_NODE_COMPACT_SNAPSHOT_REQUIRED"));
        declared.insert("pointSnapshotCompactV2");QVERIFY(!gate.authorize(u"publication-1",session(),node,declared,now));
        node.negotiatedCapabilities.insert("pointSnapshotCompactV2");result=gate.authorize(u"publication-1",session(),node,declared,now);
        QVERIFY(result);QVERIFY(result.value().publication.requiredCapabilities.contains("pointSnapshotCompactV2"));
    }
}

void TestPublicationPreparationGate::extendedBundleRequiresCompactCapability()
{
    using namespace integration::forward_;
    using namespace PowerComm::ForwardWire;
    RuntimeModelSource model;model.projectId="project-1";
    RuntimeIec104ChannelSource channel;channel.channelId="channel-1";channel.name=channel.channelId;
    channel.nodeId="node-1";channel.protocolId="iec104";channel.enabled=channel.configured=channel.acquisitionRole=true;
    channel.remoteAddress="127.0.0.1";channel.port=2404;channel.commonAddress=1;channel.stationTimeZone="UTC";model.channels.append(channel);
    RuntimePointSource point;point.pointId="point-1";point.name=point.pointId;point.type=RuntimePointType::SinglePoint;
    point.inputs.append({"binding-1",channel.channelId,1,1,true});model.points.append(point);
    FrameworkAppRuntimeModelBuilder builder;QString why;
    auto bundle=builder.buildRealtimeBundle(model,u"revision-1",4,u"node-1",nullptr,&why,100000);QVERIFY2(bundle,qPrintable(why));
    auto plan=builder.validatedBundlePlan(*bundle,&why);QVERIFY2(plan,qPrintable(why));QCOMPARE(bundle->manifest.schemaVersion,2);
    FakeTasks tasks;tasks.current.artifact={};tasks.current.runtimeBundle=project::RuntimeBundleArtifact{*bundle,*plan,2};
    tasks.current.task.modelSha256=QCryptographicHash::hash(encodeRuntimeBundleManifest(bundle->manifest),QCryptographicHash::Sha256).toHex();
    RuntimeBundleBudget budget(RuntimeBundleBudget::MaximumBytes);project::PublicationPreparationGate gate(tasks,true,&budget);
    auto declared=capabilities;declared.remove("pointSnapshotCompactV2");declared.unite({"runtimeBundleV1","partitionedPointStreamV1"});auto node=nodeSession();node.negotiatedCapabilities=declared;
    QVERIFY(!gate.authorize(u"publication-1",session(),node,declared,now));
    declared.insert("pointSnapshotCompactV2");QVERIFY(!gate.authorize(u"publication-1",session(),node,declared,now));
    node.negotiatedCapabilities=declared;
    auto approved=gate.authorize(u"publication-1",session(),node,declared,now);QVERIFY(approved);
    QVERIFY(approved.value().publication.requiredCapabilities.contains("pointSnapshotCompactV2"));
    AcceptModel validator;project::ForwardPublicationWorkflow workflow(validator);integration::forward_::PrepareForwardConfig prepare;
    auto missing=approved.value().publication;missing.requiredCapabilities.remove("pointSnapshotCompactV2");
    QVERIFY(!workflow.begin(missing,node,approved.value().authorization,&prepare));
    QVERIFY(workflow.begin(approved.value().publication,node,approved.value().authorization,&prepare));

    bundle->manifest.iec104ControlInventory=QJsonObject{{"schemaVersion",1},{"rows",QJsonArray{
        QJsonObject{{"destinationId","out-1"},{"targetId","control-1"},{"action","close"},
            {"upstreamCa",1},{"upstreamIoa",100},{"channelId","channel-1"},{"downstreamCa",1},
            {"downstreamIoa",10},{"downstreamMode","direct"}}}}};
    tasks.current.runtimeBundle=project::RuntimeBundleArtifact{*bundle,*plan,2};
    tasks.current.task.modelSha256=QCryptographicHash::hash(encodeRuntimeBundleManifest(bundle->manifest),QCryptographicHash::Sha256).toHex();
    RuntimeBundleBudget inventoryBudget(RuntimeBundleBudget::MaximumBytes);
    project::PublicationPreparationGate inventoryGate(tasks,true,&inventoryBudget);
    const auto deniedInventory=inventoryGate.authorize(u"publication-1",session(),node,declared,now);
    QVERIFY(!deniedInventory);QCOMPARE(deniedInventory.error().diagnosticCode,QString("PUBLICATION_NODE_IEC104_CONTROL_INVENTORY_REQUIRED"));
    declared.insert("iec104ControlInventoryV1");
    QVERIFY(!inventoryGate.authorize(u"publication-1",session(),node,declared,now));
    node.negotiatedCapabilities=declared;
    auto inventoryApproved=inventoryGate.authorize(u"publication-1",session(),node,declared,now);
    QVERIFY2(inventoryApproved,inventoryApproved?"":qPrintable(inventoryApproved.error().diagnosticCode));
    QVERIFY(inventoryApproved.value().publication.requiredCapabilities.contains("iec104ControlInventoryV1"));
    project::ForwardPublicationWorkflow inventoryWorkflow(validator);
    auto missingInventory=inventoryApproved.value().publication;
    missingInventory.requiredCapabilities.remove("iec104ControlInventoryV1");
    QVERIFY(!inventoryWorkflow.begin(missingInventory,node,inventoryApproved.value().authorization,&prepare));
    QVERIFY(inventoryWorkflow.begin(inventoryApproved.value().publication,node,inventoryApproved.value().authorization,&prepare));
}

void TestPublicationPreparationGate::bundleRequiresExactSourceAndNegotiatedCapabilities()
{
    using namespace integration::forward_;
    using namespace PowerComm::ForwardWire;
    RuntimeModelSource model;
    model.projectId = QStringLiteral("project-1");
    RuntimeIec104ChannelSource channel;
    channel.channelId = QStringLiteral("channel-1"); channel.name = channel.channelId;
    channel.nodeId = QStringLiteral("node-1"); channel.protocolId = QStringLiteral("iec104");
    channel.enabled = channel.configured = channel.acquisitionRole = true;
    channel.remoteAddress = QStringLiteral("127.0.0.1"); channel.port = 2404;
    channel.commonAddress = 1; channel.stationTimeZone = QStringLiteral("UTC");
    model.channels.append(channel);
    RuntimePointSource point;
    point.pointId = QStringLiteral("point-1"); point.name = point.pointId;
    point.type = RuntimePointType::SinglePoint;
    point.inputs.append({QStringLiteral("binding-1"), channel.channelId, 1, 1, true});
    model.points.append(point);
    FrameworkAppRuntimeModelBuilder builder;
    QString why;
    auto bundle = builder.buildRealtimeBundle(model, u"revision-1", 4, u"node-1", nullptr, &why);
    QVERIFY2(bundle.has_value(), qPrintable(why));
    auto plan = builder.validatedBundlePlan(*bundle, &why);
    QVERIFY2(plan.has_value(), qPrintable(why));
    FakeTasks tasks;
    tasks.current.artifact = {};
    tasks.current.runtimeBundle = project::RuntimeBundleArtifact{*bundle, *plan, 2};
    tasks.current.task.modelSha256 = QCryptographicHash::hash(
        encodeRuntimeBundleManifest(bundle->manifest), QCryptographicHash::Sha256).toHex();
    project::PublicationPreparationGate closed(tasks);
    const auto blocked=closed.authorize(u"publication-1",session(),nodeSession(),capabilities,now);
    QVERIFY(!blocked);QCOMPARE(blocked.error().diagnosticCode,QString("PUBLICATION_BUNDLE_NOT_READY"));
    project::PublicationPreparationGate unbudgeted(tasks,true);
    QVERIFY(!unbudgeted.authorize(u"publication-1",session(),nodeSession(),capabilities,now));
    RuntimeBundleBudget budget(RuntimeBundleBudget::MaximumBytes);
    project::PublicationPreparationGate gate(tasks,true,&budget);
    auto node = nodeSession();
    auto declared = capabilities;
    declared.insert(QStringLiteral("runtimeBundleV1"));
    declared.insert(QStringLiteral("partitionedPointStreamV1"));
    auto recoveryCapabilities=declared;recoveryCapabilities.insert(QStringLiteral("configStateQuery"));
    auto recoveryNode=node;recoveryNode.negotiatedCapabilities=recoveryCapabilities;
    tasks.current.task.status=project::PublicationTaskStatus::ActualUnknown;
    const int beforeUnknownRead=tasks.reads;
    QVERIFY(!closed.authorize(u"publication-1",session(),recoveryNode,recoveryCapabilities,now,project::PublicationTaskStatus::ActualUnknown));
    QCOMPARE(tasks.reads,beforeUnknownRead);
    project::PublicationPreparationGate boundedRecovery(tasks,false,&budget);
    QVERIFY(boundedRecovery.authorize(u"publication-1",session(),recoveryNode,recoveryCapabilities,now,project::PublicationTaskStatus::ActualUnknown));
    tasks.current.task.status=project::PublicationTaskStatus::PendingAuthorization;
    QVERIFY(!gate.authorize(u"publication-1", session(), node, declared, now));
    node.negotiatedCapabilities = declared;
    QVERIFY(!gate.authorize(u"publication-1", session(), node, capabilities, now));
    auto approved = gate.authorize(u"publication-1", session(), node, declared, now);
    QVERIFY(approved);
    QVERIFY(approved.value().publication.runtimeBundle.has_value());
    QVERIFY(approved.value().publication.projectModelJson.isEmpty());
    {
        AcceptModel validator;
        project::ForwardPublicationWorkflow workflow(validator);
        integration::forward_::PrepareForwardConfig prepare;
        auto invalidNode = node;
        invalidNode.sessionEpoch = 0;
        QVERIFY(!workflow.begin(approved.value().publication, invalidNode,
                                approved.value().authorization, &prepare));
        QVERIFY(workflow.begin(approved.value().publication, node,
                               approved.value().authorization, &prepare));
        QCOMPARE(prepare.context.modelSha256, tasks.current.task.modelSha256);
        integration::forward_::ForwardConfigResult prepared;
        prepared.context = prepare.context;
        prepared.phase = integration::forward_::ForwardConfigPhase::Prepared;
        QVERIFY(workflow.receive(prepared));
        auto changed = approved.value().publication;
        changed.runtimeBundle->bundle.manifest.sourceRowVersion++;
        integration::forward_::ForwardConfigContext activate;
        QVERIFY(!workflow.reauthorizeAndActivate(changed, node,
                                                  approved.value().authorization, &activate));
        QVERIFY(workflow.reauthorizeAndActivate(approved.value().publication, node,
                                                approved.value().authorization, &activate));
        // A second preload cannot bypass the retained workflow reservation.
        QVERIFY(!gate.authorize(u"publication-1", session(), node, declared, now));
        QCOMPARE(budget.snapshot().leases, qsizetype(1));
        // Reauthorization rereads the task and checks its SQL version stamp,
        // without loading or reserving a second complete bundle.
        const int readsBeforeReuse = tasks.reads;
        tasks.current.task.status = project::PublicationTaskStatus::Activating;
        ++tasks.current.task.rowVersion;
        auto fresh = gate.authorize(u"publication-1", session(), node, declared, now,
                                    project::PublicationTaskStatus::Activating, &approved.value());
        QVERIFY(fresh);
        QCOMPARE(fresh.value().taskRowVersion, tasks.current.task.rowVersion);
        QCOMPARE(tasks.reads, readsBeforeReuse);
        tasks.stampValid = false;
        QVERIFY(!gate.authorize(u"publication-1", session(), node, declared, now,
                                project::PublicationTaskStatus::Activating, &approved.value()));
        tasks.stampValid = true;
        auto revoked = session();
        revoked.success->authorization.bindings.clear();
        QVERIFY(!gate.authorize(u"publication-1", revoked, node, declared, now,
                                project::PublicationTaskStatus::Activating, &approved.value()));
        RuntimeBundleBudget otherBudget(RuntimeBundleBudget::MaximumBytes);
        project::PublicationPreparationGate otherGate(tasks, true, &otherBudget);
        QVERIFY(!otherGate.authorize(u"publication-1", session(), node, declared, now,
                                     project::PublicationTaskStatus::Activating, &approved.value()));
    }
    approved = decltype(approved)::failure({});
    QCOMPARE(budget.snapshot().leases, qsizetype(0));
    tasks.current.task.status = project::PublicationTaskStatus::PendingAuthorization;
    tasks.current.runtimeBundle->bundle.blocks[0].append('!');
    QVERIFY(!gate.authorize(u"publication-1", session(), node, declared, now));
    tasks.current.runtimeBundle->bundle = *bundle;
    tasks.current.runtimeBundle->plan.partitions[0].points[0].pointId = QStringLiteral("other-point");
    QVERIFY(!gate.authorize(u"publication-1", session(), node, declared, now));
    tasks.current.runtimeBundle->plan = *plan;
    ++tasks.current.runtimeBundle->rowVersion;
    QVERIFY(!gate.authorize(u"publication-1", session(), node, declared, now));
}

void TestPublicationPreparationGate::ev8000ModelRequiresBothDeclaredAndNegotiatedCapability()
{
    FakeTasks tasks;auto json=QJsonDocument::fromJson(tasks.current.artifact.modelJson).object();json["ev8000Outputs"]=QJsonObject{{"schemaVersion",1}};tasks.current.artifact.modelJson=QJsonDocument(json).toJson(QJsonDocument::Compact);tasks.current.artifact.modelSha256=QCryptographicHash::hash(tasks.current.artifact.modelJson,QCryptographicHash::Sha256).toHex();tasks.current.task.modelSha256=tasks.current.artifact.modelSha256;
    project::PublicationPreparationGate gate(tasks);auto node=nodeSession();auto declared=capabilities;declared.insert("ev8000PointOutputV1");
    auto result=gate.authorize(QStringLiteral("publication-1"),session(),node,declared,now);QVERIFY(!result);QCOMPARE(result.error().diagnosticCode,QStringLiteral("PUBLICATION_NODE_EV8000_CAPABILITY_MISMATCH"));node.negotiatedCapabilities.insert("ev8000PointOutputV1");QVERIFY(!gate.authorize(QStringLiteral("publication-1"),session(),node,capabilities,now));result=gate.authorize(QStringLiteral("publication-1"),session(),node,declared,now);QVERIFY(result);QVERIFY(result.value().publication.requiredCapabilities.contains("ev8000PointOutputV1"));
}

void TestPublicationPreparationGate::derivedModelRequiresBothDeclaredAndNegotiatedCapability()
{
    FakeTasks tasks;auto json=QJsonDocument::fromJson(tasks.current.artifact.modelJson).object();json["scadaDerivedInputs"]=QJsonObject{{"schemaVersion",1}};tasks.current.artifact.modelJson=QJsonDocument(json).toJson(QJsonDocument::Compact);tasks.current.artifact.modelSha256=QCryptographicHash::hash(tasks.current.artifact.modelJson,QCryptographicHash::Sha256).toHex();tasks.current.task.modelSha256=tasks.current.artifact.modelSha256;
    project::PublicationPreparationGate gate(tasks);auto node=nodeSession();auto declared=capabilities;declared.insert("derivedPointInputV1");
    auto result=gate.authorize(QStringLiteral("publication-1"),session(),node,declared,now);QVERIFY(!result);QCOMPARE(result.error().diagnosticCode,QStringLiteral("PUBLICATION_NODE_DERIVED_CAPABILITY_MISMATCH"));node.negotiatedCapabilities.insert("derivedPointInputV1");QVERIFY(!gate.authorize(QStringLiteral("publication-1"),session(),node,capabilities,now));result=gate.authorize(QStringLiteral("publication-1"),session(),node,declared,now);QVERIFY(result);QVERIFY(result.value().publication.requiredCapabilities.contains("derivedPointInputV1"));
}

void TestPublicationPreparationGate::combinedModelRequiresEveryCapability()
{
    FakeTasks tasks;
    auto json = QJsonDocument::fromJson(tasks.current.artifact.modelJson).object();
    json["iec61850Resources"] = QJsonObject{{"schemaVersion", 1}};
    json["scadaDerivedInputs"] = QJsonObject{{"schemaVersion", 1}};
    json["ev8000Outputs"] = QJsonObject{{"schemaVersion", 1}};
    tasks.current.artifact.modelJson = QJsonDocument(json).toJson(QJsonDocument::Compact);
    tasks.current.artifact.modelSha256 = QCryptographicHash::hash(
        tasks.current.artifact.modelJson, QCryptographicHash::Sha256).toHex();
    tasks.current.task.modelSha256 = tasks.current.artifact.modelSha256;
    const QStringList required{"iec61850ResourcesV1", "iec61850DataV1",
                               "derivedPointInputV1", "ev8000PointOutputV1"};
    auto node = nodeSession();
    auto declared = capabilities;
    for (const auto &name : required) {
        node.negotiatedCapabilities.insert(name);
        declared.insert(name);
    }
    project::PublicationPreparationGate gate(tasks);
    for (const auto &name : required) {
        auto withoutDeclared = declared;
        withoutDeclared.remove(name);
        QVERIFY(!gate.authorize(u"publication-1", session(), node, withoutDeclared, now));
        auto withoutNegotiated = node;
        withoutNegotiated.negotiatedCapabilities.remove(name);
        QVERIFY(!gate.authorize(u"publication-1", session(), withoutNegotiated, declared, now));
    }
    const auto result = gate.authorize(u"publication-1", session(), node, declared, now);
    QVERIFY(result);
    for (const auto &name : required)
        QVERIFY(result.value().publication.requiredCapabilities.contains(name));
}

void TestPublicationPreparationGate::pumpStatisticsRequiresActualV2BeforeAuthorization()
{
    FakeTasks tasks;
    tasks.current.requiresPumpObservationV2 = true;
    tasks.current.task.activationRequired = false;
    tasks.current.task.expectedActualRevision = "base-revision";
    project::PublicationPreparationGate gate(tasks);
    const QString capability = QStringLiteral("recoveryObservationsV2");
    auto node = nodeSession();
    node.expectedConfigRevisions[tasks.current.task.projectId] = tasks.current.task.expectedActualRevision;
    const QSet<QString> required{"configReplace","pointSnapshotCompactV2"};
    auto declared = required;
    declared.insert(capability);
    auto checkMissing = [&](const auto &welcome, const auto &advertised) {
        const auto result = gate.authorize(u"publication-1",session(),welcome,advertised,now);
        QVERIFY(!result);
        QCOMPARE(result.error().diagnosticCode,QStringLiteral("PUMP_STATISTICS_NODE_OBSERVATION_V2_REQUIRED"));
        QVERIFY(tasks.witnessedPumpModel.isEmpty());
    };
    checkMissing(node,declared);
    node.negotiatedCapabilities.insert(capability);
    checkMissing(node,required);
    const auto allowed = gate.authorize(u"publication-1",session(),node,declared,now);
    QVERIFY(allowed);
    QVERIFY(allowed.value().publication.requiredCapabilities.contains(capability));
    QCOMPARE(tasks.witnessedPumpModel,tasks.current.artifact.modelSha256);
}

void TestPublicationPreparationGate::acceptsCurrentSourceAndSession()
{
    FakeTasks tasks;
    project::PublicationPreparationGate gate(tasks);
    const auto approved = gate.authorize(QStringLiteral("publication-1"),
        session(), nodeSession(), capabilities, now);
    QVERIFY(approved);
    QCOMPARE(tasks.reads, 1);
    QCOMPARE(approved.value().publication.projectModelJson,
             tasks.current.artifact.modelJson);
    QCOMPARE(approved.value().publication.requiredCapabilities, capabilities);
    QCOMPARE(approved.value().publication.revisionRowVersion, quint64{4});
    QCOMPARE(approved.value().authorization.authzVersion, quint64{3});
    AcceptModel validator;
    project::ForwardPublicationWorkflow workflow(validator);
    integration::forward_::PrepareForwardConfig prepare;
    QVERIFY(workflow.begin(approved.value().publication, nodeSession(),
                           approved.value().authorization, &prepare));
    QCOMPARE(prepare.context.publicationId, QStringLiteral("publication-1"));
    QCOMPARE(prepare.requiredCapabilities, capabilities);
    tasks.current.task.status = project::PublicationTaskStatus::Prepared;
    QVERIFY(!gate.authorize(QStringLiteral("publication-1"), session(),
                            nodeSession(), capabilities, now));
    QVERIFY(gate.authorize(QStringLiteral("publication-1"), session(),
                           nodeSession(), capabilities, now,
                           project::PublicationTaskStatus::Prepared));
    tasks.current.task.status = project::PublicationTaskStatus::Preparing;
    const auto preparing = gate.authorize(QStringLiteral("publication-1"),
        session(), nodeSession(), capabilities, now,
        project::PublicationTaskStatus::Preparing);
    QVERIFY(preparing);
    QCOMPARE(preparing.value().taskStatus,
             project::PublicationTaskStatus::Preparing);
    QCOMPARE(preparing.value().taskRowVersion, quint64{1});
}

void TestPublicationPreparationGate::requiresReplacementCapabilityAtEveryPhase()
{
    FakeTasks tasks;
    tasks.current.task.expectedActualRevision = QStringLiteral("revision-old");
    tasks.current.task.activationRequired = false;
    auto welcome = nodeSession();
    welcome.expectedConfigRevisions[QStringLiteral("project-1")]
        = tasks.current.task.expectedActualRevision;
    auto current = session();
    current.success->authorization.bindings[0].permissions.remove(
        QStringLiteral("project.activate"));
    project::PublicationPreparationGate gate(tasks);
    const QSet<QString> replacement{QStringLiteral("configReplace"), QStringLiteral("pointSnapshotCompactV2")};
    for (const auto phase : {project::PublicationTaskStatus::PendingAuthorization,
                            project::PublicationTaskStatus::Preparing,
                            project::PublicationTaskStatus::Prepared,
                            project::PublicationTaskStatus::Activating}) {
        tasks.current.task.status = phase;
        QVERIFY(!gate.authorize(QStringLiteral("publication-1"), current,
                                welcome, capabilities, now, phase));
        const auto approved = gate.authorize(QStringLiteral("publication-1"),
            current, welcome, replacement, now, phase);
        QVERIFY(approved);
        QCOMPARE(approved.value().publication.requiredCapabilities, replacement);
        QCOMPARE(approved.value().publication.expectedActualRevision,
                 QStringLiteral("revision-old"));
    }
}

void TestPublicationPreparationGate::rejectsChangedSessionAndPermissions()
{
    FakeTasks tasks;
    project::PublicationPreparationGate gate(tasks);
    auto invalid = session();
    invalid.success->session.revokedAtUtc = now.addSecs(-1);
    QVERIFY(!gate.authorize(QStringLiteral("publication-1"), invalid,
                            nodeSession(), capabilities, now));
    QCOMPARE(tasks.reads, 0);
    auto oldEvaluation = session();
    oldEvaluation.evaluatedAtUtc = now.addSecs(-3);
    QVERIFY(!gate.authorize(QStringLiteral("publication-1"), oldEvaluation,
                            nodeSession(), capabilities, now));
    QCOMPARE(tasks.reads, 0);
    auto wrongUser = session();
    tasks.current.task.initiatedBy = QStringLiteral("user-2");
    QVERIFY(!gate.authorize(QStringLiteral("publication-1"), wrongUser,
                            nodeSession(), capabilities, now));
    tasks.current = source();
    auto missingActivation = session();
    missingActivation.success->authorization.bindings[0].permissions.remove(
        QStringLiteral("project.activate"));
    QVERIFY(!gate.authorize(QStringLiteral("publication-1"), missingActivation,
                            nodeSession(), capabilities, now));
    auto wrongScope = session();
    wrongScope.success->authorization.bindings[0].scopeId = QStringLiteral("project-2");
    QVERIFY(!gate.authorize(QStringLiteral("publication-1"), wrongScope,
                            nodeSession(), capabilities, now));
    auto staleAuthz = session();
    ++staleAuthz.success->user.authzVersion;
    QVERIFY(!gate.authorize(QStringLiteral("publication-1"), staleAuthz,
                            nodeSession(), capabilities, now));
}

void TestPublicationPreparationGate::rejectsNodeAndSourceChanges()
{
    FakeTasks tasks;
    project::PublicationPreparationGate gate(tasks);
    auto wrongNode = nodeSession();
    wrongNode.nodeId = QStringLiteral("node-2");
    QVERIFY(!gate.authorize(QStringLiteral("publication-1"), session(),
                            wrongNode, capabilities, now));
    QVERIFY(!gate.authorize(QStringLiteral("publication-1"), session(),
                            nodeSession(), {}, now));
    auto oldRevision = nodeSession();
    oldRevision.expectedConfigRevisions[QStringLiteral("project-1")]
        = QStringLiteral("revision-old");
    QVERIFY(!gate.authorize(QStringLiteral("publication-1"), session(),
                            oldRevision, capabilities, now));
    tasks.current.artifact.rowVersion = 3;
    QVERIFY(!gate.authorize(QStringLiteral("publication-1"), session(),
                            nodeSession(), capabilities, now));
    tasks.current = source();
    tasks.current.task.status = project::PublicationTaskStatus::Expired;
    QVERIFY(!gate.authorize(QStringLiteral("publication-1"), session(),
                            nodeSession(), capabilities, now));
    // A stale client cannot turn an already committed task into another
    // Prepare or Activate, even when it supplies an earlier phase.
    tasks.current.task.status = project::PublicationTaskStatus::Completed;
    for (const auto oldStatus : {project::PublicationTaskStatus::PendingAuthorization,
                                 project::PublicationTaskStatus::Preparing,
                                 project::PublicationTaskStatus::Prepared,
                                 project::PublicationTaskStatus::Activating})
        QVERIFY(!gate.authorize(QStringLiteral("publication-1"),session(),
                                nodeSession(),capabilities,now,oldStatus));
    QVERIFY(!project::canTransitionPublicationTask(project::PublicationTaskStatus::Completed,
                                                    project::PublicationTaskStatus::Activating));
}

void TestPublicationPreparationGate::reconciliationRequiresCurrentPermissionAndCapability()
{
    FakeTasks tasks;
    tasks.current.task.status = project::PublicationTaskStatus::ActualUnknown;
    project::PublicationPreparationGate gate(tasks);
    const QSet<QString> queryCapability{QStringLiteral("configStateQuery")};
    auto call = [&](const identity::CurrentSessionResult &current, const QSet<QString> &caps) {
        return gate.authorize(QStringLiteral("publication-1"), current, nodeSession(), caps,
            now, project::PublicationTaskStatus::ActualUnknown);
    };
    QVERIFY(call(session(), queryCapability));
    QVERIFY(!call(session(), capabilities));
    auto revoked = session(); revoked.success->authorization.bindings.clear();
    QVERIFY(!call(revoked, queryCapability));
    auto stale = session(); stale.evaluatedAtUtc = now.addSecs(-3);
    QVERIFY(!call(stale, queryCapability));
    auto changed = session(); changed.success->user.authzVersion++;
    QVERIFY(!call(changed, queryCapability));
    tasks.current.task.initiatedBy = QStringLiteral("other-user");
    QVERIFY(!call(session(), queryCapability));
    QVERIFY(!project::canTransitionPublicationTask(project::PublicationTaskStatus::ActualUnknown,
        project::PublicationTaskStatus::Preparing));
}

QTEST_APPLESS_MAIN(TestPublicationPreparationGate)
#include "test_publication_preparation_gate.moc"
