#include "powercommscada/project/PublicationPreparationWorker.h"

#include <QCryptographicHash>
#include <QTest>
#include <QThread>

#include <atomic>
#include <tuple>

using namespace powercommscada;

namespace {
struct Activity
{
    std::atomic<quintptr> createdOn{0};
    std::atomic<quintptr> readOn{0};
    std::atomic<quintptr> transitionOn{0};
    std::atomic<quintptr> commitOn{0};
    std::atomic<quintptr> recoveryOn{0};
    std::atomic<quintptr> revisionsOn{0};
    std::atomic<quintptr> creationOn{0};
    std::atomic<quintptr> reconciliationOn{0};
    std::atomic<int> reconciliations{0};
    std::atomic<unsigned long> readDelayMilliseconds{200};
    std::atomic<int> creations{0};
    std::atomic<bool> recoveryFails{false};
    std::atomic<bool> revisionsFail{false};
    std::atomic<bool> reading{false};
};

project::CurrentPublicationSource source(const QDateTime &now)
{
    project::CurrentPublicationSource result;
    result.task.publicationId = QStringLiteral("publication-1");
    result.task.projectId = QStringLiteral("project-1");
    result.task.revisionId = QStringLiteral("revision-1");
    result.task.nodeId = QStringLiteral("node-1");
    result.task.initiatedBy = QStringLiteral("user-1");
    result.task.sourceRowVersion = 2;
    result.task.artifactRowVersion = 1;
    result.task.createdAtUtc = now.addSecs(-60);
    result.task.updatedAtUtc = result.task.createdAtUtc;
    result.artifact.projectId = result.task.projectId;
    result.artifact.revisionId = result.task.revisionId;
    result.artifact.nodeId = result.task.nodeId;
    result.artifact.sourceRowVersion = 2;
    result.artifact.rowVersion = 1;
    result.artifact.modelJson = QByteArrayLiteral("{\"schemaVersion\":6,\"channels\":[]}");
    result.artifact.modelSha256 = QCryptographicHash::hash(
        result.artifact.modelJson, QCryptographicHash::Sha256).toHex();
    result.artifact.createdAtUtc = now.addSecs(-60);
    result.artifact.updatedAtUtc = result.artifact.createdAtUtc;
    result.task.modelSha256 = result.artifact.modelSha256;
    result.projectRowVersion = 2;
    result.revisionRowVersion = 2;
    return result;
}

class FakeTasks final : public project::IPublicationTaskRepository
{
public:
    FakeTasks(std::shared_ptr<Activity> state, QDateTime now)
        : activity(std::move(state)), current(source(now))
    { activity->createdOn = reinterpret_cast<quintptr>(QThread::currentThreadId()); }

    persistence::DbResult<project::PublicationRecoverySummary>
    reconcileInterrupted() override
    {
        activity->recoveryOn = reinterpret_cast<quintptr>(QThread::currentThreadId());
        if (activity->recoveryFails)
            return persistence::DbResult<project::PublicationRecoverySummary>::failure(
                {persistence::DbErrorCode::Unavailable, {},
                 QStringLiteral("RECOVERY_TEST_FAILURE"), true});
        return persistence::DbResult<project::PublicationRecoverySummary>::success({});
    }

    persistence::DbResult<QHash<QString, QString>> activeRevisions(
        const QSet<QString> &projectIds) override
    {
        activity->revisionsOn = reinterpret_cast<quintptr>(QThread::currentThreadId());
        if (activity->revisionsFail)
            return persistence::DbResult<QHash<QString, QString>>::failure(
                {persistence::DbErrorCode::Unavailable, {},
                 QStringLiteral("REVISION_TEST_FAILURE"), true});
        QHash<QString, QString> result;
        if (projectIds.contains(QStringLiteral("project-1")))
            result.insert(QStringLiteral("project-1"), QStringLiteral("revision-1"));
        return persistence::DbResult<QHash<QString, QString>>::success(result);
    }

