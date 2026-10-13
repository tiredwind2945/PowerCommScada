#include "powercommscada/app/ControlAuthorizationQueue.h"
#include <QMap>
#include <QTest>

using namespace powercommscada;
namespace {
control::ControlCommand command(QString id,QString actor,QString point){
    control::ControlCommand c;c.projectId="project-1";c.commandId=id;c.idempotencyKey="key-"+id;
    c.actor={actor,actor=="operator-a"?QStringLiteral("11111111-1111-4111-8111-111111111111"):QStringLiteral("22222222-2222-4222-8222-222222222222"),3};
    c.target.targetId="target-"+point;c.target.nodeId="node-1";c.target.pointId=point;c.target.targetBindingId="binding-"+point;
    c.target.configRevision="revision-1";c.target.sourceGeneration="1";c.target.approvalRequired=false;c.target.enabled=true;
    c.createdAtUtc=c.updatedAtUtc=QDateTime::currentDateTimeUtc();c.deadlineUtc=c.createdAtUtc.addSecs(120);
    c.executionGeneration=9;c.status=control::ControlStatus::Dispatching;c.requestSha256=control::controlCommandDigest(c);
    return c;
}
QJsonObject challenge(const control::ControlCommand&c,QString id){
    return {{"protocolVersion",1},{"messageType","ControlAuthorizationCheck"},{"requestId",id},
        {"commandId",c.commandId},{"projectId",c.projectId},{"nodeId",c.target.nodeId},{"instanceId","instance-1"},
        {"sessionEpoch",QString::number(c.executionGeneration)},{"requestSha256",QString::fromLatin1(c.requestSha256)}};
}
class ChallengeBus final:public QObject {
    Q_OBJECT
signals:
    void requested(const QJsonObject&request);
};
}
class TestControlAuthorizationQueue final:public QObject {
    Q_OBJECT
private slots:
    void sharedSignalCannotAuthorizeAnotherActorsCommand();
    void staleOrTamperedCorrelationDoesNotConsumeCapacity();
    void overloadRejectsWithoutDiscardingPreviouslyAdmittedChecks();
};

void TestControlAuthorizationQueue::sharedSignalCannotAuthorizeAnotherActorsCommand(){
    const auto a=command("command-a","operator-a","point-a"),b=command("command-b","operator-b","point-b");
    QVERIFY(control::validateControlCommand(a));QVERIFY(control::validateControlCommand(b));
    app::ControlAuthorizationQueue checksA,checksB;ChallengeBus node;QObject contextA,contextB;
    int deliveriesA=0,deliveriesB=0;
    connect(&node,&ChallengeBus::requested,&contextA,[&](const QJsonObject&r){++deliveriesA;checksA.enqueue(a,r);});
    connect(&node,&ChallengeBus::requested,&contextB,[&](const QJsonObject&r){++deliveriesB;checksB.enqueue(b,r);});
    // Both dispatch contexts share one TLS session and receive both signals.
    // A loses permission after its original grant, while B remains authorized.
    bool aAllowed=false,bAllowed=true;QMap<QString,QJsonObject>replies;
    node.requested(challenge(a,"a-execute-check"));node.requested(challenge(b,"b-execute-check"));
    QCOMPARE(deliveriesA,2);QCOMPARE(deliveriesB,2);
    auto respond=[&](app::ControlAuthorizationQueue&queue,const control::ControlCommand&owner,bool allowed){
        for(auto r=queue.take();!r.isEmpty();r=queue.take()){
            QCOMPARE(r["commandId"].toString(),owner.commandId);
            const auto requestId=r["requestId"].toString();QVERIFY(!replies.contains(requestId));
            r["authorized"]=allowed;r["checkedActor"]=owner.actor.actorId;replies.insert(requestId,r);
        }
    };
    respond(checksA,a,aAllowed);respond(checksB,b,bAllowed);
    QCOMPARE(replies.size(),2);QVERIFY(!replies["a-execute-check"]["authorized"].toBool());
    QCOMPARE(replies["a-execute-check"]["checkedActor"].toString(),QStringLiteral("operator-a"));
    QVERIFY(replies["b-execute-check"]["authorized"].toBool());
    QCOMPARE(replies["b-execute-check"]["checkedActor"].toString(),QStringLiteral("operator-b"));
    // The same ownership rule also applies to the distinct precommit check.
    node.requested(challenge(a,"a-commit-check"));node.requested(challenge(b,"b-commit-check"));
    respond(checksA,a,aAllowed);respond(checksB,b,bAllowed);
    QCOMPARE(replies.size(),4);QVERIFY(!replies["a-commit-check"]["authorized"].toBool());
    QVERIFY(replies["b-commit-check"]["authorized"].toBool());
}

void TestControlAuthorizationQueue::staleOrTamperedCorrelationDoesNotConsumeCapacity(){
    const auto a=command("command-a","operator-a","point-a");app::ControlAuthorizationQueue queue;
    const auto original=challenge(a,"check-1");
    const QMap<QString,QString>changes{{"commandId","command-other"},{"projectId","project-other"},
        {"requestSha256",QString(64,'0')},{"nodeId","node-other"},{"sessionEpoch","8"}};
    for(auto i=changes.begin();i!=changes.end();++i){auto altered=original;altered[i.key()]=i.value();
        QCOMPARE(queue.enqueue(a,altered),app::ControlAuthorizationQueue::Admission::Unrelated);QVERIFY(queue.take().isEmpty());}
    QCOMPARE(queue.enqueue(a,original),app::ControlAuthorizationQueue::Admission::Accepted);
    QCOMPARE(queue.take(),original);QVERIFY(queue.take().isEmpty());
}

void TestControlAuthorizationQueue::overloadRejectsWithoutDiscardingPreviouslyAdmittedChecks(){
    const auto a=command("command-a","operator-a","point-a"),b=command("command-b","operator-b","point-b");
    app::ControlAuthorizationQueue queue;const auto execute=challenge(a,"execute"),commit=challenge(a,"commit");
    QCOMPARE(queue.enqueue(a,execute),app::ControlAuthorizationQueue::Admission::Accepted);
    QCOMPARE(queue.enqueue(a,commit),app::ControlAuthorizationQueue::Admission::Accepted);
    // Another command cannot fill, drain or evict this command's authorization queue.
    QCOMPARE(queue.enqueue(a,challenge(b,"other")),app::ControlAuthorizationQueue::Admission::Unrelated);
    QCOMPARE(queue.enqueue(a,challenge(a,"overflow")),app::ControlAuthorizationQueue::Admission::Overloaded);
    QCOMPARE(queue.take(),execute);QCOMPARE(queue.take(),commit);QVERIFY(queue.take().isEmpty());
}
QTEST_GUILESS_MAIN(TestControlAuthorizationQueue)
#include "test_control_authorization_queue.moc"
