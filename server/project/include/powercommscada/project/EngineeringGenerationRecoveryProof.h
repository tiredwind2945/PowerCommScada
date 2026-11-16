#pragma once

#include "powercommscada/project/EngineeringGenerationOperation.h"

namespace powercommscada::project {

// Non-secret fields retained by the browser. The original session identifier
// is intentionally absent and is recovered only from authenticated ciphertext.
struct EngineeringGenerationRecoveryIdentity {
    QString projectId,revisionId,operationId,actorUserId;
    QByteArray requestSha256,recoveryEpoch;
    quint64 expectedSetupRowVersion=0,expectedRevisionRowVersion=0;
};
EngineeringGenerationRecoveryIdentity engineeringGenerationRecoveryIdentity(const EngineeringGenerationBinding &);

// New, separate version of the proof; does not replace the earlier HMAC-only
// prototype. The injected authority secret must be stable, high entropy and 32
// bytes. Production must durably limit issuance across all instances to fewer
// than 2^32 random-nonce encryptions per key and preserve old keys until all
// operations are resolved. No lifecycle, authorization or recovery fence is
// implemented here, and no default key is generated.
QByteArray issueRecoverableEngineeringGenerationProof(const EngineeringGenerationPreparedRequest &,
    QByteArrayView authoritySecret);

// The caller must authenticate currentActor/currentSession, check current
// project rights, and recheck them under the recovery fence through commit.
// The result is ONLY for lookup or seal, never permission to execute. It can
// reconstruct the original binding even when no operation row exists.
std::optional<EngineeringGenerationBinding> recoverEngineeringGenerationProof(
    const EngineeringGenerationRecoveryIdentity &,QByteArrayView proof,QByteArrayView authoritySecret,
    QStringView currentActor,QStringView currentSession,QByteArrayView currentEpoch);

// Dispatch requires the caller's current session to match the encrypted
// original session; it additionally requires normal transactional controls.
bool verifyRecoverableEngineeringGenerationProofForDispatch(const EngineeringGenerationBinding &,
    QByteArrayView proof,QByteArrayView authoritySecret,QStringView currentActor,
    QStringView currentSession,QByteArrayView currentEpoch);

} // namespace powercommscada::project