    persistence::DbResult<project::PublicationTask> createPending(
        QStringView, const project::NodeRuntimeArtifact &, QStringView,
        QStringView, bool) override
    { return persistence::DbResult<project::PublicationTask>::failure({}); }
    persistence::DbResult<project::PublicationTask> createPendingFromStored(
        const project::PublicationTaskCreationRequest &request,
        QStringView initiatedBy) override
    {
        activity->creationOn = reinterpret_cast<quintptr>(QThread::currentThreadId());
        ++activity->creations;
        if (request.projectId != current.task.projectId
            || request.publicationId != current.task.publicationId
            || initiatedBy != current.task.initiatedBy)
            return persistence::DbResult<project::PublicationTask>::failure({});
        return persistence::DbResult<project::PublicationTask>::success(current.task);
    }
    persistence::DbResult<std::optional<project::PublicationTask>> find(
        QStringView) override
    { return persistence::DbResult<std::optional<project::PublicationTask>>::failure({}); }
    persistence::DbResult<project::PublicationTask> cancelPendingAuthorized(
        const project::PublicationTaskCreationRequest &request, const identity::CurrentSessionResult &actor) override
    {
        if(!actor.succeeded())return persistence::DbResult<project::PublicationTask>::failure({});
        return transition(request.publicationId,project::PublicationTaskStatus::PendingAuthorization,
            project::PublicationTaskStatus::Expired,current.task.rowVersion);
    }
    persistence::DbResult<project::PublicationTask> expire(
        QStringView, quint64) override
    { return persistence::DbResult<project::PublicationTask>::failure({}); }
    persistence::DbResult<project::PublicationTask> transition(
        QStringView id, project::PublicationTaskStatus expected,
        project::PublicationTaskStatus next, quint64 version) override
    {
        activity->transitionOn = reinterpret_cast<quintptr>(QThread::currentThreadId());
        if (id != current.task.publicationId || current.task.status != expected
            || current.task.rowVersion != version
            || !project::canTransitionPublicationTask(expected, next))
            return persistence::DbResult<project::PublicationTask>::failure(
                {persistence::DbErrorCode::Conflict, {}, {}, false});
        current.task.status = next;
        ++current.task.rowVersion;
        return persistence::DbResult<project::PublicationTask>::success(current.task);
    }
    persistence::DbResult<project::PublicationTask> commitAppliedSingleNode(
        QStringView id, quint64 taskVersion, quint64 projectVersion,
        QStringView actualRevisionId) override
    {
        activity->commitOn = reinterpret_cast<quintptr>(QThread::currentThreadId());
        if (id != current.task.publicationId || taskVersion != current.task.rowVersion
            || projectVersion != current.projectRowVersion
            || actualRevisionId != current.task.revisionId
            || current.task.status
                != project::PublicationTaskStatus::NodeAppliedPendingCommit)
            return persistence::DbResult<project::PublicationTask>::failure(
                {persistence::DbErrorCode::Conflict, {}, {}, false});
        current.task.status = project::PublicationTaskStatus::Completed;
        ++current.task.rowVersion;
        return persistence::DbResult<project::PublicationTask>::success(current.task);
    }
    persistence::DbResult<project::PublicationTask> reconcileObservedEmptyNode(QStringView,quint64,quint64) override {
        ++activity->reconciliations;current.task.status=project::PublicationTaskStatus::Failed;
        return persistence::DbResult<project::PublicationTask>::success(current.task);
    }
    persistence::DbResult<project::PublicationTask> reconcileObservedSingleNode(
        QStringView id, quint64 taskVersion, quint64 projectVersion,
        QStringView observedRevision, QStringView observedPublication,
        QByteArrayView observedDigest) override
    {
        activity->reconciliationOn = reinterpret_cast<quintptr>(QThread::currentThreadId());
        ++activity->reconciliations;
        if (id != current.task.publicationId || taskVersion != current.task.rowVersion
            || projectVersion != current.projectRowVersion
            || observedRevision != current.task.revisionId
            || observedPublication != current.task.publicationId
            || observedDigest != QByteArrayView(current.task.modelSha256))
            return persistence::DbResult<project::PublicationTask>::failure(
                {persistence::DbErrorCode::Conflict, {}, {}, false});
        current.task.status = project::PublicationTaskStatus::Completed;
        return persistence::DbResult<project::PublicationTask>::success(current.task);
    }
    persistence::DbResult<project::CurrentPublicationSource> loadCurrentSource(
        QStringView id, project::PublicationTaskStatus =
            project::PublicationTaskStatus::PendingAuthorization) override
    {
        activity->readOn = reinterpret_cast<quintptr>(QThread::currentThreadId());
        activity->reading = true;
        QThread::msleep(activity->readDelayMilliseconds.load());
        if (id != current.task.publicationId)
            return persistence::DbResult<project::CurrentPublicationSource>::failure(
                {persistence::DbErrorCode::NotFound, {}, {}, false});
        return persistence::DbResult<project::CurrentPublicationSource>::success(current);
    }
    persistence::DbResult<project::CurrentPublicationSource> loadCurrentLegacyDispatchSource(
        QStringView id, project::PublicationTaskStatus status) override
    { return loadCurrentSource(id,status); }

