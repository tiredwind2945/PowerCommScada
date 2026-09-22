#include "powercommscada/project/PackageManifest.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <limits>

namespace powercommscada::project {
namespace {

bool fail(QString message, QString *error)
{
    if (error)
        *error = std::move(message);
    return false;
}

bool parseUnsignedString(const QJsonValue &value, quint64 *result)
{
    if (!result || !value.isString())
        return false;
    bool ok = false;
    const quint64 parsed = value.toString().toULongLong(&ok);
    if (ok)
        *result = parsed;
    return ok;
}

bool isSafePackagePath(const QString &path, qsizetype maximumCharacters)
{
    if (path.isEmpty() || path.size() > maximumCharacters || path.startsWith('/')
        || path.contains('\\') || path.contains(':') || path.contains(QChar::Null)
        || path != path.normalized(QString::NormalizationForm_C)) {
        return false;
    }
    const QStringList segments = path.split('/');
    for (const QString &segment : segments) {
        if (segment.isEmpty() || segment == QStringLiteral(".")
            || segment == QStringLiteral("..")) {
            return false;
        }
    }
    return true;
}

bool isStableId(const QString &value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,127}$"));
    return pattern.match(value).hasMatch();
}

const PackageParticipantDescriptor *findDescriptor(
    const QVector<PackageParticipantDescriptor> &descriptors, QStringView participantId)
{
    for (const auto &descriptor : descriptors) {
        if (descriptor.participantId == participantId)
            return &descriptor;
    }
    return nullptr;
}

}  // namespace

QString packageCoverageName(PackageCoverage coverage)
{
    switch (coverage) {
    case PackageCoverage::FullProject:
        return QStringLiteral("full_project");
    case PackageCoverage::FullBackup:
        return QStringLiteral("full_backup");
    case PackageCoverage::SanitizedTemplate:
        return QStringLiteral("sanitized_template");
    }
    return {};
}

bool parsePackageCoverage(QStringView value, PackageCoverage *coverage)
{
    if (!coverage)
        return false;
    if (value == QStringLiteral("full_project")) {
        *coverage = PackageCoverage::FullProject;
        return true;
    }
    if (value == QStringLiteral("full_backup")) {
        *coverage = PackageCoverage::FullBackup;
        return true;
    }
    if (value == QStringLiteral("sanitized_template")) {
        *coverage = PackageCoverage::SanitizedTemplate;
        return true;
    }
    return false;
}

