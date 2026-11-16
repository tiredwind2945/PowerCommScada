#include "powercommscada/project/ForwardPublicationWorkflow.h"

#include <QTest>

using namespace powercommscada::project;
using namespace powercommscada::integration::forward_;

namespace {

class StubModelValidator final : public IRuntimeModelValidator
{
public:
    bool accept = true;
    RuntimeModelValidation validate(QByteArrayView) const override
    { return {accept, accept ? QString() : QStringLiteral("MODEL_REJECTED")}; }
};

TrustedForwardPublication source()
{
    TrustedForwardPublication result;
    result.publicationId = QStringLiteral("publication-1");
    result.projectId = QStringLiteral("project-a");
    result.nodeId = QStringLiteral("node-1");
    result.revisionId = QStringLiteral("revision-4");
    result.initiatedBy = QStringLiteral("user-1");
    result.projectModelJson = QByteArrayLiteral("{\"schemaVersion\":6}");
    result.projectRowVersion = 2;
    result.revisionRowVersion = 3;
    return result;
}

ForwardWelcome session()
{
    ForwardWelcome result;
    result.nodeId = QStringLiteral("node-1");
    result.instanceId = QStringLiteral("instance-1");
    result.sessionEpoch = 9;
    result.maxBatchBytes = 4096;
    result.expectedConfigRevisions.insert(QStringLiteral("project-a"),
                                           QString{});
    return result;
}

powercommscada::identity::AuthorizationSnapshot authorization(
    bool allowPublish = true, bool allowActivate = false)
{
    using namespace powercommscada::identity;
    AuthorizationSnapshot snapshot;
    snapshot.authzVersion = 3;
    RoleBinding binding;
    binding.subjectId = QStringLiteral("user-1");
    binding.roleId = QStringLiteral("role-1");
    binding.projectId = QStringLiteral("project-a");
    binding.scopeType = ScopeType::Project;
    binding.scopeId = QStringLiteral("project-a");
    if (allowPublish) binding.permissions.insert(QStringLiteral("project.publish"));
    if (allowActivate) binding.permissions.insert(QStringLiteral("project.activate"));
    snapshot.bindings.append(binding);
    return snapshot;
}

ForwardConfigResult result(const ForwardConfigContext &context,
                           ForwardConfigPhase phase, QString actualRevision = {})
{
    return {context, phase, std::move(actualRevision), {}};
}

} // namespace

class TestForwardPublicationWorkflow : public QObject
{
    Q_OBJECT
private slots:
    void requiresTrustedRevisionAndFreshSource();
    void separatesNodeAppliedFromDurableCompletion();
    void treatsDisconnectAfterActivationAsUnknown();
    void rechecksSameBindingAuthorization();
    void rejectsUnvalidatedModel();
    void largeSingleModelRequiresNegotiatedCapability();
    void recognizesOnlyProvenRollback_data();
    void recognizesOnlyProvenRollback();
};

void TestForwardPublicationWorkflow::largeSingleModelRequiresNegotiatedCapability()
{
    StubModelValidator validator;
    auto large = source();
    large.projectModelJson.append(QByteArray(16 * 1024 * 1024, ' '));
    auto welcome = session();
    PrepareForwardConfig prepare;
    ForwardPublicationWorkflow legacy(validator);
    QVERIFY(!legacy.begin(large, welcome, authorization(), &prepare));
    QCOMPARE(legacy.state(), ForwardPublicationState::Idle);
    welcome.negotiatedCapabilities.insert(QStringLiteral("largeSingleModelV1"));
    ForwardPublicationWorkflow upgraded(validator);
    QVERIFY(upgraded.begin(large, welcome, authorization(), &prepare));
    QCOMPARE(prepare.projectModelJson.size(), large.projectModelJson.size());
}