    std::shared_ptr<Activity> activity;
    project::CurrentPublicationSource current;
};

identity::CurrentSessionResult session(const QDateTime &now)
{
    identity::UserAccount user;
    user.userId = QStringLiteral("user-1");
    user.username = QStringLiteral("operator");
    user.normalizedUsername = user.username;
    user.displayName = QStringLiteral("Operator");
    user.authzVersion = 2;
    const auto issued = identity::SessionTokenService{}.issue(user, now);
    Q_ASSERT(issued);
    identity::CurrentSessionSuccess success;
    success.user = user;
    success.session = issued->record;
    success.authorization.authzVersion = 2;
    identity::RoleBinding binding;
    binding.subjectId = user.userId;
    binding.roleId = QStringLiteral("publisher");
    binding.projectId = QStringLiteral("project-1");
    binding.scopeType = identity::ScopeType::Project;
    binding.scopeId = binding.projectId;
    binding.permissions.insert(QStringLiteral("project.publish"));
    success.authorization.bindings.append(binding);
    return {identity::CurrentSessionOutcome::Success,
            identity::CurrentSessionDiagnostic::None, std::move(success), now};
}

integration::forward_::ForwardWelcome welcome()
{
    integration::forward_::ForwardWelcome result;
    result.nodeId = QStringLiteral("node-1");
    result.instanceId = QStringLiteral("instance-1");
    result.sessionEpoch = 1;
    result.maxBatchBytes = 4096;
    result.expectedConfigRevisions.insert(QStringLiteral("project-1"),
                                           QString{});
    return result;
}
} // namespace

class TestPublicationPreparationWorker : public QObject
{
    Q_OBJECT
private slots:
    void boundsRequestsAndOwnsRepositoryThread();
    void cancellationRunsOnRepositoryThread();
    void boundedCreationRequiresBudgetAndNoFallback();
    void recoveryFailurePreventsWorkerStartup();
    void revisionReadFailurePreventsWorkerStartup();
    void reconciliationRejectsUntrustedEvidenceBeforeRepositoryWrite_data();
    void reconciliationRejectsUntrustedEvidenceBeforeRepositoryWrite();
    void reconciliationCommitsOnRepositoryThread();
    void emptyProofRequiresFirstActivationAndCapability();
};

void TestPublicationPreparationWorker::boundedCreationRequiresBudgetAndNoFallback()
{
    auto activity=std::make_shared<Activity>();
    const auto factory=[activity](QString *) -> std::unique_ptr<project::IPublicationTaskRepository> {
        return std::make_unique<FakeTasks>(activity,QDateTime::currentDateTimeUtc());
    };
    project::PublicationPreparationPolicy policy;
    policy.enableBundleTaskCreation=true;
    project::BoundedPublicationPreparationWorker missingBudget(factory,policy);
    QVERIFY(!missingBudget.start());
    using Budget=PowerComm::ForwardWire::RuntimeBundleBudget;
    policy.taskCreationBudget=std::make_shared<Budget>(Budget::MaximumBytes);
    policy.bundleBudget=std::make_shared<Budget>(Budget::MaximumBytes);
    project::BoundedPublicationPreparationWorker separateBudgets(factory,policy);
    QVERIFY(!separateBudgets.start());
    policy.bundleBudget.reset();
    project::BoundedPublicationPreparationWorker worker(factory,policy);
    QVERIFY(worker.start());
    project::PublicationTaskCreationRequest request;
    request.publicationId="publication-1";request.projectId="project-1";
    request.revisionId="revision-1";request.nodeId="node-1";
    request.sourceRowVersion=2;request.artifactRowVersion=1;
    auto submitted=worker.submitCreatePending(request,session(QDateTime::currentDateTimeUtc()));
    QVERIFY(submitted.accepted());submitted.result.waitForFinished();
    const auto result=submitted.result.result();QVERIFY(!result);
    QCOMPARE(result.error().diagnosticCode,QString("PUBLICATION_BOUNDED_CREATE_UNAVAILABLE"));
    QCOMPARE(activity->creations.load(),0);
    QVERIFY(worker.stop());
}