QByteArray PackageManifestCodec::encode(const PackageManifest &manifest)
{
    QJsonArray modules;
    for (const auto &module : manifest.modules) {
        modules.push_back(QJsonObject{
            {QStringLiteral("participantId"), module.participantId},
            {QStringLiteral("schemaVersion"), static_cast<int>(module.schemaVersion)},
            {QStringLiteral("required"), module.required},
        });
    }

    QJsonArray entries;
    for (const auto &entry : manifest.entries) {
        entries.push_back(QJsonObject{
            {QStringLiteral("path"), entry.path},
            {QStringLiteral("participantId"), entry.participantId},
            {QStringLiteral("recordCount"), QString::number(entry.recordCount)},
            {QStringLiteral("uncompressedBytes"),
             QString::number(entry.uncompressedBytes)},
            {QStringLiteral("sha256"), QString::fromLatin1(entry.sha256)},
        });
    }

    QJsonArray unmetDependencies;
    for (const QString &dependency : manifest.unmetDependencies)
        unmetDependencies.push_back(dependency);

    const QJsonObject root{
        {QStringLiteral("packageId"), manifest.packageId},
        {QStringLiteral("packageType"), packageCoverageName(manifest.packageType)},
        {QStringLiteral("formatVersion"), static_cast<int>(manifest.formatVersion)},
        {QStringLiteral("producerVersion"), manifest.producerVersion},
        {QStringLiteral("sourceDeploymentId"), manifest.sourceDeploymentId},
        {QStringLiteral("sourceIdentityDomainId"), manifest.sourceIdentityDomainId},
        {QStringLiteral("projectId"), manifest.projectId},
        {QStringLiteral("projectRevisionId"), manifest.projectRevisionId},
        {QStringLiteral("authzVersion"), manifest.authzVersion},
        {QStringLiteral("exportBoundary"),
         manifest.exportBoundaryUtc.toUTC().toString(Qt::ISODateWithMs)},
        {QStringLiteral("security"),
         QJsonObject{{QStringLiteral("encrypted"), manifest.security.encrypted},
                     {QStringLiteral("algorithm"), manifest.security.algorithm},
                     {QStringLiteral("keyReference"), manifest.security.keyReference}}},
        {QStringLiteral("modules"), modules},
        {QStringLiteral("entries"), entries},
        {QStringLiteral("unmetDependencies"), unmetDependencies},
    };
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

bool PackageManifestCodec::decode(QByteArrayView payload, const PackageLimits &limits,
                                  PackageManifest *manifest, QString *error)
{
    if (!manifest)
        return fail(QStringLiteral("manifest 解码输出不能为空"), error);
    if (static_cast<quint64>(payload.size()) > limits.maximumManifestBytes)
        return fail(QStringLiteral("manifest 超过大小上限"), error);

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(QStringLiteral("manifest 不是有效 JSON 对象"), error);

    const QJsonObject root = document.object();
    PackageManifest decoded;
    decoded.packageId = root.value(QStringLiteral("packageId")).toString();
    if (!parsePackageCoverage(root.value(QStringLiteral("packageType")).toString(),
                              &decoded.packageType)) {
        return fail(QStringLiteral("manifest packageType 不受支持"), error);
    }
    decoded.formatVersion =
        static_cast<quint32>(root.value(QStringLiteral("formatVersion")).toInt());
    if (decoded.formatVersion != PackageManifest::CurrentFormatVersion)
        return fail(QStringLiteral("manifest formatVersion 不受支持"), error);
    decoded.producerVersion = root.value(QStringLiteral("producerVersion")).toString();
    decoded.sourceDeploymentId =
        root.value(QStringLiteral("sourceDeploymentId")).toString();
    decoded.sourceIdentityDomainId =
        root.value(QStringLiteral("sourceIdentityDomainId")).toString();
    decoded.projectId = root.value(QStringLiteral("projectId")).toString();
    decoded.projectRevisionId =
        root.value(QStringLiteral("projectRevisionId")).toString();
    decoded.authzVersion = root.value(QStringLiteral("authzVersion")).toString();
    decoded.exportBoundaryUtc = QDateTime::fromString(
        root.value(QStringLiteral("exportBoundary")).toString(), Qt::ISODateWithMs);

    const QJsonObject security = root.value(QStringLiteral("security")).toObject();
    decoded.security.encrypted = security.value(QStringLiteral("encrypted")).toBool();
    decoded.security.algorithm = security.value(QStringLiteral("algorithm")).toString();
    decoded.security.keyReference =
        security.value(QStringLiteral("keyReference")).toString();

    const QJsonArray modules = root.value(QStringLiteral("modules")).toArray();
    if (static_cast<quint64>(modules.size()) > limits.maximumEntries)
        return fail(QStringLiteral("manifest 模块数量超过上限"), error);
    for (const QJsonValue &value : modules) {
        if (!value.isObject())
            return fail(QStringLiteral("manifest 模块条目无效"), error);
        const QJsonObject object = value.toObject();
        const int schemaVersion = object.value(QStringLiteral("schemaVersion")).toInt();
        if (schemaVersion <= 0)
            return fail(QStringLiteral("manifest 模块 schemaVersion 无效"), error);
        decoded.modules.push_back(PackageModuleRequirement{
            object.value(QStringLiteral("participantId")).toString(),
            static_cast<quint32>(schemaVersion),
            object.value(QStringLiteral("required")).toBool(true),
        });
    }

    const QJsonArray entries = root.value(QStringLiteral("entries")).toArray();
    if (static_cast<quint64>(entries.size()) > limits.maximumEntries)
        return fail(QStringLiteral("manifest 文件数量超过上限"), error);
    for (const QJsonValue &value : entries) {
        if (!value.isObject())
            return fail(QStringLiteral("manifest 文件条目无效"), error);
        const QJsonObject object = value.toObject();
        quint64 recordCount = 0;
        quint64 uncompressedBytes = 0;
        if (!parseUnsignedString(object.value(QStringLiteral("recordCount")), &recordCount)
            || !parseUnsignedString(object.value(QStringLiteral("uncompressedBytes")),
                                    &uncompressedBytes)) {
            return fail(QStringLiteral("manifest 文件计数或字节数无效"), error);
        }
        decoded.entries.push_back(PackageEntry{
            object.value(QStringLiteral("path")).toString(),
            object.value(QStringLiteral("participantId")).toString(),
            recordCount,
            uncompressedBytes,
            object.value(QStringLiteral("sha256")).toString().toLatin1(),
        });
    }

    for (const QJsonValue &value :
         root.value(QStringLiteral("unmetDependencies")).toArray()) {
        if (!value.isString())
            return fail(QStringLiteral("manifest 未满足依赖条目无效"), error);
        decoded.unmetDependencies.push_back(value.toString());
    }

    *manifest = std::move(decoded);
    return true;
}

PackageValidationReport PackageManifestValidator::validate(
    const PackageManifest &manifest, const PackageParticipantRegistry &registry,
    const PackageLimits &limits)
{
    PackageValidationReport report;
    if (!isStableId(manifest.packageId))
        report.errors.push_back(QStringLiteral("packageId 无效"));
    if (manifest.formatVersion != PackageManifest::CurrentFormatVersion)
        report.errors.push_back(QStringLiteral("formatVersion 不受支持"));
    if (manifest.producerVersion.trimmed().isEmpty()
        || !isStableId(manifest.sourceDeploymentId)
        || !isStableId(manifest.sourceIdentityDomainId)
        || !isStableId(manifest.projectId)
        || !isStableId(manifest.projectRevisionId)
        || manifest.authzVersion.trimmed().isEmpty()
        || !manifest.exportBoundaryUtc.isValid()) {
        report.errors.push_back(QStringLiteral("manifest 来源、工程版本或导出边界不完整"));
    }
    if (manifest.security.encrypted
        && (manifest.security.algorithm.trimmed().isEmpty()
            || manifest.security.keyReference.trimmed().isEmpty())) {
        report.errors.push_back(QStringLiteral("加密包缺少算法或密钥引用元数据"));
    }
    if (!manifest.security.encrypted
        && (!manifest.security.algorithm.isEmpty()
            || !manifest.security.keyReference.isEmpty())) {
        report.errors.push_back(QStringLiteral("未加密包不能声明加密算法或密钥引用"));
    }
    if (!manifest.unmetDependencies.isEmpty())
        report.errors.push_back(QStringLiteral("manifest 声明存在未满足依赖"));
    if (manifest.modules.isEmpty() || manifest.entries.isEmpty())
        report.errors.push_back(QStringLiteral("manifest 必须声明模块和内容文件"));

    const auto descriptors = registry.descriptors();
    QSet<QString> moduleIds;
    QHash<QString, PackageModuleRequirement> requirements;
    for (const auto &module : manifest.modules) {
        if (module.participantId.trimmed().isEmpty() || module.schemaVersion == 0
            || moduleIds.contains(module.participantId)) {
            report.errors.push_back(QStringLiteral("模块声明为空、版本无效或重复：%1")
                                        .arg(module.participantId));
            continue;
        }
        moduleIds.insert(module.participantId);
        requirements.insert(module.participantId, module);
        const auto *descriptor = findDescriptor(descriptors, module.participantId);
        const bool supported = descriptor
            && descriptor->coverage.contains(manifest.packageType)
            && module.schemaVersion <= descriptor->schemaVersion;
        if (!supported && module.required) {
            report.errors.push_back(QStringLiteral("未知或不兼容的必需模块：%1")
                                        .arg(module.participantId));
        } else if (!supported) {
            report.warnings.push_back(QStringLiteral("可选模块需要明确确认后跳过：%1")
                                          .arg(module.participantId));
            report.optionalParticipantsRequiringConfirmation.push_back(
                module.participantId);
        }
    }

    for (const auto &module : manifest.modules) {
        const auto *descriptor = findDescriptor(descriptors, module.participantId);
        if (!descriptor)
            continue;
        for (const QString &dependency : descriptor->dependencies) {
            if (!requirements.contains(dependency)) {
                report.errors.push_back(QStringLiteral("模块 %1 缺少依赖声明：%2")
                                            .arg(module.participantId, dependency));
            }
        }
    }

    if (static_cast<quint64>(manifest.entries.size()) > limits.maximumEntries)
        report.errors.push_back(QStringLiteral("包文件数量超过上限"));
    QSet<QString> foldedPaths;
    for (const auto &entry : manifest.entries) {
        if (!isSafePackagePath(entry.path, limits.maximumPathCharacters)) {
            report.errors.push_back(QStringLiteral("不安全的包内路径：%1").arg(entry.path));
        } else if (foldedPaths.contains(entry.path.toCaseFolded())) {
            report.errors.push_back(QStringLiteral("包内路径重复或大小写冲突：%1")
                                        .arg(entry.path));
        } else {
            foldedPaths.insert(entry.path.toCaseFolded());
        }
        if (!requirements.contains(entry.participantId)) {
            report.errors.push_back(QStringLiteral("文件引用未声明模块：%1")
                                        .arg(entry.participantId));
        }
        if (entry.sha256.size() != 64
            || entry.sha256.toLower() != entry.sha256
            || !QRegularExpression(QStringLiteral("^[0-9a-f]{64}$"))
                    .match(QString::fromLatin1(entry.sha256))
                    .hasMatch()) {
            report.errors.push_back(QStringLiteral("文件摘要格式无效：%1").arg(entry.path));
        }
        if (entry.uncompressedBytes > limits.maximumEntryBytes)
            report.errors.push_back(QStringLiteral("单文件超过大小上限：%1").arg(entry.path));

        if (std::numeric_limits<quint64>::max() - report.totalBytes
                < entry.uncompressedBytes
            || std::numeric_limits<quint64>::max() - report.totalRecords
                < entry.recordCount) {
            report.errors.push_back(QStringLiteral("包计数发生溢出"));
            continue;
        }
        report.totalBytes += entry.uncompressedBytes;
        report.totalRecords += entry.recordCount;
    }
    if (report.totalBytes > limits.maximumTotalBytes)
        report.errors.push_back(QStringLiteral("包解压总量超过上限"));
    if (report.totalRecords > limits.maximumTotalRecords)
        report.errors.push_back(QStringLiteral("包记录总数超过上限"));

    report.optionalParticipantsRequiringConfirmation.removeDuplicates();
    return report;
}

bool PackageManifestValidator::verifyEntryContent(const PackageEntry &entry,
                                                  QByteArrayView content,
                                                  QString *error)
{
    if (entry.uncompressedBytes != static_cast<quint64>(content.size()))
        return fail(QStringLiteral("文件字节数与 manifest 不一致"), error);
    const QByteArray digest =
        QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex();
    if (digest != entry.sha256)
        return fail(QStringLiteral("文件摘要与 manifest 不一致"), error);
    return true;
}

}  // namespace powercommscada::project
