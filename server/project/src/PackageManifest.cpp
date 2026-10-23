#include "powercommscada/project/PackageManifest.h"
#include "powercommscada/project/ProductionPackageParticipants.h"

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
    if (!ok || QString::number(parsed) != value.toString()) return false;
    *result = parsed;
    return true;
}

bool fields(const QJsonObject &object, const QSet<QString> &expected)
{
    if (object.size() != expected.size()) return false;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!expected.contains(it.key())) return false;
    return true;
}

bool digest(const QByteArray &value)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[0-9a-f]{64}\\z"));
    return pattern.match(QString::fromLatin1(value)).hasMatch();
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
        QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,127}\\z"));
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

QString packageScopeName(PackageScope scope)
{
    if (scope == PackageScope::Project) return QStringLiteral("project");
    if (scope == PackageScope::Instance) return QStringLiteral("instance");
    return {};
}

bool parsePackageScope(QStringView value, PackageScope *scope)
{
    if (!scope) return false;
    if (value == u"project") { *scope = PackageScope::Project; return true; }
    if (value == u"instance") { *scope = PackageScope::Instance; return true; }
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

    QJsonObject root{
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
    if (manifest.formatVersion == PackageManifest::CurrentFormatVersion) {
        root.insert(QStringLiteral("scope"), packageScopeName(manifest.scope));
        QJsonArray projects;
        for (const auto &project : manifest.projects) {
            QJsonArray revisions;
            for (const auto &revision : project.revisions)
                revisions.append(QJsonObject{{"revisionId", revision.revisionId},
                    {"rowVersion", QString::number(revision.rowVersion)},
                    {"contentSha256", QString::fromLatin1(revision.contentSha256)}});
            projects.append(QJsonObject{{"projectId", project.projectId},
                {"activeRevisionId", project.activeRevisionId},
                {"projectRowVersion", QString::number(project.projectRowVersion)},
                {"revisions", revisions},
                {"configurationSha256", QString::fromLatin1(project.configurationSha256)}});
        }
        const auto &identity = manifest.identitySnapshot;
        root.insert("projects", projects);
        root.insert("identitySnapshot", QJsonObject{
            {"accountCount", QString::number(identity.accountCount)},
            {"roleCount", QString::number(identity.roleCount)},
            {"bindingCount", QString::number(identity.bindingCount)},
            {"contentSha256", QString::fromLatin1(identity.contentSha256)},
            {"authzVectorSha256", QString::fromLatin1(identity.authzVectorSha256)}});
        QJsonArray watermarks;
        for (const auto &watermark : manifest.watermarks)
            watermarks.append(QJsonObject{{"participantId", watermark.participantId},
                {"projectId", watermark.projectId}, {"nodeId", watermark.nodeId},
                {"streamId", watermark.streamId}, {"nextSequence", QString::number(watermark.nextSequence)},
                {"recordCount", QString::number(watermark.recordCount)},
                {"contentSha256", QString::fromLatin1(watermark.contentSha256)}});
        root.insert("watermarks", watermarks);
        root.insert("sourceSchemaVersion", double(manifest.sourceSchemaVersion));
        QJsonArray externalSecrets;
        for (const auto &reference : manifest.externalSecretRefs) externalSecrets.append(reference);
        root.insert("externalSecretRefs", externalSecrets);
    } else if (manifest.scope != PackageScope::Project) {
        // Never silently serialize an instance as a legacy project package.
        root.insert("scope", packageScopeName(manifest.scope));
    }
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
    const auto version = root.value("formatVersion");
    if (version != QJsonValue(int(PackageManifest::LegacyFormatVersion))
        && version != QJsonValue(int(PackageManifest::CurrentFormatVersion)))
        return fail(QStringLiteral("manifest formatVersion 不受支持"), error);
    decoded.formatVersion = quint32(version.toInt());
    QSet<QString> rootFields{"packageId", "packageType", "formatVersion", "producerVersion",
        "sourceDeploymentId", "sourceIdentityDomainId", "projectId", "projectRevisionId",
        "authzVersion", "exportBoundary", "security", "modules", "entries", "unmetDependencies"};
    if (decoded.formatVersion == PackageManifest::CurrentFormatVersion) {
        rootFields.unite({"scope", "projects", "identitySnapshot", "watermarks", "sourceSchemaVersion", "externalSecretRefs"});
        if (!parsePackageScope(root.value("scope").toString(), &decoded.scope))
            return fail(QStringLiteral("manifest scope 无效"), error);
    } else if (root.contains("scope")) {
        if (root.value("scope") != QJsonValue("project"))
            return fail(QStringLiteral("旧格式不能声明实例范围"), error);
        rootFields.insert("scope");
    }
    if (!fields(root, rootFields)) return fail(QStringLiteral("manifest 字段集合无效"), error);
    for (const auto &key : {"packageId", "packageType", "producerVersion", "sourceDeploymentId",
                           "sourceIdentityDomainId", "projectId", "projectRevisionId", "authzVersion", "exportBoundary"})
        if (!root.value(key).isString()) return fail(QStringLiteral("manifest 文本字段类型无效"), error);
    if (!root.value("security").isObject() || !root.value("modules").isArray()
        || !root.value("entries").isArray() || !root.value("unmetDependencies").isArray())
        return fail(QStringLiteral("manifest 集合字段类型无效"), error);
    decoded.packageId = root.value(QStringLiteral("packageId")).toString();
    if (!parsePackageCoverage(root.value(QStringLiteral("packageType")).toString(),
                              &decoded.packageType)) {
        return fail(QStringLiteral("manifest packageType 不受支持"), error);
    }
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
    if (!fields(security, {"encrypted", "algorithm", "keyReference"})
        || !security.value("encrypted").isBool() || !security.value("algorithm").isString()
        || !security.value("keyReference").isString())
        return fail(QStringLiteral("manifest 加密元数据字段无效"), error);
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
        if (!fields(object, {"participantId", "schemaVersion", "required"})
            || !object.value("participantId").isString() || !object.value("required").isBool()
            || object.value("schemaVersion") != QJsonValue(schemaVersion) || schemaVersion <= 0)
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
        if (!fields(object, {"path", "participantId", "recordCount", "uncompressedBytes", "sha256"})
            || !object.value("path").isString() || !object.value("participantId").isString()
            || !object.value("sha256").isString())
            return fail(QStringLiteral("manifest 内容条目字段无效"), error);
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

    if (decoded.formatVersion == PackageManifest::CurrentFormatVersion) {
        if (!root.value("projects").isArray() || !root.value("identitySnapshot").isObject()
            || !root.value("watermarks").isArray() || !root.value("externalSecretRefs").isArray())
            return fail(QStringLiteral("manifest 实例快照字段类型无效"), error);
        const auto sourceVersion = root.value("sourceSchemaVersion");
        const double sourceNumber = sourceVersion.toDouble();
        if (!sourceVersion.isDouble() || sourceNumber < 1
            || sourceNumber > std::numeric_limits<quint32>::max()
            || sourceVersion != QJsonValue(double(quint32(sourceNumber))))
            return fail(QStringLiteral("manifest 源迁移版本无效"), error);
        decoded.sourceSchemaVersion = quint32(sourceNumber);
        const auto secrets = root.value("externalSecretRefs").toArray();
        if (quint64(secrets.size()) > limits.maximumEntries)
            return fail(QStringLiteral("manifest 外部秘密引用数量超过上限"), error);
        for (const auto &reference : secrets) {
            if (!reference.isString()) return fail(QStringLiteral("manifest 外部秘密引用类型无效"), error);
            decoded.externalSecretRefs.append(reference.toString());
        }
        const auto projects = root.value("projects").toArray();
        const auto watermarks = root.value("watermarks").toArray();
        if (quint64(projects.size()) > limits.maximumEntries || quint64(watermarks.size()) > limits.maximumEntries)
            return fail(QStringLiteral("manifest 快照条目超过上限"), error);
        quint64 revisionCount = 0;
        for (const auto &value : projects) {
            if (!value.isObject()) return fail(QStringLiteral("manifest 工程快照不是对象"), error);
            const auto object = value.toObject();
            PackageProjectSnapshot project;
            if (!fields(object, {"projectId", "activeRevisionId", "projectRowVersion", "revisions", "configurationSha256"})
                || !object.value("projectId").isString() || !object.value("activeRevisionId").isString()
                || !object.value("revisions").isArray() || !object.value("configurationSha256").isString()
                || !parseUnsignedString(object.value("projectRowVersion"), &project.projectRowVersion))
                return fail(QStringLiteral("manifest 工程快照字段无效"), error);
            project.projectId = object.value("projectId").toString();
            project.activeRevisionId = object.value("activeRevisionId").toString();
            project.configurationSha256 = object.value("configurationSha256").toString().toLatin1();
            for (const auto &item : object.value("revisions").toArray()) {
                if (++revisionCount > limits.maximumEntries || !item.isObject())
                    return fail(QStringLiteral("manifest 修订快照超限或无效"), error);
                const auto revision = item.toObject();
                PackageRevisionSnapshot snapshot;
                if (!fields(revision, {"revisionId", "rowVersion", "contentSha256"})
                    || !revision.value("revisionId").isString() || !revision.value("contentSha256").isString()
                    || !parseUnsignedString(revision.value("rowVersion"), &snapshot.rowVersion))
                    return fail(QStringLiteral("manifest 修订快照字段无效"), error);
                snapshot.revisionId = revision.value("revisionId").toString();
                snapshot.contentSha256 = revision.value("contentSha256").toString().toLatin1();
                project.revisions.append(std::move(snapshot));
            }
            decoded.projects.append(std::move(project));
        }
        const auto identity = root.value("identitySnapshot").toObject();
        auto &snapshot = decoded.identitySnapshot;
        if (!fields(identity, {"accountCount", "roleCount", "bindingCount", "contentSha256", "authzVectorSha256"})
            || !identity.value("contentSha256").isString() || !identity.value("authzVectorSha256").isString()
            || !parseUnsignedString(identity.value("accountCount"), &snapshot.accountCount)
            || !parseUnsignedString(identity.value("roleCount"), &snapshot.roleCount)
            || !parseUnsignedString(identity.value("bindingCount"), &snapshot.bindingCount))
            return fail(QStringLiteral("manifest 身份快照字段无效"), error);
        snapshot.contentSha256 = identity.value("contentSha256").toString().toLatin1();
        snapshot.authzVectorSha256 = identity.value("authzVectorSha256").toString().toLatin1();
        for (const auto &value : watermarks) {
            if (!value.isObject()) return fail(QStringLiteral("manifest 水位不是对象"), error);
            const auto object = value.toObject();
            PackageWatermarkSummary watermark;
            if (!fields(object, {"participantId", "projectId", "nodeId", "streamId", "nextSequence", "recordCount", "contentSha256"})
                || !object.value("participantId").isString() || !object.value("projectId").isString()
                || !object.value("nodeId").isString() || !object.value("streamId").isString()
                || !object.value("contentSha256").isString()
                || !parseUnsignedString(object.value("nextSequence"), &watermark.nextSequence)
                || !parseUnsignedString(object.value("recordCount"), &watermark.recordCount))
                return fail(QStringLiteral("manifest 水位字段无效"), error);
            watermark.participantId = object.value("participantId").toString();
            watermark.projectId = object.value("projectId").toString();
            watermark.nodeId = object.value("nodeId").toString();
            watermark.streamId = object.value("streamId").toString();
            watermark.contentSha256 = object.value("contentSha256").toString().toLatin1();
            decoded.watermarks.append(std::move(watermark));
        }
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
    if (manifest.formatVersion != PackageManifest::CurrentFormatVersion
        && manifest.formatVersion != PackageManifest::LegacyFormatVersion)
        report.errors.push_back(QStringLiteral("formatVersion 不受支持"));
    const bool instance = manifest.scope == PackageScope::Instance;
    const bool current = manifest.formatVersion == PackageManifest::CurrentFormatVersion;
    if (packageScopeName(manifest.scope).isEmpty()
        || (instance && (!current || manifest.packageType != PackageCoverage::FullBackup)))
        report.errors.push_back(QStringLiteral("实例范围仅支持新版完整备份"));
    if (manifest.producerVersion.trimmed().isEmpty() || manifest.producerVersion.size() > 64
        || !isStableId(manifest.sourceDeploymentId)
        || !isStableId(manifest.sourceIdentityDomainId)
        || manifest.authzVersion.size() > 32
        || (!instance && (!isStableId(manifest.projectId)
            || !isStableId(manifest.projectRevisionId) || manifest.authzVersion.trimmed().isEmpty()))
        || !manifest.exportBoundaryUtc.isValid()) {
        report.errors.push_back(QStringLiteral("manifest 来源、工程版本或导出边界不完整"));
    }
    if (instance && (!manifest.projectId.isEmpty() || !manifest.projectRevisionId.isEmpty()
        || !manifest.authzVersion.isEmpty()))
        report.errors.push_back(QStringLiteral("实例范围不得携带模糊的单工程版本或单主体授权版本"));
    if (!current && (!manifest.projects.isEmpty() || !manifest.watermarks.isEmpty()
        || !manifest.identitySnapshot.contentSha256.isEmpty() || !manifest.identitySnapshot.authzVectorSha256.isEmpty()
        || manifest.identitySnapshot.accountCount || manifest.identitySnapshot.roleCount || manifest.identitySnapshot.bindingCount
        || manifest.sourceSchemaVersion || !manifest.externalSecretRefs.isEmpty()))
        report.errors.push_back(QStringLiteral("旧格式不能携带新版实例快照"));
    if (current && manifest.packageType != PackageCoverage::SanitizedTemplate
        && (!manifest.security.encrypted || manifest.security.algorithm != u"AES-256-GCM"))
        report.errors.push_back(QStringLiteral("新版完整包必须采用受支持的认证加密"));
    if (manifest.security.encrypted
        && (manifest.security.algorithm.trimmed().isEmpty()
            || manifest.security.algorithm.size() > 128
            || manifest.security.keyReference.trimmed().isEmpty()
            || manifest.security.keyReference.size() > 256)) {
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
    QVector<PackageParticipantDescriptor> order;
    QString orderError;
    if (!registry.resolveOrder(manifest.packageType, &order, &orderError))
        report.errors.append(orderError);
    QSet<QString> moduleIds;
    QHash<QString, PackageModuleRequirement> requirements;
    for (const auto &module : manifest.modules) {
        if (!isStableId(module.participantId) || module.schemaVersion == 0
            || moduleIds.contains(module.participantId)) {
            report.errors.push_back(QStringLiteral("模块声明为空、版本无效或重复：%1")
                                        .arg(module.participantId));
            continue;
        }
        moduleIds.insert(module.participantId);
        requirements.insert(module.participantId, module);
        const auto *descriptor = findDescriptor(descriptors, module.participantId);
        if (current && module.participantId == u"identity.authorization" && manifest.sourceSchemaVersion
            && ((manifest.sourceSchemaVersion >= 37 && module.schemaVersion != 3)
                || (manifest.sourceSchemaVersion < 37 && module.schemaVersion > 2)))
            report.errors.push_back(QStringLiteral("身份范围策略参与器版本与源迁移版本不匹配"));
        if (current && descriptor && descriptor->introducedSourceSchemaVersion > manifest.sourceSchemaVersion)
            report.errors.push_back(QStringLiteral("模块未存在于所声明的源迁移版本：%1").arg(module.participantId));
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
            const auto declared = requirements.constFind(dependency);
            const auto *target = findDescriptor(descriptors, dependency);
            if (declared == requirements.cend() || !target
                || !target->coverage.contains(manifest.packageType)
                || declared->schemaVersion > target->schemaVersion
                || (module.required && !declared->required)) {
                report.errors.push_back(QStringLiteral("模块 %1 缺少依赖声明：%2")
                                            .arg(module.participantId, dependency));
            }
        }
    }

    if (static_cast<quint64>(manifest.entries.size()) > limits.maximumEntries)
        report.errors.push_back(QStringLiteral("包文件数量超过上限"));
    QSet<QString> foldedPaths;
    QHash<QString, quint64> records;
    QHash<QString, quint64> bytes;
    QHash<QString, qsizetype> entryCounts;
    QHash<QString, QByteArray> entryHashes;
    QSet<QString> entryParticipants;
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
        entryParticipants.insert(entry.participantId);
        ++entryCounts[entry.participantId];
        entryHashes.insert(entry.participantId, entry.sha256);
        if (std::numeric_limits<quint64>::max() - records.value(entry.participantId) < entry.recordCount
            || std::numeric_limits<quint64>::max() - bytes.value(entry.participantId) < entry.uncompressedBytes) {
            report.errors.append(QStringLiteral("参与器计数发生溢出"));
        } else {
            records[entry.participantId] += entry.recordCount;
            bytes[entry.participantId] += entry.uncompressedBytes;
        }
        if (current && ((!entry.recordCount && entry.uncompressedBytes)
            || (entry.recordCount && !entry.uncompressedBytes)
            || (!entry.recordCount && entry.sha256 != QCryptographicHash::hash(QByteArray{}, QCryptographicHash::Sha256).toHex())))
            report.errors.append(QStringLiteral("空参与器条目必须使用零计数、零字节及空内容摘要"));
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

    if (instance) {
        // A caller-supplied subset registry cannot turn an incomplete backup
        // into a complete instance backup. All production identities are fixed.
        auto required = productionPackageParticipantDescriptors();
        for (const auto &descriptor : descriptors)
            if (descriptor.coverage.contains(PackageCoverage::FullBackup)) required.append(descriptor);
        for (const auto &descriptor : required) {
            if (!descriptor.coverage.contains(PackageCoverage::FullBackup)) continue;
            if (descriptor.introducedSourceSchemaVersion > manifest.sourceSchemaVersion) continue;
            const auto declared = requirements.constFind(descriptor.participantId);
            const auto *registered = findDescriptor(descriptors, descriptor.participantId);
            if (declared == requirements.cend() || !declared->required || !registered
                || !registered->coverage.contains(PackageCoverage::FullBackup)
                || !entryParticipants.contains(descriptor.participantId))
                report.errors.append(QStringLiteral("完整实例缺少必需参与器或零记录条目：%1").arg(descriptor.participantId));
        }
    }
    if (current) {
        if (!manifest.sourceSchemaVersion || quint64(manifest.externalSecretRefs.size()) > limits.maximumEntries)
            report.errors.append(QStringLiteral("源迁移版本缺失或外部秘密引用数量超限"));
        QSet<QString> secretRefs;
        static const QRegularExpression referencePattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,255}\\z"));
        for (const auto &reference : manifest.externalSecretRefs) {
            if (!referencePattern.match(reference).hasMatch() || secretRefs.contains(reference))
                report.errors.append(QStringLiteral("外部秘密引用无效或重复"));
            secretRefs.insert(reference);
        }
        const auto &identity = manifest.identitySnapshot;
        if (!digest(identity.contentSha256) || !digest(identity.authzVectorSha256)
            || identity.accountCount > limits.maximumTotalRecords || identity.roleCount > limits.maximumTotalRecords
            || identity.bindingCount > limits.maximumTotalRecords)
            report.errors.append(QStringLiteral("身份快照计数或摘要无效"));
        QSet<QString> projects, revisions;
        quint64 revisionCount = 0;
        if (quint64(manifest.projects.size()) > limits.maximumEntries
            || quint64(manifest.watermarks.size()) > limits.maximumEntries)
            report.errors.append(QStringLiteral("快照条目超过上限"));
        for (const auto &project : manifest.projects) {
            if (!isStableId(project.projectId) || projects.contains(project.projectId)
                || !project.projectRowVersion || !digest(project.configurationSha256))
                report.errors.append(QStringLiteral("工程快照身份、版本或摘要无效"));
            projects.insert(project.projectId);
            QSet<QString> ownRevisions;
            for (const auto &revision : project.revisions) {
                ++revisionCount;
                if (!isStableId(revision.revisionId) || revisions.contains(revision.revisionId)
                    || !revision.rowVersion || !digest(revision.contentSha256))
                    report.errors.append(QStringLiteral("修订快照身份、版本或摘要无效"));
                revisions.insert(revision.revisionId);
                ownRevisions.insert(revision.revisionId);
            }
            if (!project.activeRevisionId.isEmpty() && !ownRevisions.contains(project.activeRevisionId))
                report.errors.append(QStringLiteral("工程生效修订不属于该工程快照"));
            if (!instance && project.projectId == manifest.projectId && !ownRevisions.contains(manifest.projectRevisionId))
                report.errors.append(QStringLiteral("所选工程修订不在工程快照中"));
        }
        if (revisionCount > limits.maximumEntries)
            report.errors.append(QStringLiteral("修订快照数量超过上限"));
        if (!instance && (projects.size() != 1 || !projects.contains(manifest.projectId)))
            report.errors.append(QStringLiteral("工程范围快照不能包含其他工程"));
        QSet<QString> watermarkKeys, watermarkParticipants;
        QHash<QString, quint64> watermarkCounts;
        QHash<QString, qsizetype> watermarkSummaries;
        for (const auto &watermark : manifest.watermarks) ++watermarkSummaries[watermark.participantId];
        for (const auto &watermark : manifest.watermarks) {
            const auto key = QJsonDocument(QJsonArray{watermark.participantId, watermark.projectId,
                watermark.nodeId, watermark.streamId}).toJson(QJsonDocument::Compact);
            if (!requirements.contains(watermark.participantId) || watermarkKeys.contains(QString::fromUtf8(key))
                || !digest(watermark.contentSha256)
                || (!watermark.projectId.isEmpty() && !projects.contains(watermark.projectId))
                || (!watermark.nodeId.isEmpty() && !isStableId(watermark.nodeId))
                || (!watermark.streamId.isEmpty() && !isStableId(watermark.streamId))
                || ((!watermark.nodeId.isEmpty() || !watermark.streamId.isEmpty() || watermark.nextSequence)
                    && (watermark.projectId.isEmpty() || watermark.nodeId.isEmpty() || watermark.streamId.isEmpty()
                        || !watermark.nextSequence)))
                report.errors.append(QStringLiteral("水位身份、范围、序号或摘要无效"));
            const auto emptyHash = QCryptographicHash::hash(QByteArray{}, QCryptographicHash::Sha256).toHex();
            if ((!watermark.recordCount && watermark.contentSha256 != emptyHash)
                || (watermarkSummaries.value(watermark.participantId) == 1
                    && entryCounts.value(watermark.participantId) == 1
                    && watermark.projectId.isEmpty() && watermark.nodeId.isEmpty() && watermark.streamId.isEmpty()
                    && !watermark.nextSequence && watermark.contentSha256 != entryHashes.value(watermark.participantId)))
                report.errors.append(QStringLiteral("参与器聚合水位摘要与内容清单不一致"));
            watermarkKeys.insert(QString::fromUtf8(key));
            watermarkParticipants.insert(watermark.participantId);
            if (std::numeric_limits<quint64>::max() - watermarkCounts.value(watermark.participantId) < watermark.recordCount)
                report.errors.append(QStringLiteral("水位计数溢出"));
            else watermarkCounts[watermark.participantId] += watermark.recordCount;
        }
        for (const auto &module : manifest.modules)
            if (module.required && (!watermarkParticipants.contains(module.participantId)
                || watermarkCounts.value(module.participantId) != records.value(module.participantId)))
                report.errors.append(QStringLiteral("参与器水位计数与内容清单不一致：%1").arg(module.participantId));
        if (identity.accountCount != records.value(QStringLiteral("identity.accounts"))
            || quint64(manifest.projects.size()) != records.value(QStringLiteral("project.metadata"))
            || revisionCount != records.value(QStringLiteral("project.revisions")))
            report.errors.append(QStringLiteral("工程、修订或身份对象数与内容清单不一致"));
    }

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