void TestPublicationPreparationWorker::cancellationRunsOnRepositoryThread()
{
    auto activity=std::make_shared<Activity>();const auto now=QDateTime::currentDateTimeUtc();
    project::BoundedPublicationPreparationWorker worker([activity,now](QString *)->std::unique_ptr<project::IPublicationTaskRepository>{return std::make_unique<FakeTasks>(activity,now);});
    QVERIFY(worker.start());project::PublicationTaskCreationRequest request;request.publicationId="publication-1";
    auto cancel=worker.submitCancelPending(request,session(now));QVERIFY(cancel.accepted());cancel.result.waitForFinished();
    QVERIFY(cancel.result.result());QCOMPARE(cancel.result.result().value().status,project::PublicationTaskStatus::Expired);
    QCOMPARE(activity->transitionOn.load(),activity->createdOn.load());
    QVERIFY(activity->transitionOn.load()!=reinterpret_cast<quintptr>(QThread::currentThreadId()));
    QVERIFY(worker.stop());
}

void TestPublicationPreparationWorker::boundsRequestsAndOwnsRepositoryThread()
{
    auto activity = std::make_shared<Activity>();
    project::PublicationPreparationPolicy policy;
    policy.maximumInFlightRequests = 1;
    policy.startupProjectIds = {QStringLiteral("project-1")};
    const QDateTime now = QDateTime::currentDateTimeUtc();
    project::BoundedPublicationPreparationWorker worker(
        [activity, now](QString *) -> std::unique_ptr<project::IPublicationTaskRepository> {
            return std::make_unique<FakeTasks>(activity, now);
        }, policy);
    QString error;
    QVERIFY2(worker.start(&error), qPrintable(error));
    QVERIFY(worker.isRunning());
    QCOMPARE(activity->recoveryOn.load(), activity->createdOn.load());
    QCOMPARE(activity->revisionsOn.load(), activity->createdOn.load());
    QCOMPARE(worker.startupActiveRevisions().value(QStringLiteral("project-1")),
             QStringLiteral("revision-1"));
    project::PublicationTaskCreationRequest creation;
    creation.publicationId = QStringLiteral("publication-1");
    creation.projectId = QStringLiteral("project-1");
    creation.revisionId = QStringLiteral("revision-1");
    creation.nodeId = QStringLiteral("node-1");
    creation.sourceRowVersion = 2;
    creation.artifactRowVersion = 1;
    auto created = worker.submitCreatePending(creation, session(now));
    QVERIFY(created.accepted());
    created.result.waitForFinished();
    QVERIFY(created.result.result());
    QCOMPARE(activity->creationOn.load(), activity->createdOn.load());
    QCOMPARE(activity->creations.load(), 1);
    creation.activationRequired = true;
    auto deniedCreation = worker.submitCreatePending(creation, session(now));
    QVERIFY(deniedCreation.accepted());
    deniedCreation.result.waitForFinished();
    QVERIFY(!deniedCreation.result.result());
    QCOMPARE(deniedCreation.result.result().error().code,
             persistence::DbErrorCode::PermissionDenied);
    QCOMPARE(activity->creations.load(), 1);
    auto node = welcome();
    node.negotiatedCapabilities.insert(QStringLiteral("pointSnapshotCompactV2"));
    const QSet<QString> capabilities{QStringLiteral("configFirstApply"), QStringLiteral("pointSnapshotCompactV2")};
    auto first = worker.submit(QStringLiteral("publication-1"), session(now), node, capabilities);
    QVERIFY(first.accepted());
    QTRY_VERIFY_WITH_TIMEOUT(activity->reading.load(), 1000);
    const auto overflow = worker.submit(QStringLiteral("publication-1"), session(now), node, capabilities);
    QCOMPARE(overflow.status,
             project::PublicationPreparationSubmitStatus::CapacityExceeded);
    QCOMPARE(worker.metrics().rejectedCapacity, quint64{1});
    first.result.waitForFinished();
    QVERIFY(first.result.result());
    QVERIFY(first.result.result().value().publication.requiredCapabilities.contains(QStringLiteral("pointSnapshotCompactV2")));
    QCOMPARE(worker.metrics().processed, quint64{3});
    QTRY_COMPARE(worker.metrics().inFlight, qsizetype{0});
    const quintptr mainThread = reinterpret_cast<quintptr>(QThread::currentThreadId());
    QVERIFY(activity->createdOn != mainThread);
    QCOMPARE(activity->readOn.load(), activity->createdOn.load());
    auto transition = worker.submitTransition(QStringLiteral("publication-1"),
        project::PublicationTaskStatus::PendingAuthorization,
        project::PublicationTaskStatus::Preparing, 1);
    QVERIFY(transition.accepted());
    transition.result.waitForFinished();
    QVERIFY(transition.result.result());
    QCOMPARE(transition.result.result().value().rowVersion, quint64{2});
    QCOMPARE(activity->transitionOn.load(), activity->createdOn.load());
    QTRY_COMPARE(worker.metrics().inFlight, qsizetype{0});
    auto duplicateTransition = worker.submitTransition(
        QStringLiteral("publication-1"),
        project::PublicationTaskStatus::PendingAuthorization,
        project::PublicationTaskStatus::Preparing, 1);
    QVERIFY(duplicateTransition.accepted());
    duplicateTransition.result.waitForFinished();
    QVERIFY(!duplicateTransition.result.result());
    for (const auto [from, to, version] : {
             std::tuple{project::PublicationTaskStatus::Preparing,
                        project::PublicationTaskStatus::Prepared, quint64{2}},
             std::tuple{project::PublicationTaskStatus::Prepared,
                        project::PublicationTaskStatus::Activating, quint64{3}},
             std::tuple{project::PublicationTaskStatus::Activating,
                        project::PublicationTaskStatus::NodeAppliedPendingCommit,
                        quint64{4}}}) {
        auto step = worker.submitTransition(QStringLiteral("publication-1"),
                                            from, to, version);
        QVERIFY(step.accepted());
        step.result.waitForFinished();
        QVERIFY(step.result.result());
    }
    auto commit = worker.submitCommitAppliedSingleNode(
        QStringLiteral("publication-1"), 5, 2, QStringLiteral("revision-1"));
    QVERIFY(commit.accepted());
    commit.result.waitForFinished();
    QVERIFY(commit.result.result());
    QCOMPARE(commit.result.result().value().status,
             project::PublicationTaskStatus::Completed);
    QCOMPARE(activity->commitOn.load(), activity->createdOn.load());
    auto duplicateCommit = worker.submitCommitAppliedSingleNode(
        QStringLiteral("publication-1"), 5, 2, QStringLiteral("revision-1"));
    QVERIFY(duplicateCommit.accepted());
    duplicateCommit.result.waitForFinished();
    QVERIFY(!duplicateCommit.result.result());
    QVERIFY(worker.stop(&error));
    QVERIFY(!worker.isRunning());
    QCOMPARE(worker.submit(QStringLiteral("publication-1"), session(now),
                            welcome(), {QStringLiteral("configFirstApply")}).status,
             project::PublicationPreparationSubmitStatus::NotRunning);
}