void TestForwardPublicationWorkflow::requiresTrustedRevisionAndFreshSource()
{
    StubModelValidator validator;
    ForwardPublicationWorkflow workflow(validator);
    PrepareForwardConfig prepare;
    auto welcome = session();
    welcome.expectedConfigRevisions.insert(QStringLiteral("project-a"),
                                           QStringLiteral("revision-old"));
    QVERIFY(!workflow.begin(source(), welcome, authorization(), &prepare));
    QCOMPARE(workflow.state(), ForwardPublicationState::Idle);
    welcome = session();
    QVERIFY(workflow.begin(source(), welcome, authorization(), &prepare));
    QCOMPARE(workflow.state(), ForwardPublicationState::Preparing);
    QCOMPARE(prepare.context.configRevision, QStringLiteral("revision-4"));
    QVERIFY(!workflow.begin(source(), welcome, authorization(), &prepare));

    auto stale = result(prepare.context, ForwardConfigPhase::Prepared);
    stale.context.sessionEpoch = 8;
    QVERIFY(!workflow.receive(stale));
    QCOMPARE(workflow.state(), ForwardPublicationState::Preparing);
    auto prepared = result(prepare.context, ForwardConfigPhase::Prepared);
    prepared.context.modelSha256.clear(); // ConfigResult does not carry the model digest.
    QVERIFY(workflow.receive(prepared));
    QCOMPARE(workflow.state(), ForwardPublicationState::AwaitingReauthorization);

    ForwardConfigContext activate;
    auto changed = source();
    changed.projectModelJson.append(' ');
    QVERIFY(!workflow.reauthorizeAndActivate(changed, welcome, authorization(), &activate));
    changed = source();
    ++changed.revisionRowVersion;
    QVERIFY(!workflow.reauthorizeAndActivate(changed, welcome, authorization(), &activate));
    auto newSession = welcome;
    ++newSession.sessionEpoch;
    QVERIFY(!workflow.reauthorizeAndActivate(source(), newSession, authorization(), &activate));
    auto changedBaseline = welcome;
    changedBaseline.expectedConfigRevisions[QStringLiteral("project-a")]
        = QStringLiteral("revision-old");
    QVERIFY(!workflow.reauthorizeAndActivate(source(), changedBaseline,
                                             authorization(), &activate));
    QCOMPARE(workflow.state(), ForwardPublicationState::AwaitingReauthorization);
    QVERIFY(workflow.reauthorizeAndActivate(source(), welcome, authorization(), &activate));
    QCOMPARE(activate.publicationId, QStringLiteral("publication-1"));
    QCOMPARE(workflow.state(), ForwardPublicationState::Activating);
}

void TestForwardPublicationWorkflow::separatesNodeAppliedFromDurableCompletion()
{
    StubModelValidator validator;
    ForwardPublicationWorkflow workflow(validator);
    PrepareForwardConfig prepare;
    QVERIFY(workflow.begin(source(), session(), authorization(), &prepare));
    QVERIFY(workflow.receive(result(prepare.context, ForwardConfigPhase::Prepared)));
    ForwardConfigContext activate;
    QVERIFY(workflow.reauthorizeAndActivate(source(), session(), authorization(), &activate));
    QVERIFY(workflow.receive(result(activate, ForwardConfigPhase::Applied,
                                    QStringLiteral("revision-4"))));
    QCOMPARE(workflow.state(), ForwardPublicationState::NodeAppliedPendingCommit);
    QCOMPARE(workflow.actualRevision(), QStringLiteral("revision-4"));
    QVERIFY(workflow.recordCommitOutcome(true));
    QCOMPARE(workflow.state(), ForwardPublicationState::Completed);
    QVERIFY(!workflow.recordCommitOutcome(true));

    ForwardPublicationWorkflow uncertain(validator);
    QVERIFY(uncertain.begin(source(), session(), authorization(), &prepare));
    QVERIFY(uncertain.receive(result(prepare.context, ForwardConfigPhase::Prepared)));
    QVERIFY(uncertain.reauthorizeAndActivate(source(), session(), authorization(), &activate));
    QVERIFY(uncertain.receive(result(activate, ForwardConfigPhase::Applied,
                                     QStringLiteral("revision-4"))));
    QVERIFY(uncertain.recordCommitOutcome(false));
    QCOMPARE(uncertain.state(), ForwardPublicationState::ActualUnknown);

    ForwardPublicationWorkflow disconnectedDuringCommit(validator);
    QVERIFY(disconnectedDuringCommit.begin(source(), session(), authorization(), &prepare));
    QVERIFY(disconnectedDuringCommit.receive(
        result(prepare.context, ForwardConfigPhase::Prepared)));
    QVERIFY(disconnectedDuringCommit.reauthorizeAndActivate(
        source(), session(), authorization(), &activate));
    QVERIFY(disconnectedDuringCommit.receive(result(
        activate, ForwardConfigPhase::Applied, QStringLiteral("revision-4"))));
    disconnectedDuringCommit.sessionClosed();
    QCOMPARE(disconnectedDuringCommit.state(), ForwardPublicationState::ActualUnknown);
    QVERIFY(disconnectedDuringCommit.recordCommitOutcome(true));
    QCOMPARE(disconnectedDuringCommit.state(), ForwardPublicationState::Completed);
}

