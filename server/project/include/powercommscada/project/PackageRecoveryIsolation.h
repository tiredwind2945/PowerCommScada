#pragma once

#include "powercommscada/project/PackageRecoveryPlan.h"
#include "powercommscada/project/PackageParticipantRegistry.h"
#include <functional>

namespace powercommscada::project {

constexpr quint32 RecoveryChunkMaximumBytes = 1024 * 1024;
// Match the typed capture record budget, including base64-encoded PDF inputs.
constexpr quint64 RecoveryRecordMaximumBytes = 384ULL * 1024 * 1024;
constexpr quint32 RecoveryRecordMaximumChunks =
    (RecoveryRecordMaximumBytes + RecoveryChunkMaximumBytes - 1) / RecoveryChunkMaximumBytes;
constexpr quint64 RecoveryManifestMaximumBytes = 8ULL * 1024 * 1024;

enum class PackageRecoveryGenerationState { Writing, Sealed, Cancelled, Interrupted };
QString packageRecoveryGenerationStateName(PackageRecoveryGenerationState);
bool parsePackageRecoveryGenerationState(QStringView, PackageRecoveryGenerationState *);

// No private artifact ID, filesystem reference or recoverable authorization.
struct PackageRecoveryIsolationSource {
    QString packageId;
    QString deploymentId;
    QString identityDomainId;
    quint32 schemaVersion = 0;
    QByteArray encryptedSha256;
    QByteArray manifestSha256;
    QByteArray validationReportSha256;
    QByteArray stagingReportSha256;
    QByteArray catalogSha256;
};

struct PackageRecoveryGeneration {
    QString generationId;
    QString jobId;
    QString ownerActorId;
    PackageRecoveryIsolationSource source;
    PackageRecoveryTargetEvidence target;
    QString targetKeyReference;
    QString targetKeyVersion;
    QByteArray planSha256;
    QByteArray sourceManifest; // authenticated, bounded metadata; no credentials
    QStringList blockers; // original non-executable plan, never resolved by storage
    quint64 expectedRecords = 0;
    quint64 expectedPayloadBytes = 0; // original payload bytes, excludes LF
    PackageRecoveryGenerationState state = PackageRecoveryGenerationState::Writing;
    quint64 rowVersion = 0;
    quint64 writtenRecords = 0;
    quint64 writtenPayloadBytes = 0;
    quint64 writtenChunks = 0;
    quint64 storedCiphertextBytes = 0; // ciphertext + nonce + tag
    QByteArray encryptedChunksSha256; // canonical chunk archive + LF, sealed only
    QString rejectionCode;
    QDateTime createdAtUtc;
    QDateTime updatedAtUtc;
};

struct PackageRecoveryGenerationArchive {
    PackageRecoveryGeneration original; // provenance only, cannot start a job
};

struct PackageRecoveryEncryptedChunk {
    QString generationId;
    quint64 recordOrdinal = 0; // one based, global original record order
    QString participantId;
    quint64 recordBytes = 0;
    QByteArray recordSha256; // SHA256(original complete typed payload)
    quint32 chunkIndex = 0; // one based
    quint32 chunkCount = 0;
    QByteArray nonce; // 12 bytes, random for each encryption
    QByteArray ciphertext; // at most 1 MiB, no compression
    QByteArray tag; // 16 bytes
};

struct PackageRecoveryIsolationLimits {
    quint32 maximumGenerations = 64;
    quint64 maximumGenerationPayloadBytes = 10ULL * 1024 * 1024 * 1024;
    quint64 maximumStoredCiphertextBytes = 20ULL * 1024 * 1024 * 1024;
    quint64 maximumChunks = 1000000;
};
bool validatePackageRecoveryIsolationLimits(const PackageRecoveryIsolationLimits &);
bool validatePackageRecoveryGeneration(const PackageRecoveryGeneration &, QString *error = nullptr);
bool validatePackageRecoveryEncryptedChunk(const PackageRecoveryEncryptedChunk &, QString *error = nullptr);

// Trusted composition only. Never populated by a client decoder or source pack.
struct PackageRecoveryIsolationKey {
    PackageRecoveryTargetBinding target;
    QString reference;
    QString versionId;
    QByteArray key; // exactly 32 bytes; only limited in-memory use
};
class IPackageRecoveryIsolationKeyProvider {
public:
    virtual ~IPackageRecoveryIsolationKeyProvider() = default;
    virtual persistence::DbResult<PackageRecoveryIsolationKey> readCurrent(
        const PackageRecoveryTargetBinding &) = 0;
};
class UnavailablePackageRecoveryIsolationKeys final : public IPackageRecoveryIsolationKeyProvider {
public:
    persistence::DbResult<PackageRecoveryIsolationKey> readCurrent(
        const PackageRecoveryTargetBinding &) override;
};

// AAD uses only immutable header fields, plus the complete chunk coordinates;
// state/rowVersion/progress/final digest never participate in its construction.
class PackageRecoveryChunkCipher final {
public:
    static bool encrypt(const PackageRecoveryGeneration &, quint64 ordinal,
        QStringView participant, quint64 recordBytes, QByteArrayView recordSha256,
        quint32 chunkIndex, quint32 chunkCount, QByteArrayView plaintext,
        QByteArrayView targetKey, PackageRecoveryEncryptedChunk *, QString *error = nullptr);
    static bool decrypt(const PackageRecoveryGeneration &, const PackageRecoveryEncryptedChunk &,
        QByteArrayView targetKey, QByteArray *plaintext, QString *error = nullptr);
};

// FullBackup participant only. Header and encrypted chunk frames share one
// descriptor. Archived generations remain source evidence, never live jobs.
class PackageRecoveryGenerationPackageCodec final {
public:
    static constexpr quint32 SchemaVersion = 1;
    static PackageParticipantDescriptor descriptor();
    static QByteArray encodeGeneration(const PackageRecoveryGeneration &, QString *error = nullptr);
    static QByteArray encodeChunk(const PackageRecoveryEncryptedChunk &, QString *error = nullptr);
    static bool decodeGeneration(QByteArrayView, PackageRecoveryGenerationArchive *, QString *error = nullptr);
    static bool decodeChunk(QByteArrayView, PackageRecoveryEncryptedChunk *, QString *error = nullptr);
    static bool validateArchive(QByteArrayView, QString *error = nullptr);
};

struct PackageRecoveryIsolationReceipt {
    quint32 schemaVersion = 1;
    PackageRecoveryGeneration generation;
    PackageJob job;
    QStringList blockers;
    bool isolatedDataPersisted = false;
    bool pendingRegistrationComplete = false;
    bool liveDataInstalled = false;
    bool activationEligible = false;
};
QByteArray encodePackageRecoveryIsolationReceipt(const PackageRecoveryIsolationReceipt &);

} // namespace powercommscada::project