void TestPublicationPreparationWorker::recoveryFailurePreventsWorkerStartup()
{
    auto activity = std::make_shared<Activity>();
    activity->recoveryFails = true;
    project::BoundedPublicationPreparationWorker worker(
        [activity](QString *) -> std::unique_ptr<project::IPublicationTaskRepository> {
            return std::make_unique<FakeTasks>(
                activity, QDateTime::currentDateTimeUtc());
        });
    QString error;
    QVERIFY(!worker.start(&error));
    QVERIFY(error.contains(QStringLiteral("RECOVERY_TEST_FAILURE")));
    QVERIFY(!worker.isRunning());
    QCOMPARE(activity->recoveryOn.load(), activity->createdOn.load());
    QCOMPARE(worker.submit(QStringLiteral("publication-1"),
                           session(QDateTime::currentDateTimeUtc()), welcome(),
                           {QStringLiteral("configFirstApply")}).status,
             project::PublicationPreparationSubmitStatus::NotRunning);
    QVERIFY(worker.stop());
}

void TestPublicationPreparationWorker::revisionReadFailurePreventsWorkerStartup()
{
    auto activity = std::make_shared<Activity>();
    activity->revisionsFail = true;
    project::PublicationPreparationPolicy policy;
    policy.startupProjectIds = {QStringLiteral("project-1")};
    project::BoundedPublicationPreparationWorker worker(
        [activity](QString *) -> std::unique_ptr<project::IPublicationTaskRepository> {
            return std::make_unique<FakeTasks>(
                activity, QDateTime::currentDateTimeUtc());
        }, policy);
    QString error;
    QVERIFY(!worker.start(&error));
    QVERIFY(error.contains(QStringLiteral("REVISION_TEST_FAILURE")));
    QCOMPARE(activity->revisionsOn.load(), activity->createdOn.load());
    QVERIFY(worker.startupActiveRevisions().isEmpty());
    QVERIFY(worker.stop());
}

