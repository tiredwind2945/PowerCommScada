#include "powercommscada/project/PublicationPreparationWorker.h"

#include <QCryptographicHash>
#include <QTest>
#include <QThread>

#include <atomic>

using namespace powercommscada;

namespace {
struct Activity
{
    std::atomic<quintptr> createdOn{0};
    std::atomic<quintptr> readOn{0};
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

    persistence::DbResult<project::PublicationTask> createPending(
        QStringView, const project::NodeRuntimeArtifact &, QStringView,
        QStringView, bool) override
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
    persistence::DbResult<project::CurrentPublicationSource> loadCurrentSource(
        QStringView id, project::PublicationTaskStatus =
            project::PublicationTaskStatus::PendingAuthorization) override
    {
        activity->readOn = reinterpret_cast<quintptr>(QThread::currentThreadId());
        activity->reading = true;
        QThread::msleep(200);
        if (id != current.task.publicationId)
            return persistence::DbResult<project::CurrentPublicationSource>::failure(
                {persistence::DbErrorCode::NotFound, {}, {}, false});
        return persistence::DbResult<project::CurrentPublicationSource>::success(current);
    }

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
};

void TestPublicationPreparationWorker::boundsRequestsAndOwnsRepositoryThread()
{
    auto activity = std::make_shared<Activity>();
    project::PublicationPreparationPolicy policy;
    policy.maximumInFlightRequests = 1;
    const QDateTime now = QDateTime::currentDateTimeUtc();
    project::BoundedPublicationPreparationWorker worker(
        [activity, now](QString *) -> std::unique_ptr<project::IPublicationTaskRepository> {
            return std::make_unique<FakeTasks>(activity, now);
        }, policy);
    QString error;
    QVERIFY2(worker.start(&error), qPrintable(error));
    QVERIFY(worker.isRunning());
    auto first = worker.submit(QStringLiteral("publication-1"), session(now),
                               welcome(), {QStringLiteral("configFirstApply")});
    QVERIFY(first.accepted());
    QTRY_VERIFY_WITH_TIMEOUT(activity->reading.load(), 1000);
    const auto overflow = worker.submit(QStringLiteral("publication-1"), session(now),
                                        welcome(), {QStringLiteral("configFirstApply")});
    QCOMPARE(overflow.status,
             project::PublicationPreparationSubmitStatus::CapacityExceeded);
    QCOMPARE(worker.metrics().rejectedCapacity, quint64{1});
    first.result.waitForFinished();
    QVERIFY(first.result.result());
    QCOMPARE(worker.metrics().processed, quint64{1});
    QCOMPARE(worker.metrics().inFlight, qsizetype{0});
    const quintptr mainThread = reinterpret_cast<quintptr>(QThread::currentThreadId());
    QVERIFY(activity->createdOn != mainThread);
    QCOMPARE(activity->readOn.load(), activity->createdOn.load());
    QVERIFY(worker.stop(&error));
    QVERIFY(!worker.isRunning());
    QCOMPARE(worker.submit(QStringLiteral("publication-1"), session(now),
                            welcome(), {QStringLiteral("configFirstApply")}).status,
             project::PublicationPreparationSubmitStatus::NotRunning);
}

QTEST_APPLESS_MAIN(TestPublicationPreparationWorker)
#include "test_publication_preparation_worker.moc"
