#include "powercommscada/integration/forward/ForwardHello.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

using namespace powercommscada::integration::forward_;

namespace {

QJsonObject helloObject()
{
    return {
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), QStringLiteral("ForwardHello")},
        {QStringLiteral("nodeId"), QStringLiteral("node-1")},
        {QStringLiteral("instanceId"), QStringLiteral("instance-8")},
        {QStringLiteral("machineIdentityId"), QStringLiteral("machine-1")},
        {QStringLiteral("mode"), QStringLiteral("managed")},
        {QStringLiteral("appliedConfigRevision"), QStringLiteral("revision-3")},
        {QStringLiteral("capabilities"), QJsonArray{QStringLiteral("pointUpdateBatch"),
                                                    QStringLiteral("pointSnapshotCursor")}},
        {QStringLiteral("maxBatchBytes"), 65536},
        {QStringLiteral("supportedValueKinds"),
         QJsonArray{QStringLiteral("singlePoint"), QStringLiteral("doublePoint")}},
        {QStringLiteral("sourceProtocols"), QJsonArray{QStringLiteral("modbusTcp")}},
    };
}

bool decode(const QJsonObject &object, ForwardHello *hello)
{
    return ForwardHelloCodec::decode(
        QJsonDocument(object).toJson(QJsonDocument::Compact), hello);
}

RegisteredForwardNode registration()
{
    return {QStringLiteral("node-1"), QStringLiteral("machine-1"), true, true,
            {QStringLiteral("project-1")}};
}

ForwardHelloAdmissionResult admit(
    const ForwardHello &hello,
    QStringView authenticatedIdentity = u"machine-1",
    std::optional<RegisteredForwardNode> registered = registration())
{
    return ForwardHelloAdmission::evaluate(
        hello, authenticatedIdentity, registered,
        {QStringLiteral("pointUpdateBatch"), QStringLiteral("pointSnapshotCursor")},
        {QStringLiteral("doublePoint")}, {QStringLiteral("modbusTcp")});
}

}  // namespace

class TestForwardHello : public QObject
{
    Q_OBJECT

private slots:
    void readsCrossRepositoryContractExample();
    void decodesAndNegotiatesRegisteredScope();
    void rejectsMalformedHandshake();
    void requiresAuthenticatedRegisteredManagedNode();
    void requiresDeclaredCapabilities();
};

void TestForwardHello::readsCrossRepositoryContractExample()
{
    QFile file(QStringLiteral(FORWARD_CONTRACT_DIR "/examples/forward-hello.json"));
    QVERIFY(file.open(QIODevice::ReadOnly));
    ForwardHello hello;
    QVERIFY(ForwardHelloCodec::decode(file.readAll(), &hello));
    QCOMPARE(hello.nodeId, QStringLiteral("node-1"));
    QCOMPARE(hello.mode, ForwardMode::Managed);
    QCOMPARE(hello.appliedConfigRevision, QStringLiteral("revision-3"));
    QVERIFY(hello.capabilities.contains(QStringLiteral("pointUpdateBatch")));
}

void TestForwardHello::decodesAndNegotiatesRegisteredScope()
{
    ForwardHello hello;
    QVERIFY(decode(helloObject(), &hello));
    QCOMPARE(hello.nodeId, QStringLiteral("node-1"));
    QCOMPARE(hello.appliedConfigRevision, QStringLiteral("revision-3"));
    QCOMPARE(hello.maxBatchBytes, 65536);
    const auto result = admit(hello);
    QCOMPARE(result.outcome, ForwardHelloAdmissionOutcome::EligibleForSession);
    QCOMPARE(result.negotiatedMaxBatchBytes, 65536);
    QCOMPARE(result.authorizedProjectIds, QSet<QString>{QStringLiteral("project-1")});
}