void TestPublicationPreparationWorker::reconciliationRejectsUntrustedEvidenceBeforeRepositoryWrite_data()
{
    QTest::addColumn<QString>("caseName");
    for (const QString &name : {QStringLiteral("old-proof"),QStringLiteral("future-proof"),
             QStringLiteral("missing-time"),QStringLiteral("unknown-state"),QStringLiteral("wrong-node"),
             QStringLiteral("wrong-instance"),QStringLiteral("old-epoch"),QStringLiteral("wrong-project"),
             QStringLiteral("revoked-session"),QStringLiteral("revoked-permission"),
             QStringLiteral("stale-authorization"),QStringLiteral("missing-query-capability"),
             QStringLiteral("slow-source")})
        QTest::newRow(qPrintable(name)) << name;
}

void TestPublicationPreparationWorker::reconciliationRejectsUntrustedEvidenceBeforeRepositoryWrite()
{
    QFETCH(QString,caseName);
    const auto now=QDateTime::currentDateTimeUtc();
    auto activity=std::make_shared<Activity>();
    activity->readDelayMilliseconds=caseName==QStringLiteral("slow-source")?2200:0;
    project::BoundedPublicationPreparationWorker worker(
        [activity,now](QString *) -> std::unique_ptr<project::IPublicationTaskRepository> {
            auto repository=std::make_unique<FakeTasks>(activity,now);
            repository->current.task.status=project::PublicationTaskStatus::ActualUnknown;
            return repository;
        });
    QVERIFY(worker.start());
    auto current=session(now);
    auto admitted=welcome();
    QSet<QString> capabilities{QStringLiteral("configStateQuery")};
    integration::forward_::ConfigState observation;
    observation.query={QStringLiteral("query-1"),QStringLiteral("project-1"),QStringLiteral("node-1"),
                       QStringLiteral("instance-1"),1};
    observation.committed=true;
    observation.publicationId=QStringLiteral("publication-1");
    observation.actualRevision=QStringLiteral("revision-1");
    observation.modelSha256=source(now).task.modelSha256;
    auto observedAt=now;
    if (caseName==QStringLiteral("old-proof")) observedAt=now.addSecs(-3);
    else if (caseName==QStringLiteral("future-proof")) observedAt=now.addSecs(30);
    else if (caseName==QStringLiteral("missing-time")) observedAt={};
    else if (caseName==QStringLiteral("unknown-state")) observation.committed=false;
    else if (caseName==QStringLiteral("wrong-node")) observation.query.nodeId=QStringLiteral("other-node");
    else if (caseName==QStringLiteral("wrong-instance")) observation.query.instanceId=QStringLiteral("old-instance");
    else if (caseName==QStringLiteral("old-epoch")) observation.query.sessionEpoch=2;
    else if (caseName==QStringLiteral("wrong-project")) observation.query.projectId=QStringLiteral("other-project");
    else if (caseName==QStringLiteral("revoked-session")) current.success->session.revokedAtUtc=now;
    else if (caseName==QStringLiteral("revoked-permission")) current.success->authorization.bindings.clear();
    else if (caseName==QStringLiteral("stale-authorization")) current.success->user.authzVersion++;
    else if (caseName==QStringLiteral("missing-query-capability")) capabilities.clear();
    auto request=worker.submitReconcile(QStringLiteral("publication-1"),current,admitted,
                                        capabilities,observation,observedAt);
    QVERIFY(request.accepted());
    request.result.waitForFinished();
    QVERIFY2(!request.result.result(),qPrintable(caseName));
    QCOMPARE(activity->reconciliations.load(),0);
    QCOMPARE(activity->reconciliationOn.load(),quintptr{0});
    QVERIFY(worker.stop());
}

