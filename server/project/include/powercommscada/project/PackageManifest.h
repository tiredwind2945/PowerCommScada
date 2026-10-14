#pragma once

#include "powercommscada/project/PackageParticipantRegistry.h"

#include <QByteArray>
#include <QDateTime>
#include <QStringList>
#include <QVector>

namespace powercommscada::project {

struct PackageModuleRequirement
{
    QString participantId;
    quint32 schemaVersion = 0;
    bool required = true;
};

struct PackageEntry
{
    QString path;
    QString participantId;
    quint64 recordCount = 0;
    quint64 uncompressedBytes = 0;
    QByteArray sha256;
};

struct PackageSecurityMetadata
{
    bool encrypted = false;
    QString algorithm;
    QString keyReference;
};

enum class PackageScope { Project, Instance };

struct PackageRevisionSnapshot
{
    QString revisionId;
    quint64 rowVersion = 0;
    QByteArray contentSha256;
};

struct PackageProjectSnapshot
{
    QString projectId;
    QString activeRevisionId;
    quint64 projectRowVersion = 0;
    QVector<PackageRevisionSnapshot> revisions;
    QByteArray configurationSha256;
};

struct PackageIdentitySnapshot
{
    quint64 accountCount = 0;
    quint64 roleCount = 0;
    quint64 bindingCount = 0;
    QByteArray contentSha256;
    QByteArray authzVectorSha256;
};

/// A fixed snapshot's participant/stream boundary. nextSequence=0 means that
/// this participant has no sequence cursor; it is never inferred from time.
struct PackageWatermarkSummary
{
    QString participantId;
    QString projectId;
    QString nodeId;
    QString streamId;
    quint64 nextSequence = 0;
    quint64 recordCount = 0;
    QByteArray contentSha256;
};

struct PackageManifest
{
    static constexpr quint32 LegacyFormatVersion = 1;
    static constexpr quint32 CurrentFormatVersion = 2;

    QString packageId;
    PackageCoverage packageType = PackageCoverage::FullProject;
    // Existing callers remain explicit legacy single-project packages.
    quint32 formatVersion = LegacyFormatVersion;
    QString producerVersion;
    QString sourceDeploymentId;
    QString sourceIdentityDomainId;
    QString projectId;
    QString projectRevisionId;
    QString authzVersion;
    QDateTime exportBoundaryUtc;
    PackageSecurityMetadata security;
    QVector<PackageModuleRequirement> modules;
    QVector<PackageEntry> entries;
    QStringList unmetDependencies;
    PackageScope scope = PackageScope::Project;
    QVector<PackageProjectSnapshot> projects;
    PackageIdentitySnapshot identitySnapshot;
    QVector<PackageWatermarkSummary> watermarks;
    /// Captured database migration version, never an instruction to replay DDL.
    quint32 sourceSchemaVersion = 0;
    /// Names of unresolved external recovery prerequisites, never secret bytes.
    QStringList externalSecretRefs;
};

struct PackageLimits
{
    quint64 maximumManifestBytes = 1024 * 1024;
    quint64 maximumEntries = 10000;
    quint64 maximumEntryBytes = 1024ULL * 1024 * 1024;
    quint64 maximumTotalBytes = 10ULL * 1024 * 1024 * 1024;
    quint64 maximumTotalRecords = 100000000;
    qsizetype maximumPathCharacters = 512;
};

struct PackageValidationReport
{
    QStringList errors;
    QStringList warnings;
    QStringList optionalParticipantsRequiringConfirmation;
    quint64 totalBytes = 0;
    quint64 totalRecords = 0;

    bool isValid() const { return errors.isEmpty(); }
};

class PackageManifestCodec
{
public:
    static QByteArray encode(const PackageManifest &manifest);
    static bool decode(QByteArrayView payload, const PackageLimits &limits,
                       PackageManifest *manifest, QString *error = nullptr);
};

class PackageManifestValidator
{
public:
    static PackageValidationReport validate(
        const PackageManifest &manifest,
        const PackageParticipantRegistry &registry,
        const PackageLimits &limits = {});

    static bool verifyEntryContent(const PackageEntry &entry, QByteArrayView content,
                                   QString *error = nullptr);
};

QString packageCoverageName(PackageCoverage coverage);
bool parsePackageCoverage(QStringView value, PackageCoverage *coverage);
QString packageScopeName(PackageScope scope);
bool parsePackageScope(QStringView value, PackageScope *scope);

}  // namespace powercommscada::project