void TestForwardHello::rejectsMalformedHandshake()
{
    ForwardHello hello;
    QJsonObject object = helloObject();
    object.insert(QStringLiteral("projectId"), QStringLiteral("forged-project"));
    QVERIFY(!decode(object, &hello));

    object = helloObject();
    object.insert(QStringLiteral("protocolVersion"), QStringLiteral("2"));
    QVERIFY(!decode(object, &hello));

    object = helloObject();
    object.insert(QStringLiteral("maxBatchBytes"), 1.5);
    QVERIFY(!decode(object, &hello));

    object = helloObject();
    object.insert(QStringLiteral("capabilities"),
                  QJsonArray{QStringLiteral("pointUpdateBatch"),
                             QStringLiteral("pointUpdateBatch")});
    QVERIFY(!decode(object, &hello));

    object = helloObject();
    object.insert(QStringLiteral("appliedConfigRevision"), QJsonValue::Null);
    QVERIFY(decode(object, &hello));
    QVERIFY(hello.appliedConfigRevision.isEmpty());
    const QByteArray oversized(ForwardHelloCodec::MaximumPayloadBytes + 1, ' ');
    QVERIFY(!ForwardHelloCodec::decode(oversized, &hello));
}

void TestForwardHello::requiresAuthenticatedRegisteredManagedNode()
{
    ForwardHello hello;
    QVERIFY(decode(helloObject(), &hello));
    QCOMPARE(admit(hello, u"").outcome,
             ForwardHelloAdmissionOutcome::Unauthenticated);
    QCOMPARE(admit(hello, u"machine-1", std::nullopt).outcome,
             ForwardHelloAdmissionOutcome::RegistrationRequired);
    QCOMPARE(admit(hello, u"machine-2").outcome,
             ForwardHelloAdmissionOutcome::IdentityMismatch);
    QCOMPARE(admit(hello, u"machine-2", std::nullopt).outcome,
             ForwardHelloAdmissionOutcome::IdentityMismatch);

    auto wrongNode = registration();
    wrongNode.nodeId = QStringLiteral("node-2");
    QCOMPARE(admit(hello, u"machine-1", wrongNode).outcome,
             ForwardHelloAdmissionOutcome::IdentityMismatch);

    auto record = registration();
    record.enabled = false;
    QCOMPARE(admit(hello, u"machine-1", record).outcome,
             ForwardHelloAdmissionOutcome::DisabledOrUnmanaged);
    record = registration();
    record.managed = false;
    QCOMPARE(admit(hello, u"machine-1", record).outcome,
             ForwardHelloAdmissionOutcome::DisabledOrUnmanaged);
    record = registration();
    record.projectIds.clear();
    QCOMPARE(admit(hello, u"machine-1", record).outcome,
             ForwardHelloAdmissionOutcome::DisabledOrUnmanaged);

    QJsonObject independent = helloObject();
    independent.insert(QStringLiteral("mode"), QStringLiteral("independent"));
    QVERIFY(decode(independent, &hello));
    QCOMPARE(admit(hello).outcome,
             ForwardHelloAdmissionOutcome::DisabledOrUnmanaged);
}

void TestForwardHello::requiresDeclaredCapabilities()
{
    ForwardHello hello;
    QVERIFY(decode(helloObject(), &hello));
    hello.capabilities.remove(QStringLiteral("pointSnapshotCursor"));
    QCOMPARE(admit(hello).outcome,
             ForwardHelloAdmissionOutcome::CapabilityMismatch);
    QVERIFY(decode(helloObject(), &hello));
    hello.supportedValueKinds.remove(QStringLiteral("doublePoint"));
    QCOMPARE(admit(hello).outcome,
             ForwardHelloAdmissionOutcome::CapabilityMismatch);
    QVERIFY(decode(helloObject(), &hello));
    hello.sourceProtocols.remove(QStringLiteral("modbusTcp"));
    QCOMPARE(admit(hello).outcome,
             ForwardHelloAdmissionOutcome::CapabilityMismatch);
}

QTEST_GUILESS_MAIN(TestForwardHello)
#include "test_forward_hello.moc"
