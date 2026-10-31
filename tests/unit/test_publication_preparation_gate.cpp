#include "powercommscada/project/PublicationPreparationGate.h"

#include <QCryptographicHash>
#include <QTest>
#include <QJsonDocument>
#include <QJsonObject>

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
        QStringView) override
    { return persistence::DbResult<std::optional<project::PublicationTask>>::failure({}); }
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
    result.maxBatchBytes = 4096;
    result.expectedConfigRevisions.insert(QStringLiteral("project-1"),
                                           QString{});
    return result;
}

const QSet<QString> capabilities{QStringLiteral("configFirstApply")};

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
    void acceptsCurrentSourceAndSession();
    void derivedModelRequiresBothDeclaredAndNegotiatedCapability();
    void ev8000ModelRequiresBothDeclaredAndNegotiatedCapability();
    void reconciliationRequiresCurrentPermissionAndCapability();
    void requiresReplacementCapabilityAtEveryPhase();
    void rejectsChangedSessionAndPermissions();
    void rejectsNodeAndSourceChanges();
};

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
    const QSet<QString> replacement{QStringLiteral("configReplace")};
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
