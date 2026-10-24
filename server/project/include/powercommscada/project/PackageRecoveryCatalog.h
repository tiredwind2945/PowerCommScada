#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QJsonObject>

namespace powercommscada::project {

// Planning metadata only. These values contain neither credential records nor
// resources/command payloads, and cannot be used to install a restored entity.
struct PackageRecoveryEntityKey {
    QString kind;
    QString projectId;
    QString revisionId;
    QString localId;
    QString containerId;
    bool operator==(const PackageRecoveryEntityKey &other) const {
        return kind == other.kind && projectId == other.projectId
            && revisionId == other.revisionId && localId == other.localId
            && containerId == other.containerId;
    }
};
enum class PackageRecoveryEntityClass { Configuration, Identity, DerivedArtifact, RuntimeBoundary };
struct PackageRecoveryEntity {
    PackageRecoveryEntityKey key;
    QString participantId;
    PackageRecoveryEntityClass entityClass = PackageRecoveryEntityClass::Configuration;
    QByteArray contentSha256; // canonical typed projection, lowercase hex
    bool hasRowVersion = false;
    quint64 rowVersion = 0;
};
struct PackageRecoveryIdentity {
    QString subjectId;
    QString subjectKind; // human_user or system_subject
    QByteArray normalizedUsernameSha256; // empty for a system subject
    quint64 authzVersion = 0;
    bool hasPasswordHash = false;
    QString pepperRef; // reference only
};
struct PackageRecoveryProject {
    QString projectId;
    QString status;
    QString activeRevisionId;
    quint64 rowVersion = 0;
};
enum class PackageRecoveryReferenceKind { Required, HistoricalProvenance, ExternalTrust };
struct PackageRecoveryReference {
    PackageRecoveryEntityKey from;
    PackageRecoveryEntityKey to;
    PackageRecoveryReferenceKind referenceKind = PackageRecoveryReferenceKind::Required;
    quint64 occurrenceCount = 1;
};
struct PackageRecoveryParticipantSummary {
    QString participantId;
    quint64 recordCount = 0;
    quint64 bytes = 0;
    QByteArray contentSha256; // original payload + LF, authenticated separately
};
struct PackageRecoveryStreamSummary {
    QString participantId, projectId, nodeId, streamId, consumerId, instanceId;
    quint64 sessionEpoch = 0;
    quint64 recordCount = 0;
    quint64 firstSequence = 0, lastSequence = 0, nextSequence = 0;
    QByteArray contentSha256;
};
struct PackageRecoveryCatalogLimits {
    quint32 maximumEntities = 100000;
    quint32 maximumDistinctReferences = 200000;
    quint32 maximumStreams = 10000;
    quint64 maximumMetadataBytes = 64ULL * 1024 * 1024;
};
struct PackageRecoveryCatalog {
    quint32 schemaVersion = 1;
    quint32 sourceSchemaVersion = 0;
    QVector<PackageRecoveryEntity> entities;
    QVector<PackageRecoveryIdentity> identities;
    QVector<PackageRecoveryProject> projects;
    QVector<PackageRecoveryReference> references;
    QVector<PackageRecoveryParticipantSummary> participants;
    QVector<PackageRecoveryStreamSummary> streams;
    QStringList externalSecretRefs;
    QStringList requiredNodeIds;
    QStringList unresolvedChecks;
    bool configurationReferencesVerified = false;
    QByteArray catalogSha256;
    QByteArray configurationSha256;
    QByteArray identitySha256;
    QByteArray authzVectorSha256;
};

QString packageRecoveryEntityClassName(PackageRecoveryEntityClass);
QString packageRecoveryReferenceKindName(PackageRecoveryReferenceKind);
QString packageRecoveryEntityKeyString(const PackageRecoveryEntityKey &);
// Shared existing digest vocabulary: entity kind + canonical typed record.
QByteArray packageRecoveryEntityContentSha256(QStringView kind,const QJsonObject &record);
bool validatePackageRecoveryEntityKey(const PackageRecoveryEntityKey &);
bool validatePackageRecoveryCatalogLimits(const PackageRecoveryCatalogLimits &);
quint64 packageRecoveryCatalogMetadataSizeEstimate(const PackageRecoveryCatalog &);
// Deterministic metadata digests; neither hash grants permission or proves
// complete runtime deduplication. The original participant digests remain bound.
bool sealPackageRecoveryCatalog(PackageRecoveryCatalog *, QString *error = nullptr);
bool validatePackageRecoveryCatalog(const PackageRecoveryCatalog &, QString *error = nullptr);

} // namespace powercommscada::project