void TestForwardPublicationWorkflow::treatsDisconnectAfterActivationAsUnknown()
{
    StubModelValidator validator;
    ForwardPublicationWorkflow workflow(validator);
    PrepareForwardConfig prepare;
    QVERIFY(workflow.begin(source(), session(), authorization(), &prepare));
    QVERIFY(workflow.receive(result(prepare.context, ForwardConfigPhase::Prepared)));
    ForwardConfigContext activate;
    QVERIFY(workflow.reauthorizeAndActivate(source(), session(), authorization(), &activate));
    workflow.sessionClosed();
    QCOMPARE(workflow.state(), ForwardPublicationState::ActualUnknown);
    QVERIFY(!workflow.receive(result(activate, ForwardConfigPhase::Applied,
                                     QStringLiteral("revision-4"))));

    ForwardPublicationWorkflow mismatch(validator);
    QVERIFY(mismatch.begin(source(), session(), authorization(), &prepare));
    QVERIFY(mismatch.receive(result(prepare.context, ForwardConfigPhase::Prepared)));
    QVERIFY(mismatch.reauthorizeAndActivate(source(), session(), authorization(), &activate));
    QVERIFY(mismatch.receive(result(activate, ForwardConfigPhase::Applied,
                                    QStringLiteral("revision-other"))));
    QCOMPARE(mismatch.state(), ForwardPublicationState::ActualUnknown);

    ForwardPublicationWorkflow activationFailed(validator);
    QVERIFY(activationFailed.begin(source(), session(), authorization(), &prepare));
    QVERIFY(activationFailed.receive(result(prepare.context, ForwardConfigPhase::Prepared)));
    QVERIFY(activationFailed.reauthorizeAndActivate(source(), session(), authorization(), &activate));
    QVERIFY(activationFailed.receive(result(activate, ForwardConfigPhase::Failed)));
    QCOMPARE(activationFailed.state(), ForwardPublicationState::ActualUnknown);
}

void TestForwardPublicationWorkflow::recognizesOnlyProvenRollback_data()
{
    QTest::addColumn<ForwardConfigPhase>("phase");
    QTest::addColumn<QString>("actual");
    QTest::addColumn<QString>("code");
    QTest::addColumn<bool>("proven");
    QTest::newRow("restored") << ForwardConfigPhase::Failed << QString("revision-old")
        << QString("ACTIVATION_FAILED") << true;
    QTest::newRow("no-version") << ForwardConfigPhase::Failed << QString()
        << QString("ACTIVATION_FAILED") << false;
    QTest::newRow("wrong-version") << ForwardConfigPhase::Failed << QString("revision-other")
        << QString("ACTIVATION_FAILED") << false;
    QTest::newRow("wrong-error") << ForwardConfigPhase::Failed << QString("revision-old")
        << QString("ACTUAL_UNKNOWN") << false;
    QTest::newRow("explicitly-unknown") << ForwardConfigPhase::ActualUnknown
        << QString("revision-old") << QString("ACTUAL_UNKNOWN") << false;
    QTest::newRow("rejected-activation") << ForwardConfigPhase::Rejected
        << QString("revision-old") << QString("NOT_PREPARED") << false;
}

