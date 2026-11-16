#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <optional>
#include <utility>

namespace powercommscada::project {

// A pure domain model. Persistence, transaction serialization, authentication,
// authorization, epoch issuance and backup/restore fencing are caller duties.
struct EngineeringGenerationBinding {
    QString projectId, revisionId, operationId, actorUserId, sessionId;
    QByteArray requestSha256; // canonical request digest, lowercase hexadecimal
    QByteArray recoveryEpoch; // 32 opaque bytes, issued before request dispatch
    quint64 expectedSetupRowVersion = 0, expectedRevisionRowVersion = 0;
};
enum class EngineeringGenerationState { Registered, Committed, Sealed, Rejected, EpochInvalidated };
struct EngineeringGenerationTerminal {
    quint64 setupRowVersion = 0, revisionRowVersion = 0;
    QString rejectionCode;
};
struct EngineeringGenerationOperation {
    EngineeringGenerationBinding binding;
    EngineeringGenerationState state = EngineeringGenerationState::Registered;
    EngineeringGenerationTerminal terminal;
};
class EngineeringGenerationPreparedRequest {
public:
    const QJsonObject &request() const { return m_request; }
    const EngineeringGenerationBinding &binding() const { return m_binding; }
private:
    EngineeringGenerationPreparedRequest(QJsonObject request,EngineeringGenerationBinding binding)
        :m_request(std::move(request)),m_binding(std::move(binding)) {}
    friend std::optional<EngineeringGenerationPreparedRequest> prepareEngineeringGenerationRequest(
        const QJsonObject &,QStringView,QStringView,QByteArrayView);
    QJsonObject m_request;
    EngineeringGenerationBinding m_binding;
};
enum class EngineeringGenerationDecision { Applied, Replay, Conflict, BindingMismatch, EpochMismatch, Invalid };
struct EngineeringGenerationChange {
    EngineeringGenerationDecision decision = EngineeringGenerationDecision::Invalid;
    std::optional<EngineeringGenerationOperation> operation;
};

bool validateEngineeringGenerationBinding(const EngineeringGenerationBinding &);
bool validateEngineeringGenerationOperation(const EngineeringGenerationOperation &);
// Build a binding from the exact future generate request. Actor, session and
// epoch must come from trusted server-side sources, never from request fields.
// The request digest uses the same canonical representation as generate.
// This validates syntax only: plan authenticity, freshness and authorization
// must still be checked at execution and inside the committing transaction.
std::optional<EngineeringGenerationBinding> bindEngineeringGenerationRequest(
    const QJsonObject &request,QStringView authenticatedActor,QStringView authenticatedSession,
    QByteArrayView trustedEpoch);
// Prepare is read-only and supplies a fresh, server-generated operation ID.
// This value is not a freshness proof by itself: the authority must sign the
// returned binding before a caller can register or seal a missing operation.
std::optional<EngineeringGenerationPreparedRequest> prepareEngineeringGenerationRequest(
    const QJsonObject &requestWithoutOperationId,QStringView authenticatedActor,
    QStringView authenticatedSession,QByteArrayView trustedEpoch);
// Fixed-size, opaque, domain-separated HMAC proof. The secret is supplied by
// an external authority and must survive service restart; no fallback key is
// generated. Only a server-prepared binding can be signed. The verifier must
// pass the current authenticated actor/session and epoch obtained under the
// same recovery fence held through the resulting transaction's commit.
QByteArray issueEngineeringGenerationFreshnessProof(
    const EngineeringGenerationPreparedRequest &,QByteArrayView authoritySecret);
bool verifyEngineeringGenerationFreshnessProof(const EngineeringGenerationBinding &,
    QByteArrayView proof,QByteArrayView authoritySecret,QStringView authenticatedActor,
    QStringView authenticatedSession,QByteArrayView currentEpoch);
// Registration must complete before dispatch. Only a demonstrably fresh ID
// may create a missing row: a missing lookup of an earlier request is unknown,
// not proof it cannot commit. A Replay can contain any state; the caller must
// inspect it and never treat a terminal replay as permission to dispatch.
EngineeringGenerationChange registerEngineeringGeneration(const EngineeringGenerationBinding &,
    QByteArrayView currentEpoch, const std::optional<EngineeringGenerationOperation> &existing);
EngineeringGenerationChange transitionEngineeringGeneration(const EngineeringGenerationOperation &,
    const EngineeringGenerationBinding &, QByteArrayView currentEpoch, EngineeringGenerationState target,
    const EngineeringGenerationTerminal &terminal = {});
// Trusted recovery path only. The caller must rotate/fence the epoch before
// admitting requests and must serialize this transition with generation.
EngineeringGenerationChange invalidateEngineeringGenerationForRecovery(const EngineeringGenerationOperation &,
    QByteArrayView newEpoch);

} // namespace powercommscada::project
