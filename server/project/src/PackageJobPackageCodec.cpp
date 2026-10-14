#include "powercommscada/project/PackageJobPackageCodec.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

namespace powercommscada::project {
namespace {
bool fail(QString *error) {
    if (error) *error = QStringLiteral("PACKAGE_JOB_ARCHIVE_INVALID");
    return false;
}
}
PackageParticipantDescriptor PackageJobPackageCodec::descriptor() {
    return {QStringLiteral("project.packageJobs"), QStringLiteral("project"), SchemaVersion,
        {}, {PackageCoverage::FullBackup}, 31};
}
QByteArray PackageJobPackageCodec::encode(const PackageJob &job) {
    return validatePackageJob(job) ? encode(archivePackageJob(job)) : QByteArray{};
}
QByteArray PackageJobPackageCodec::encode(const PackageJobArchive &r) {
    if (!validatePackageJobArchive(r)) return {};
    return QJsonDocument(QJsonObject{
        {"recordType", "packageJobArchive"}, {"schemaVersion", int(SchemaVersion)}, {"archived", true},
        {"jobId", r.jobId}, {"operationId", r.operationId}, {"actorId", r.actorId},
        {"artifactSha256", QString::fromLatin1(r.artifactSha256)}, {"sourceIdentityDomainId", r.sourceIdentityDomainId},
        {"manifestSha256", QString::fromLatin1(r.manifestSha256)},
        {"validationReportSha256", QString::fromLatin1(r.validationReportSha256)},
        {"stagingReportSha256", QString::fromLatin1(r.stagingReportSha256)},
        {"rejectionCode", r.rejectionCode}, {"originalState", packageJobStateName(r.originalState)},
        {"rowVersion", QString::number(r.rowVersion)},
        {"createdAt", r.createdAtUtc.toUTC().toString(Qt::ISODateWithMs)},
        {"updatedAt", r.updatedAtUtc.toUTC().toString(Qt::ISODateWithMs)},
    }).toJson(QJsonDocument::Compact);
}
bool PackageJobPackageCodec::decode(QByteArrayView payload, ProjectPackageImportMode mode,
                                   std::optional<PackageJobArchive> *archive, QString *error) {
    if (!archive || payload.isEmpty() || payload.size() > MaximumRecordBytes
        || (mode != ProjectPackageImportMode::BackupRestore && mode != ProjectPackageImportMode::ProjectImport
            && mode != ProjectPackageImportMode::Clone)) return fail(error);
    archive->reset();
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) return fail(error);
    const auto object = document.object();
    const QSet<QString> fields{"recordType", "schemaVersion", "archived", "jobId", "operationId", "actorId",
        "artifactSha256", "sourceIdentityDomainId", "manifestSha256", "validationReportSha256", "stagingReportSha256",
        "rejectionCode", "originalState", "rowVersion", "createdAt", "updatedAt"};
    if (object.size() != fields.size() || object.value("recordType") != QJsonValue("packageJobArchive")
        || (object.value("schemaVersion") != QJsonValue(1) && object.value("schemaVersion") != QJsonValue(int(SchemaVersion)))
        || object.value("archived") != QJsonValue(true)) return fail(error);
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!fields.contains(it.key()) || ((it.key() != u"schemaVersion" && it.key() != u"archived") && !it.value().isString())) return fail(error);
    PackageJobArchive r;
    r.jobId = object.value("jobId").toString(); r.operationId = object.value("operationId").toString();
    r.actorId = object.value("actorId").toString(); r.artifactSha256 = object.value("artifactSha256").toString().toLatin1();
    r.sourceIdentityDomainId = object.value("sourceIdentityDomainId").toString();
    r.manifestSha256 = object.value("manifestSha256").toString().toLatin1();
    r.validationReportSha256 = object.value("validationReportSha256").toString().toLatin1();
    r.stagingReportSha256 = object.value("stagingReportSha256").toString().toLatin1();
    r.rejectionCode = object.value("rejectionCode").toString();
    bool ok = false; const auto row = object.value("rowVersion").toString(); r.rowVersion = row.toULongLong(&ok);
    if (!ok || QString::number(r.rowVersion) != row
        || !parsePackageJobState(object.value("originalState").toString(), &r.originalState)) return fail(error);
    r.createdAtUtc = QDateTime::fromString(object.value("createdAt").toString(), Qt::ISODateWithMs);
    r.updatedAtUtc = QDateTime::fromString(object.value("updatedAt").toString(), Qt::ISODateWithMs);
    if (!validatePackageJobArchive(r) || (object.value("schemaVersion") == QJsonValue(1)
        && (r.originalState == PackageJobState::Isolating || r.originalState == PackageJobState::Isolated))) return fail(error);
    if (mode == ProjectPackageImportMode::BackupRestore) *archive = std::move(r);
    return true;
}
} // namespace powercommscada::project
