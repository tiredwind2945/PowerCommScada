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

struct PackageManifest
{
    static constexpr quint32 CurrentFormatVersion = 1;

    QString packageId;
    PackageCoverage packageType = PackageCoverage::FullProject;
    quint32 formatVersion = CurrentFormatVersion;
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

}  // namespace powercommscada::project