void TestPublicationPreparationWorker::emptyProofRequiresFirstActivationAndCapability()
{
    for(int scenario=0;scenario<4;++scenario) {
        const auto now=QDateTime::currentDateTimeUtc();auto activity=std::make_shared<Activity>();activity->readDelayMilliseconds=0;
        project::BoundedPublicationPreparationWorker worker([activity,now,scenario](QString*)->std::unique_ptr<project::IPublicationTaskRepository>{
            auto repository=std::make_unique<FakeTasks>(activity,now);repository->current.task.status=project::PublicationTaskStatus::ActualUnknown;
            repository->current.task.activationRequired=scenario!=1;return repository;});
        QVERIFY(worker.start());auto current=session(now);current.success->authorization.bindings[0].permissions.insert("project.activate");
        auto admitted=welcome();if(scenario!=2)admitted.negotiatedCapabilities.insert("configEmptyStateV1");
        integration::forward_::ConfigState observation;observation.query={"query-1","project-1","node-1","instance-1",1};observation.empty=true;
        const auto observed=scenario==3?now.addSecs(-3):now;
        auto request=worker.submitReconcile("publication-1",current,admitted,{"configStateQuery"},observation,observed);
        QVERIFY(request.accepted());request.result.waitForFinished();
        QCOMPARE(bool(request.result.result()),scenario==0);QCOMPARE(activity->reconciliations.load(),scenario==0?1:0);QVERIFY(worker.stop());
    }
}

void TestPublicationPreparationWorker::reconciliationCommitsOnRepositoryThread()
{
    const auto now=QDateTime::currentDateTimeUtc();
    auto activity=std::make_shared<Activity>();activity->readDelayMilliseconds=0;
    project::BoundedPublicationPreparationWorker worker(
        [activity,now](QString *) -> std::unique_ptr<project::IPublicationTaskRepository> {
            auto repository=std::make_unique<FakeTasks>(activity,now);
            repository->current.task.status=project::PublicationTaskStatus::ActualUnknown;
            return repository;
        });
    QVERIFY(worker.start());
    integration::forward_::ConfigState observation;
    observation.query={QStringLiteral("query-1"),QStringLiteral("project-1"),QStringLiteral("node-1"),
                       QStringLiteral("instance-1"),1};
    observation.committed=true;
    observation.publicationId=QStringLiteral("publication-1");
    observation.actualRevision=QStringLiteral("revision-1");
    observation.modelSha256=source(now).task.modelSha256;
    auto request=worker.submitReconcile(QStringLiteral("publication-1"),session(now),welcome(),
        {QStringLiteral("configStateQuery")},observation,now);
    QVERIFY(request.accepted());request.result.waitForFinished();
    QVERIFY(request.result.result());
    QCOMPARE(request.result.result().value().status,project::PublicationTaskStatus::Completed);
    QCOMPARE(activity->reconciliations.load(),1);
    QCOMPARE(activity->reconciliationOn.load(),activity->createdOn.load());
    QVERIFY(activity->reconciliationOn.load()!=reinterpret_cast<quintptr>(QThread::currentThreadId()));
    QVERIFY(worker.stop());
}

QTEST_APPLESS_MAIN(TestPublicationPreparationWorker)
#include "test_publication_preparation_worker.moc"