void TestForwardPublicationWorkflow::recognizesOnlyProvenRollback()
{
    QFETCH(ForwardConfigPhase, phase);
    QFETCH(QString, actual);
    QFETCH(QString, code);
    QFETCH(bool, proven);
    StubModelValidator validator;
    ForwardPublicationWorkflow workflow(validator);
    auto publication = source();
    publication.expectedActualRevision = QStringLiteral("revision-old");
    auto welcome = session();
    welcome.expectedConfigRevisions[publication.projectId] = publication.expectedActualRevision;
    PrepareForwardConfig prepare;
    QVERIFY(workflow.begin(publication, welcome, authorization(), &prepare));
    QVERIFY(workflow.receive(result(prepare.context, ForwardConfigPhase::Prepared,
                                    publication.expectedActualRevision)));
    ForwardConfigContext activate;
    QVERIFY(workflow.reauthorizeAndActivate(publication, welcome, authorization(), &activate));
    auto receipt = result(activate, phase, actual);
    receipt.errorCode = code;
    QVERIFY(workflow.receive(receipt));
    QCOMPARE(workflow.state(), proven ? ForwardPublicationState::Failed
                                     : ForwardPublicationState::ActualUnknown);
    QVERIFY(workflow.actualRevision().isEmpty()); // No candidate may be committed.
    QVERIFY(!workflow.recordCommitOutcome(true));
    workflow.sessionClosed();
    QCOMPARE(workflow.state(), proven ? ForwardPublicationState::Failed
                                     : ForwardPublicationState::ActualUnknown);
}

void TestForwardPublicationWorkflow::rechecksSameBindingAuthorization()
{
    auto activation = source();
    activation.activationRequired = true;
    StubModelValidator validator;
    ForwardPublicationWorkflow denied(validator);
    PrepareForwardConfig prepare;
    QVERIFY(!denied.begin(activation, session(), authorization(true, false),
                          &prepare));
    QVERIFY(denied.begin(activation, session(), authorization(true, true),
                         &prepare));
    QVERIFY(denied.receive(result(prepare.context, ForwardConfigPhase::Prepared)));
    ForwardConfigContext activate;
    auto revoked = authorization(false, false);
    revoked.authzVersion = 4;
    QVERIFY(!denied.reauthorizeAndActivate(activation, session(), revoked,
                                           &activate));
    QCOMPARE(denied.state(), ForwardPublicationState::AwaitingReauthorization);
    auto old = authorization(true, true);
    old.authzVersion = 2;
    QVERIFY(!denied.reauthorizeAndActivate(activation, session(), old,
                                           &activate));
    auto renewed = authorization(true, true);
    renewed.authzVersion = 4;
    QVERIFY(denied.reauthorizeAndActivate(activation, session(), renewed,
                                          &activate));
}

void TestForwardPublicationWorkflow::rejectsUnvalidatedModel()
{
    StubModelValidator validator;
    validator.accept = false;
    ForwardPublicationWorkflow workflow(validator);
    PrepareForwardConfig prepare;
    QVERIFY(!workflow.begin(source(), session(), authorization(), &prepare));
    QCOMPARE(workflow.state(), ForwardPublicationState::Idle);
}

QTEST_APPLESS_MAIN(TestForwardPublicationWorkflow)
#include "test_forward_publication_workflow.moc"
