#include "powercommscada/project/EngineeringGenerationOperation.h"
#include "powercommscada/project/EngineeringGenerationRecoveryProof.h"
#include "powercommscada/project/EngineeringSetup.h"
#include <QTest>
#include <limits>

using namespace powercommscada::project;
namespace {
EngineeringGenerationBinding binding() {
    return {"project", "draft", "operation", "actor", "session", QByteArray(64, 'a'), QByteArray(32, 'e'), 1, 2};
}
EngineeringGenerationOperation registered() { return {binding()}; }
}
class EngineeringGenerationOperationTest : public QObject {
    Q_OBJECT
private slots:
    void trustedRequestBinding() {
        QJsonObject body{{"schemaVersion","1"},{"projectId","project"},{"revisionId","draft"},
            {"operationId","operation"},{"expectedSetupRowVersion","1"},{"expectedRevisionRowVersion","2"},
            {"planSha256",QString(64,'a')},{"planToken",QString(64,'b')},
            {"planCreatedAtUtc","2026-11-16T00:00:00.000Z"}};
        const QByteArray epoch(32,'e');
        const auto built=bindEngineeringGenerationRequest(body,u"actor",u"session",epoch);
        QVERIFY(built); QCOMPARE(built->requestSha256,engineeringDigest(body));
        QCOMPARE(built->actorUserId,QStringLiteral("actor")); QCOMPARE(built->sessionId,QStringLiteral("session"));
        QCOMPARE(built->recoveryEpoch,epoch); QCOMPARE(built->expectedSetupRowVersion,quint64(1));
        QCOMPARE(built->expectedRevisionRowVersion,quint64(2));
        auto changed=body;changed["planToken"]=QString(64,'c');
        const auto other=bindEngineeringGenerationRequest(changed,u"actor",u"session",epoch);
        QVERIFY(other);QVERIFY(other->requestSha256!=built->requestSha256);
        changed=body;changed["actorUserId"]="other";
        QVERIFY(!bindEngineeringGenerationRequest(changed,u"actor",u"session",epoch));
        changed=body;changed["expectedSetupRowVersion"]="01";
        QVERIFY(!bindEngineeringGenerationRequest(changed,u"actor",u"session",epoch));
        changed=body;changed["expectedRevisionRowVersion"]="0";
        QVERIFY(!bindEngineeringGenerationRequest(changed,u"actor",u"session",epoch));
        changed=body;changed["expectedSetupRowVersion"]="18446744073709551615";
        QVERIFY(!bindEngineeringGenerationRequest(changed,u"actor",u"session",epoch));
        changed=body;changed["planCreatedAtUtc"]="2026-11-16T00:00:00Z";
        QVERIFY(!bindEngineeringGenerationRequest(changed,u"actor",u"session",epoch));
        changed=body;changed["stage"]="layout";
        QVERIFY(bindEngineeringGenerationRequest(changed,u"actor",u"session",epoch));
        changed["stage"]="runtime";
        QVERIFY(!bindEngineeringGenerationRequest(changed,u"actor",u"session",epoch));
        QVERIFY(!bindEngineeringGenerationRequest(body,u"actor",u"",epoch));
        QVERIFY(!bindEngineeringGenerationRequest(body,u"actor",u"session",QByteArray(31,'e')));
        // Prepare must supply the ID: a request cannot have an arbitrary old ID
        // signed by presenting it as a fresh one.
        QVERIFY(!prepareEngineeringGenerationRequest(body,u"actor",u"session",epoch));
        body.remove("operationId");
        const auto prepared=prepareEngineeringGenerationRequest(body,u"actor",u"session",epoch);
        const auto second=prepareEngineeringGenerationRequest(body,u"actor",u"session",epoch);
        QVERIFY(prepared);QVERIFY(second);
        QVERIFY(prepared->binding().operationId.startsWith("gen-"));
        QCOMPARE(prepared->binding().operationId.size(),52);
        QVERIFY(prepared->binding().operationId!=second->binding().operationId);
        QCOMPARE(prepared->request().value("operationId").toString(),prepared->binding().operationId);
        QCOMPARE(prepared->binding().requestSha256,engineeringDigest(prepared->request()));
        auto reconstituted=bindEngineeringGenerationRequest(prepared->request(),u"actor",u"session",epoch);
        QVERIFY(reconstituted);QCOMPARE(reconstituted->requestSha256,prepared->binding().requestSha256);
    }
    void freshnessProofBindsCompleteRequestAndCurrentSession() {
        QJsonObject request{{"schemaVersion","1"},{"projectId","project"},{"revisionId","draft"},
            {"expectedSetupRowVersion","1"},{"expectedRevisionRowVersion","2"},
            {"planSha256",QString(64,'a')},{"planToken",QString(64,'b')},
            {"planCreatedAtUtc","2026-11-16T00:00:00.000Z"}};
        const QByteArray epoch(32,'e'),key(32,'k');
        const auto prepared=prepareEngineeringGenerationRequest(request,u"actor",u"session",epoch);QVERIFY(prepared);
        const auto proof=issueEngineeringGenerationFreshnessProof(*prepared,key);
        QCOMPARE(proof.size(),43);QVERIFY(!proof.contains('='));
        QVERIFY(verifyEngineeringGenerationFreshnessProof(prepared->binding(),proof,key,u"actor",u"session",epoch));
        // Reconstructing the binding after a service restart requires only the
        // externally retained key, original request and trusted identity.
        const auto reconstructed=bindEngineeringGenerationRequest(prepared->request(),u"actor",u"session",epoch);
        QVERIFY(reconstructed);
        QVERIFY(verifyEngineeringGenerationFreshnessProof(*reconstructed,proof,key,u"actor",u"session",epoch));
        QVERIFY(issueEngineeringGenerationFreshnessProof(*prepared,{}).isEmpty());
        QVERIFY(issueEngineeringGenerationFreshnessProof(*prepared,QByteArray(31,'k')).isEmpty());
        QVERIFY(!verifyEngineeringGenerationFreshnessProof(prepared->binding(),proof,QByteArray(32,'x'),u"actor",u"session",epoch));
        QVERIFY(!verifyEngineeringGenerationFreshnessProof(prepared->binding(),proof,key,u"other",u"session",epoch));
        QVERIFY(!verifyEngineeringGenerationFreshnessProof(prepared->binding(),proof,key,u"actor",u"other",epoch));
        QVERIFY(!verifyEngineeringGenerationFreshnessProof(prepared->binding(),proof,key,u"actor",u"session",QByteArray(32,'x')));
        QVERIFY(!verifyEngineeringGenerationFreshnessProof(prepared->binding(),proof+"=",key,u"actor",u"session",epoch));
        auto altered=proof;altered[0]=altered[0]=='A'?'B':'A';
        QVERIFY(!verifyEngineeringGenerationFreshnessProof(prepared->binding(),altered,key,u"actor",u"session",epoch));
        altered=proof;altered[42]='=';
        QVERIFY(!verifyEngineeringGenerationFreshnessProof(prepared->binding(),altered,key,u"actor",u"session",epoch));
        const auto b=prepared->binding();
        auto other=b;other.projectId="other";
        QVERIFY(!verifyEngineeringGenerationFreshnessProof(other,proof,key,u"actor",u"session",epoch));
        other=b;other.revisionId="other";
        QVERIFY(!verifyEngineeringGenerationFreshnessProof(other,proof,key,u"actor",u"session",epoch));
        other=b;other.operationId="other";
        QVERIFY(!verifyEngineeringGenerationFreshnessProof(other,proof,key,u"actor",u"session",epoch));
        other=b;other.actorUserId="other";
        QVERIFY(!verifyEngineeringGenerationFreshnessProof(other,proof,key,u"other",u"session",epoch));
        other=b;other.sessionId="other";
        QVERIFY(!verifyEngineeringGenerationFreshnessProof(other,proof,key,u"actor",u"other",epoch));
        other=b;other.requestSha256=QByteArray(64,'c');
        QVERIFY(!verifyEngineeringGenerationFreshnessProof(other,proof,key,u"actor",u"session",epoch));
        other=b;other.recoveryEpoch=QByteArray(32,'x');
        QVERIFY(!verifyEngineeringGenerationFreshnessProof(other,proof,key,u"actor",u"session",other.recoveryEpoch));
        other=b;++other.expectedSetupRowVersion;
        QVERIFY(!verifyEngineeringGenerationFreshnessProof(other,proof,key,u"actor",u"session",epoch));
        other=b;++other.expectedRevisionRowVersion;
        QVERIFY(!verifyEngineeringGenerationFreshnessProof(other,proof,key,u"actor",u"session",epoch));
    }
    void recoverableProofSeparatesRecoveryFromDispatch() {
        QJsonObject request{{"schemaVersion","1"},{"projectId","project"},{"revisionId","draft"},
            {"expectedSetupRowVersion","1"},{"expectedRevisionRowVersion","2"},
            {"planSha256",QString(64,'a')},{"planToken",QString(64,'b')},
            {"planCreatedAtUtc","2026-11-16T00:00:00.000Z"}};
        const QByteArray epoch(32,'e'),key(32,'k');
        const auto prepared=prepareEngineeringGenerationRequest(request,u"actor",u"original-session",epoch);QVERIFY(prepared);
        const auto proof=issueRecoverableEngineeringGenerationProof(*prepared,key);
        QVERIFY(proof.size()>=40&&proof.size()<=124);QVERIFY(!proof.contains('='));
        QVERIFY(proof!=issueRecoverableEngineeringGenerationProof(*prepared,key));
        QVERIFY(issueRecoverableEngineeringGenerationProof(*prepared,{}).isEmpty());
        const auto id=engineeringGenerationRecoveryIdentity(prepared->binding());
        auto recovered=recoverEngineeringGenerationProof(id,proof,key,u"actor",u"new-session",epoch);
        QVERIFY(recovered);QCOMPARE(recovered->sessionId,QStringLiteral("original-session"));
        QCOMPARE(recovered->requestSha256,prepared->binding().requestSha256);
        QVERIFY(!verifyRecoverableEngineeringGenerationProofForDispatch(prepared->binding(),proof,key,u"actor",u"new-session",epoch));
        QVERIFY(verifyRecoverableEngineeringGenerationProofForDispatch(prepared->binding(),proof,key,u"actor",u"original-session",epoch));
        QVERIFY(!recoverEngineeringGenerationProof(id,proof,key,u"other",u"new-session",epoch));
        QVERIFY(!recoverEngineeringGenerationProof(id,proof,key,u"actor",u"",epoch));
        QVERIFY(!recoverEngineeringGenerationProof(id,proof,key,u"actor",u"new-session",QByteArray(32,'x')));
        QVERIFY(!recoverEngineeringGenerationProof(id,proof,QByteArray(32,'x'),u"actor",u"new-session",epoch));
        QVERIFY(!recoverEngineeringGenerationProof(id,proof+"=",key,u"actor",u"new-session",epoch));
        const auto raw=QByteArray::fromBase64(proof,QByteArray::Base64UrlEncoding);
        for(const auto offset:{0,1,13,int(raw.size()-1)}){
            auto changed=raw;changed[offset]^=1;const auto altered=changed.toBase64(QByteArray::Base64UrlEncoding|QByteArray::OmitTrailingEquals);
            QVERIFY(!recoverEngineeringGenerationProof(id,altered,key,u"actor",u"new-session",epoch));
        }
        auto changed=id;changed.projectId="other";QVERIFY(!recoverEngineeringGenerationProof(changed,proof,key,u"actor",u"new-session",epoch));
        changed=id;changed.revisionId="other";QVERIFY(!recoverEngineeringGenerationProof(changed,proof,key,u"actor",u"new-session",epoch));
        changed=id;changed.operationId="other";QVERIFY(!recoverEngineeringGenerationProof(changed,proof,key,u"actor",u"new-session",epoch));
        changed=id;changed.actorUserId="other";QVERIFY(!recoverEngineeringGenerationProof(changed,proof,key,u"other",u"new-session",epoch));
        changed=id;changed.requestSha256=QByteArray(64,'c');QVERIFY(!recoverEngineeringGenerationProof(changed,proof,key,u"actor",u"new-session",epoch));
        changed=id;changed.recoveryEpoch=QByteArray(32,'x');QVERIFY(!recoverEngineeringGenerationProof(changed,proof,key,u"actor",u"new-session",changed.recoveryEpoch));
        changed=id;++changed.expectedSetupRowVersion;QVERIFY(!recoverEngineeringGenerationProof(changed,proof,key,u"actor",u"new-session",epoch));
        changed=id;++changed.expectedRevisionRowVersion;QVERIFY(!recoverEngineeringGenerationProof(changed,proof,key,u"actor",u"new-session",epoch));
    }
    void registrationAndIdentity() {
        auto b = binding();
        auto created = registerEngineeringGeneration(b, b.recoveryEpoch, {});
        QCOMPARE(created.decision, EngineeringGenerationDecision::Applied);
        QVERIFY(created.operation);
        QCOMPARE(registerEngineeringGeneration(b, b.recoveryEpoch, created.operation).decision, EngineeringGenerationDecision::Replay);
        auto other = b; other.sessionId = "another";
        QCOMPARE(registerEngineeringGeneration(other, other.recoveryEpoch, created.operation).decision, EngineeringGenerationDecision::BindingMismatch);
        other = b; other.actorUserId = "other";
        QCOMPARE(registerEngineeringGeneration(other, other.recoveryEpoch, created.operation).decision, EngineeringGenerationDecision::BindingMismatch);
        other = b; other.requestSha256 = QByteArray(64, 'b');
        QCOMPARE(registerEngineeringGeneration(other, other.recoveryEpoch, created.operation).decision, EngineeringGenerationDecision::BindingMismatch);
        other = b; other.revisionId = "other";
        QCOMPARE(registerEngineeringGeneration(other, other.recoveryEpoch, created.operation).decision, EngineeringGenerationDecision::BindingMismatch);
        other = b; other.projectId = "other";
        QCOMPARE(registerEngineeringGeneration(other, other.recoveryEpoch, created.operation).decision, EngineeringGenerationDecision::BindingMismatch);
        other = b; other.operationId = "other";
        QCOMPARE(registerEngineeringGeneration(other, other.recoveryEpoch, created.operation).decision, EngineeringGenerationDecision::BindingMismatch);
        other = b; other.expectedSetupRowVersion++;
        QCOMPARE(registerEngineeringGeneration(other, other.recoveryEpoch, created.operation).decision, EngineeringGenerationDecision::BindingMismatch);
        other = b; other.expectedRevisionRowVersion++;
        QCOMPARE(registerEngineeringGeneration(other, other.recoveryEpoch, created.operation).decision, EngineeringGenerationDecision::BindingMismatch);
        QCOMPARE(registerEngineeringGeneration(b, QByteArray(32, 'n'), {}).decision, EngineeringGenerationDecision::EpochMismatch);
        other = b; other.requestSha256 = QByteArray(64, 'A');
        QCOMPARE(registerEngineeringGeneration(other, other.recoveryEpoch, {}).decision, EngineeringGenerationDecision::Invalid);
        other = b; other.sessionId.clear();
        QCOMPARE(registerEngineeringGeneration(other, other.recoveryEpoch, {}).decision, EngineeringGenerationDecision::Invalid);
        other = b; other.expectedRevisionRowVersion = 0;
        QCOMPARE(registerEngineeringGeneration(other, other.recoveryEpoch, {}).decision, EngineeringGenerationDecision::Invalid);
        other = b; other.expectedSetupRowVersion = std::numeric_limits<quint64>::max();
        QCOMPARE(registerEngineeringGeneration(other, other.recoveryEpoch, {}).decision, EngineeringGenerationDecision::Invalid);
        other = b; other.expectedRevisionRowVersion = std::numeric_limits<quint64>::max();
        QCOMPARE(registerEngineeringGeneration(other, other.recoveryEpoch, {}).decision, EngineeringGenerationDecision::Invalid);
        other = b; other.expectedSetupRowVersion = 0;
        QCOMPARE(registerEngineeringGeneration(other, other.recoveryEpoch, {}).decision, EngineeringGenerationDecision::Applied);
    }
    void terminalImmutabilityAndReplay() {
        const auto b = binding(); const auto op = registered();
        for (const auto state : {EngineeringGenerationState::Committed, EngineeringGenerationState::Sealed, EngineeringGenerationState::Rejected}) {
            EngineeringGenerationTerminal evidence;
            if (state == EngineeringGenerationState::Committed) evidence = {2, 3, {}};
            if (state == EngineeringGenerationState::Rejected) evidence.rejectionCode = "PLAN_BLOCKED";
            const auto changed = transitionEngineeringGeneration(op, b, b.recoveryEpoch, state, evidence);
            QCOMPARE(changed.decision, EngineeringGenerationDecision::Applied); QVERIFY(changed.operation);
            QCOMPARE(transitionEngineeringGeneration(*changed.operation, b, b.recoveryEpoch, state, evidence).decision, EngineeringGenerationDecision::Replay);
            for (const auto next : {EngineeringGenerationState::Committed, EngineeringGenerationState::Sealed, EngineeringGenerationState::Rejected}) {
                if (state == next) continue;
                EngineeringGenerationTerminal nextEvidence;
                if (next == EngineeringGenerationState::Committed) nextEvidence = {2, 3, {}};
                if (next == EngineeringGenerationState::Rejected) nextEvidence.rejectionCode = "PLAN_BLOCKED";
                QCOMPARE(transitionEngineeringGeneration(*changed.operation, b, b.recoveryEpoch, next, nextEvidence).decision, EngineeringGenerationDecision::Conflict);
            }
        }
        auto committed = transitionEngineeringGeneration(op, b, b.recoveryEpoch, EngineeringGenerationState::Committed, {2, 3, {}});
        QCOMPARE(transitionEngineeringGeneration(*committed.operation, b, b.recoveryEpoch, EngineeringGenerationState::Committed, {2, 4, {}}).decision, EngineeringGenerationDecision::Invalid);
        QCOMPARE(transitionEngineeringGeneration(op, b, b.recoveryEpoch, EngineeringGenerationState::Committed, {3, 3, {}}).decision, EngineeringGenerationDecision::Invalid);
        auto forged = *committed.operation; forged.terminal.revisionRowVersion = 4;
        QVERIFY(!validateEngineeringGenerationOperation(forged));
        QCOMPARE(transitionEngineeringGeneration(op, b, b.recoveryEpoch, EngineeringGenerationState::Committed).decision, EngineeringGenerationDecision::Invalid);
        QCOMPARE(transitionEngineeringGeneration(op, b, b.recoveryEpoch, EngineeringGenerationState::Rejected, {0, 0, ""}).decision, EngineeringGenerationDecision::Invalid);
        QCOMPARE(transitionEngineeringGeneration(op, b, b.recoveryEpoch, EngineeringGenerationState::Sealed, {1, 1, {}}).decision, EngineeringGenerationDecision::Invalid);
    }
    void recoveryAndMismatches() {
        const auto b = binding(); const auto op = registered(); const QByteArray nextEpoch(32, 'n');
        QCOMPARE(transitionEngineeringGeneration(op, b, nextEpoch, EngineeringGenerationState::Sealed).decision, EngineeringGenerationDecision::EpochMismatch);
        auto impostor = b; impostor.sessionId = "other-session";
        QCOMPARE(transitionEngineeringGeneration(op, impostor, b.recoveryEpoch, EngineeringGenerationState::Sealed).decision, EngineeringGenerationDecision::BindingMismatch);
        QCOMPARE(invalidateEngineeringGenerationForRecovery(op, b.recoveryEpoch).decision, EngineeringGenerationDecision::EpochMismatch);
        const auto invalidated = invalidateEngineeringGenerationForRecovery(op, nextEpoch);
        QCOMPARE(invalidated.decision, EngineeringGenerationDecision::Applied); QVERIFY(invalidated.operation);
        QCOMPARE(invalidated.operation->state, EngineeringGenerationState::EpochInvalidated);
        QCOMPARE(invalidateEngineeringGenerationForRecovery(*invalidated.operation, nextEpoch).decision, EngineeringGenerationDecision::Replay);
        QCOMPARE(transitionEngineeringGeneration(*invalidated.operation, b, nextEpoch, EngineeringGenerationState::Committed, {2,3,{}}).decision, EngineeringGenerationDecision::EpochMismatch);
        QCOMPARE(transitionEngineeringGeneration(*invalidated.operation, b, b.recoveryEpoch, EngineeringGenerationState::Committed, {2,3,{}}).decision, EngineeringGenerationDecision::Conflict);
        const auto committed = transitionEngineeringGeneration(op, b, b.recoveryEpoch, EngineeringGenerationState::Committed, {2,3,{}});
        QCOMPARE(invalidateEngineeringGenerationForRecovery(*committed.operation, nextEpoch).decision, EngineeringGenerationDecision::Conflict);
        QCOMPARE(transitionEngineeringGeneration(op, b, b.recoveryEpoch, EngineeringGenerationState::EpochInvalidated).decision, EngineeringGenerationDecision::Invalid);
    }
};
QTEST_APPLESS_MAIN(EngineeringGenerationOperationTest)
#include "test_engineering_generation_operation.moc"
