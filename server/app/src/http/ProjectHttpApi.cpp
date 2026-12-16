#include "PointMaintenanceOrderPrivate.h"
#include "powercommscada/app/ProjectHttpApi.h"
#include "powercommscada/app/InstanceConfigurationStore.h"

#include "powercommscada/identity/Authorization.h"
#include "powercommscada/project/PublicationPreparationWorker.h"
#include "powercommscada/project/DraftArtifactWorker.h"
#include "powercommscada/project/ProjectRebuild.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLoggingCategory>
#include <QRegularExpression>
#include <QUrlQuery>

#include <limits>
#include <memory>

namespace powercommscada::app {
using namespace session_http;
namespace {

Q_LOGGING_CATEGORY(projectReadLog, "scada.project.read")

transport::HttpResponse projectReadUnavailable(const transport::HttpRequest &context,
    const QString &diagnostic, QString code, QString message)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Z0-9_:]{1,64}\\z"));
    qCWarning(projectReadLog).noquote() << code << "diagnostic="
        << (pattern.match(diagnostic).hasMatch() ? diagnostic : QStringLiteral("UNAVAILABLE"));
    return publicError(context, 503, std::move(code), std::move(message), true);
}

transport::HttpResponse draftListUnavailable(const transport::HttpRequest &context,
    const QString &diagnostic)
{
    return projectReadUnavailable(context, diagnostic, QStringLiteral("DRAFT_LIST_UNAVAILABLE"),
        QStringLiteral("暂时无法读取工程草稿，请稍后重试"));
}

transport::HttpResponse publicationReadUnavailable(const transport::HttpRequest &context,
    const QString &diagnostic)
{
    return projectReadUnavailable(context, diagnostic, QStringLiteral("PUBLICATION_READ_UNAVAILABLE"),
        QStringLiteral("暂时无法读取发布任务状态，请稍后重试"));
}

QString draftModelFailureMessage(QStringView diagnostic)
{
    if (diagnostic == u"REALTIME_BUNDLE_HISTORY_UNSUPPORTED")
        return QStringLiteral("此草稿包含暂不支持的事件历史策略，不能发布；实时历史策略可用于分区发布，已保存的策略保持不变。");
    if (diagnostic == u"REALTIME_BUNDLE_ALARM_UNSUPPORTED")
        return QStringLiteral("此草稿包含告警规则，分区告警链路尚未接通，不能发布。");
    if (diagnostic == u"BUNDLE_PREPARATION_DISABLED")
        return QStringLiteral("服务尚未启用分区发布，请检查服务端部署配置。");
    // Only exact, curated diagnostics become public guidance. Raw database or
    // Framework errors, paths and arbitrary diagnostics stay inside the server.
    if (diagnostic == u"MODEL_INPUT_CHANNEL_INVALID")
        return QStringLiteral("启用的输入引用了停用或不存在的采集设备。请检查设备启用状态或停用相关输入。");
    if (diagnostic == u"MODEL_NODE_NO_ENABLED_CHANNELS")
        return QStringLiteral("目标节点没有启用的采集通道。请检查设备启用状态和负责节点。");
    if (diagnostic == u"MODEL_DUPLICATE_ACQUISITION")
        return QStringLiteral("启用设备的地址、端口和公共地址重复。请核对采集来源。");
    if (diagnostic == u"MODEL_POINT_MULTIPLE_WRITERS")
        return QStringLiteral("一个逻辑点有多个启用来源。请只保留一个启用输入后重试。");
    return QStringLiteral("节点草稿模型无效");
}

QJsonObject projectDirectoryJson(
    const identity::AuthorizedProjectSummary &project)
{
    return QJsonObject{
        {QStringLiteral("projectId"), project.projectId},
        {QStringLiteral("name"), project.name},
        {QStringLiteral("status"), project.status},
        {QStringLiteral("activeRevisionId"),
         project.activeRevisionId.isEmpty()
             ? QJsonValue(QJsonValue::Null)
             : QJsonValue(project.activeRevisionId)},
        {QStringLiteral("rowVersion"), QString::number(project.rowVersion)},
    };
}

struct ProjectDirectoryQuery
{
    QString afterProjectId;
    int limit = 20;
};

std::optional<ProjectDirectoryQuery> parseProjectDirectoryQuery(
    const transport::HttpRequest &request)
{
    if (!request.body.isEmpty() || request.query.size() > 100)
        return std::nullopt;
    ProjectDirectoryQuery result;
    if (request.query.isEmpty()) return result;
    const QStringList fields = request.query.split(u'&', Qt::KeepEmptyParts);
    if (fields.size() > 2) return std::nullopt;
    bool sawLimit = false;
    bool sawAfter = false;
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    static const QRegularExpression limitPattern(
        QStringLiteral("^[1-9][0-9]{0,2}$"));
    for (const QString &field : fields) {
        if (field.startsWith(QStringLiteral("limit=")) && !sawLimit) {
            const QString value = field.mid(6);
            if (!limitPattern.match(value).hasMatch()) return std::nullopt;
            result.limit = value.toInt();
            sawLimit = true;
        } else if (field.startsWith(QStringLiteral("afterProjectId="))
                   && !sawAfter) {
            result.afterProjectId = field.mid(15);
            sawAfter = true;
        } else {
            return std::nullopt;
        }
    }
    if (result.limit > 100
        || (sawAfter && !idPattern.match(result.afterProjectId).hasMatch()))
        return std::nullopt;
    return result;
}

std::optional<QPair<QString, QString>> parsePublicationTaskQuery(
    const transport::HttpRequest &request)
{
    if (!request.body.isEmpty() || request.query.size() > 420)
        return std::nullopt;
    const auto fields = QUrlQuery(request.query).queryItems(QUrl::FullyDecoded);
    if (fields.size() != 1 && fields.size() != 2) return std::nullopt;
    QString projectId;
    QString publicationId;
    for (const auto &field : fields) {
        if (field.first == QStringLiteral("projectId") && projectId.isEmpty())
            projectId = field.second;
        else if (field.first == QStringLiteral("publicationId")
                 && publicationId.isEmpty())
            publicationId = field.second;
        else
            return std::nullopt;
    }
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(projectId).hasMatch()
        || (fields.size() == 2 && !idPattern.match(publicationId).hasMatch())) return std::nullopt;
    return QPair<QString, QString>{projectId, publicationId};
}

struct PublicationSourceQuery
{
    QString projectId;
    QString revisionId;
    QString nodeId;
};

std::optional<PublicationSourceQuery> parsePublicationSourceQuery(
    const transport::HttpRequest &request)
{
    if (!request.body.isEmpty() || request.query.size() > 420)
        return std::nullopt;
    const auto fields = QUrlQuery(request.query).queryItems(QUrl::FullyDecoded);
    if (fields.size() != 3) return std::nullopt;
    PublicationSourceQuery result;
    for (const auto &field : fields) {
        if (field.first == QStringLiteral("projectId")
            && result.projectId.isEmpty()) result.projectId = field.second;
        else if (field.first == QStringLiteral("revisionId")
                 && result.revisionId.isEmpty()) result.revisionId = field.second;
        else if (field.first == QStringLiteral("nodeId")
                 && result.nodeId.isEmpty()) result.nodeId = field.second;
        else return std::nullopt;
    }
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(result.projectId).hasMatch()
        || !idPattern.match(result.revisionId).hasMatch()
        || !idPattern.match(result.nodeId).hasMatch()) return std::nullopt;
    return result;
}

std::optional<project::DraftArtifactSaveRequest> parseDraftArtifactSave(
    const transport::HttpRequest &request, qsizetype maximumBodyBytes)
{
    if (!request.query.isEmpty() || !contentTypeIsJson(request)
        || request.body.isEmpty() || request.body.size() > maximumBodyBytes)
        return std::nullopt;
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(request.body, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return std::nullopt;
    const QJsonObject object = document.object();
    static const QSet<QString> allowed{
        QStringLiteral("schemaVersion"), QStringLiteral("projectId"),
        QStringLiteral("revisionId"), QStringLiteral("nodeId"),
        QStringLiteral("expectedRevisionRowVersion"),
        QStringLiteral("expectedArtifactRowVersion"), QStringLiteral("runtimeModelBase64"), QStringLiteral("artifactFormat")};
    if (object.size() != allowed.size() - (object.contains("runtimeModelBase64") ? 0 : 1) - (object.contains("artifactFormat") ? 0 : 1)
        || object.value(QStringLiteral("schemaVersion"))
            != QJsonValue(QStringLiteral("1"))) return std::nullopt;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!allowed.contains(it.key())) return std::nullopt;
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    static const QRegularExpression versionPattern(
        QStringLiteral("^(0|[1-9][0-9]*)$"));
    project::DraftArtifactSaveRequest result;
    const auto id = [&](QStringView key, QString *destination) {
        const QJsonValue value = object.value(key.toString());
        if (!value.isString() || !idPattern.match(value.toString()).hasMatch())
            return false;
        *destination = value.toString();
        return true;
    };
    const auto version = [&](QStringView key, quint64 *destination) {
        const QJsonValue value = object.value(key.toString());
        if (!value.isString()
            || !versionPattern.match(value.toString()).hasMatch()) return false;
        bool okay = false;
        *destination = value.toString().toULongLong(&okay);
        return okay;
    };
    if (!id(u"projectId", &result.projectId)
        || !id(u"revisionId", &result.revisionId)
        || !id(u"nodeId", &result.nodeId)
        || !version(u"expectedRevisionRowVersion",
                    &result.expectedRevisionRowVersion)
        || !version(u"expectedArtifactRowVersion",
                    &result.expectedArtifactRowVersion)
        || result.expectedRevisionRowVersion == 0) return std::nullopt;
    if (object.contains("artifactFormat")) {
        if (object.value("artifactFormat") != QJsonValue("bundle_v1") || object.contains("runtimeModelBase64"))
            return std::nullopt;
        result.artifactFormat="bundle_v1";
    }
    if (object.contains("runtimeModelBase64")) {
        const auto input=object.value("runtimeModelBase64");
        if (!input.isString() || input.toString().size()>((project::MaximumForwardRuntimeModelBytes+2)/3)*4) return std::nullopt;
        const auto bytes=input.toString().toLatin1();
        result.runtimeModelJson=QByteArray::fromBase64(bytes,QByteArray::AbortOnBase64DecodingErrors);
        if (result.runtimeModelJson.isEmpty() || result.runtimeModelJson.size()>project::MaximumForwardRuntimeModelBytes
            || result.runtimeModelJson.toBase64()!=bytes) return std::nullopt;
    }
    return result;
}

std::optional<project::DraftCreateRequest> parseDraftCreate(
    const transport::HttpRequest &request, qsizetype maximumBodyBytes)
{
    if (!request.query.isEmpty() || !contentTypeIsJson(request)
        || request.body.isEmpty() || request.body.size() > maximumBodyBytes)
        return std::nullopt;
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(request.body, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return std::nullopt;
    const QJsonObject object = document.object();
    static const QSet<QString> allowed{
        QStringLiteral("schemaVersion"), QStringLiteral("projectId"),
        QStringLiteral("revisionId"), QStringLiteral("expectedActiveRevisionId"),
        QStringLiteral("expectedProjectRowVersion"), QStringLiteral("changeNote")};
    if (object.size() != allowed.size()
        || object.value(QStringLiteral("schemaVersion"))
            != QJsonValue(QStringLiteral("1"))) return std::nullopt;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!allowed.contains(it.key())) return std::nullopt;
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    static const QRegularExpression versionPattern(
        QStringLiteral("^[1-9][0-9]*$"));
    project::DraftCreateRequest result;
    const auto id = [&](QStringView key, QString *destination) {
        const QJsonValue value = object.value(key.toString());
        if (!value.isString() || !idPattern.match(value.toString()).hasMatch())
            return false;
        *destination = value.toString();
        return true;
    };
    if (!id(u"projectId", &result.projectId)
        || !id(u"revisionId", &result.revisionId)) return std::nullopt;
    const QJsonValue baseline = object.value(QStringLiteral("expectedActiveRevisionId"));
    if (!baseline.isNull()
        && (!baseline.isString()
            || !idPattern.match(baseline.toString()).hasMatch())) return std::nullopt;
    result.expectedActiveRevisionId = baseline.toString();
    const QJsonValue version = object.value(QStringLiteral("expectedProjectRowVersion"));
    if (!version.isString()
        || !versionPattern.match(version.toString()).hasMatch()) return std::nullopt;
    bool okay = false;
    result.expectedProjectRowVersion = version.toString().toULongLong(&okay);
    if (!okay || !result.expectedProjectRowVersion) return std::nullopt;
    const QJsonValue note = object.value(QStringLiteral("changeNote"));
    if (!note.isString() || note.toString().size() > 500) return std::nullopt;
    result.changeNote = note.toString();
    return result;
}

std::optional<QPair<QString, QString>> parseDraftRevisionQuery(
    const transport::HttpRequest &request)
{
    if (!request.body.isEmpty() || request.query.size() > 420)
        return std::nullopt;
    const auto fields = QUrlQuery(request.query).queryItems(QUrl::FullyDecoded);
    if (fields.size() != 2) return std::nullopt;
    QString projectId;
    QString revisionId;
    for (const auto &field : fields) {
        if (field.first == QStringLiteral("projectId") && projectId.isEmpty())
            projectId = field.second;
        else if (field.first == QStringLiteral("revisionId")
                 && revisionId.isEmpty()) revisionId = field.second;
        else return std::nullopt;
    }
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(projectId).hasMatch()
        || !idPattern.match(revisionId).hasMatch()) return std::nullopt;
    return QPair<QString, QString>{projectId, revisionId};
}

transport::HttpResponse draftRevisionResponse(
    const project::ProjectRevision &draft, int status = 200)
{
    auto response = transport::HttpResponse::json(QJsonObject{
        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
        {QStringLiteral("projectId"), draft.projectId},
        {QStringLiteral("revisionId"), draft.revisionId},
        {QStringLiteral("basedOnRevisionId"),
         draft.basedOnRevisionId.isEmpty()
            ? QJsonValue(QJsonValue::Null) : QJsonValue(draft.basedOnRevisionId)},
        {QStringLiteral("revisionNumber"), QString::number(draft.revisionNumber)},
        {QStringLiteral("rowVersion"), QString::number(draft.rowVersion)},
        {QStringLiteral("status"), QStringLiteral("draft")}}, status);
    disableCaching(&response);
    return response;
}

std::optional<project::DraftRevisionListRequest> parseDraftRevisionList(
    const transport::HttpRequest &request)
{
    if (!request.body.isEmpty() || request.query.size() > 420) return std::nullopt;
    const auto fields = QUrlQuery(request.query).queryItems(QUrl::FullyDecoded);
    if (fields.isEmpty() || fields.size() > 3) return std::nullopt;
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    static const QRegularExpression numberPattern(QStringLiteral("^[1-9][0-9]*$"));
    QSet<QString> seen;
    project::DraftRevisionListRequest result;
    for (const auto &field : fields) {
        if (seen.contains(field.first)) return std::nullopt;
        seen.insert(field.first);
        if (field.first == QStringLiteral("projectId")) {
            if (!idPattern.match(field.second).hasMatch()) return std::nullopt;
            result.projectId = field.second;
        } else if (field.first == QStringLiteral("limit")
                   || field.first == QStringLiteral("beforeRevisionNumber")) {
            if (field.second.size() > 20 || !numberPattern.match(field.second).hasMatch())
                return std::nullopt;
            bool okay = false;
            const quint64 number = field.second.toULongLong(&okay);
            if (!okay || !number) return std::nullopt;
            if (field.first == QStringLiteral("limit")) {
                if (number > 50) return std::nullopt;
                result.limit = static_cast<int>(number);
            } else result.beforeRevisionNumber = number;
        } else return std::nullopt;
    }
    if (result.projectId.isEmpty()) return std::nullopt;
    return result;
}

std::optional<project::DraftChannelCreateRequest> parseDraftChannelCreate(
    const transport::HttpRequest &request, qsizetype maximumBodyBytes, bool update)
{
    if (!request.query.isEmpty() || !contentTypeIsJson(request)
        || request.body.isEmpty() || request.body.size() > maximumBodyBytes)
        return std::nullopt;
    QJsonParseError error{};
    const auto document = QJsonDocument::fromJson(request.body, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return std::nullopt;
    const QJsonObject object = document.object();
    QSet<QString> allowed{
        QStringLiteral("schemaVersion"), QStringLiteral("projectId"),
        QStringLiteral("revisionId"), QStringLiteral("channelId"),
        QStringLiteral("nodeId"), QStringLiteral("expectedRevisionRowVersion"),
        QStringLiteral("enabled"), QStringLiteral("iec104Client"), QStringLiteral("protocolId")};
    if (update) allowed.insert(QStringLiteral("expectedChannelRowVersion"));
    if (object.size() != allowed.size()-(object.contains("protocolId")?0:1)
        || object.value(QStringLiteral("schemaVersion"))
            != QJsonValue(QStringLiteral("1")))
        return std::nullopt;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!allowed.contains(it.key())) return std::nullopt;
    const auto protocol=object.contains("protocolId")?object.value("protocolId").toString():QStringLiteral("iec104");
    if (protocol!="iec104" && protocol!="iec61850") return std::nullopt;
    static const QRegularExpression versionPattern(QStringLiteral("^[1-9][0-9]*$"));
    const auto version = object.value(QStringLiteral("expectedRevisionRowVersion"));
    if (!version.isString() || !versionPattern.match(version.toString()).hasMatch()
        || !object.value(QStringLiteral("enabled")).isBool()
        || (protocol=="iec104" ? !object.value("iec104Client").isObject() : !object.value("iec104Client").isNull()))
        return std::nullopt;
    bool okay = false;
    project::DraftChannelCreateRequest result;
    result.expectedRevisionRowVersion = version.toString().toULongLong(&okay);
    if (!okay || !result.expectedRevisionRowVersion) return std::nullopt;
    if (update) {
        const auto channelVersion = object.value(QStringLiteral("expectedChannelRowVersion"));
        if (!channelVersion.isString() || !versionPattern.match(channelVersion.toString()).hasMatch())
            return std::nullopt;
        result.expectedChannelRowVersion = channelVersion.toString().toULongLong(&okay);
        if (!okay || !result.expectedChannelRowVersion) return std::nullopt;
    }
    auto &channel = result.channel;
    for (const auto &key : {QStringLiteral("projectId"),
                            QStringLiteral("revisionId"),
                            QStringLiteral("channelId"),
                            QStringLiteral("nodeId")})
        if (!object.value(key).isString()) return std::nullopt;
    channel.projectId = object.value(QStringLiteral("projectId")).toString();
    channel.revisionId = object.value(QStringLiteral("revisionId")).toString();
    channel.channelId = object.value(QStringLiteral("channelId")).toString();
    channel.nodeId = object.value(QStringLiteral("nodeId")).toString();
    channel.role = project::ChannelRole::Acquisition;
    channel.protocolId = protocol;
    channel.enabled = object.value(QStringLiteral("enabled")).toBool();
    project::Iec104ClientSettings settings;
    if (protocol=="iec104" && !project::decodeIec104ClientSettings(
            QJsonDocument(object.value(QStringLiteral("iec104Client")).toObject())
                .toJson(QJsonDocument::Compact), &settings))
        return std::nullopt;
    if (protocol=="iec104") channel.iec104Client = std::move(settings);
    if (!project::validateChannel(channel)) return std::nullopt;
    return result;
}

std::optional<project::DraftChannelDeleteRequest> parseDraftChannelDelete(
    const transport::HttpRequest &request, qsizetype maximumBodyBytes)
{
    if (!request.query.isEmpty() || !contentTypeIsJson(request)
        || request.body.isEmpty() || request.body.size() > maximumBodyBytes)
        return std::nullopt;
    QJsonParseError error{};
    const auto document = QJsonDocument::fromJson(request.body, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) return std::nullopt;
    const auto object = document.object();
    const QSet<QString> allowed{QStringLiteral("schemaVersion"), QStringLiteral("projectId"),
        QStringLiteral("revisionId"), QStringLiteral("channelId"),
        QStringLiteral("expectedRevisionRowVersion"), QStringLiteral("expectedChannelRowVersion")};
    if (object.size() != allowed.size() || object.value(QStringLiteral("schemaVersion"))
        != QJsonValue(QStringLiteral("1"))) return std::nullopt;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!allowed.contains(it.key())) return std::nullopt;
    static const QRegularExpression idPattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    static const QRegularExpression versionPattern(QStringLiteral("^[1-9][0-9]*$"));
    for (const auto &key : {QStringLiteral("projectId"), QStringLiteral("revisionId"), QStringLiteral("channelId")})
        if (!object.value(key).isString() || !idPattern.match(object.value(key).toString()).hasMatch())
            return std::nullopt;
    project::DraftChannelDeleteRequest result;
    result.projectId = object.value(QStringLiteral("projectId")).toString();
    result.revisionId = object.value(QStringLiteral("revisionId")).toString();
    result.channelId = object.value(QStringLiteral("channelId")).toString();
    for (const auto &key : {QStringLiteral("expectedRevisionRowVersion"), QStringLiteral("expectedChannelRowVersion")}) {
        const auto value = object.value(key);
        if (!value.isString() || !versionPattern.match(value.toString()).hasMatch()) return std::nullopt;
        bool okay = false;
        const auto version = value.toString().toULongLong(&okay);
        if (!okay || !version) return std::nullopt;
        if (key == u"expectedRevisionRowVersion") result.expectedRevisionRowVersion = version;
        else result.expectedChannelRowVersion = version;
    }
    if (result.expectedRevisionRowVersion == std::numeric_limits<quint64>::max()) return std::nullopt;
    return result;
}

std::optional<project::DraftPointDeleteRequest> parseDraftPointDelete(
    const transport::HttpRequest &request, qsizetype maximumBodyBytes)
{
    if (!request.query.isEmpty() || !contentTypeIsJson(request)
        || request.body.isEmpty() || request.body.size() > maximumBodyBytes)
        return std::nullopt;
    QJsonParseError error{};
    const auto document = QJsonDocument::fromJson(request.body, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) return std::nullopt;
    const auto object = document.object();
    const QSet<QString> allowed{QStringLiteral("schemaVersion"), QStringLiteral("projectId"),
        QStringLiteral("revisionId"), QStringLiteral("pointId"),
        QStringLiteral("expectedRevisionRowVersion"), QStringLiteral("expectedPointRowVersion")};
    if (object.size() != allowed.size() || object.value(QStringLiteral("schemaVersion"))
        != QJsonValue(QStringLiteral("1"))) return std::nullopt;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!allowed.contains(it.key())) return std::nullopt;
    static const QRegularExpression idPattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    static const QRegularExpression versionPattern(QStringLiteral("^[1-9][0-9]*$"));
    for (const auto &key : {QStringLiteral("projectId"), QStringLiteral("revisionId"), QStringLiteral("pointId")})
        if (!object.value(key).isString() || !idPattern.match(object.value(key).toString()).hasMatch())
            return std::nullopt;
    project::DraftPointDeleteRequest result;
    result.projectId = object.value(QStringLiteral("projectId")).toString();
    result.revisionId = object.value(QStringLiteral("revisionId")).toString();
    result.pointId = object.value(QStringLiteral("pointId")).toString();
    for (const auto &key : {QStringLiteral("expectedRevisionRowVersion"), QStringLiteral("expectedPointRowVersion")}) {
        const auto value = object.value(key);
        if (!value.isString() || !versionPattern.match(value.toString()).hasMatch()) return std::nullopt;
        bool okay = false;
        const auto version = value.toString().toULongLong(&okay);
        if (!okay || !version) return std::nullopt;
        if (key == u"expectedRevisionRowVersion") result.expectedRevisionRowVersion = version;
        else result.expectedPointRowVersion = version;
    }
    if (result.expectedRevisionRowVersion == std::numeric_limits<quint64>::max()) return std::nullopt;
    return result;
}

std::optional<QPair<QString, QStringList>> parseDraftChannelQuery(
    const transport::HttpRequest &request)
{
    if (!request.body.isEmpty() || request.query.size() > 420)
        return std::nullopt;
    const auto fields = QUrlQuery(request.query).queryItems(QUrl::FullyDecoded);
    if (fields.size() != 3) return std::nullopt;
    QString projectId;
    QString revisionId;
    QString channelId;
    for (const auto &field : fields) {
        if (field.first == QStringLiteral("projectId") && projectId.isEmpty())
            projectId = field.second;
        else if (field.first == QStringLiteral("revisionId")
                 && revisionId.isEmpty()) revisionId = field.second;
        else if (field.first == QStringLiteral("channelId")
                 && channelId.isEmpty()) channelId = field.second;
        else return std::nullopt;
    }
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(projectId).hasMatch()
        || !idPattern.match(revisionId).hasMatch()
        || !idPattern.match(channelId).hasMatch()) return std::nullopt;
    return QPair<QString, QStringList>{projectId, {revisionId, channelId}};
}

std::optional<project::DraftChannelListRequest> parseDraftChannelList(
    const transport::HttpRequest &request)
{
    project::DraftChannelListRequest result;
    QSet<QString> seen;
    static const QRegularExpression idPattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!request.body.isEmpty() || request.query.size() > 500) return std::nullopt;
    const auto fields = QUrlQuery(request.query).queryItems(QUrl::FullyDecoded);
    for (const auto &field : fields) {
        if (seen.contains(field.first)) return std::nullopt;
        seen.insert(field.first);
        if (field.first == u"projectId") result.projectId = field.second;
        else if (field.first == u"revisionId") result.revisionId = field.second;
        else if (field.first == u"afterChannelId") {
            if (!idPattern.match(field.second).hasMatch()) return std::nullopt;
            result.afterChannelId = field.second;
        } else if (field.first == u"limit") {
            bool okay = false;
            result.limit = field.second.toInt(&okay);
            if (!okay || QString::number(result.limit) != field.second
                || result.limit < 1 || result.limit > 100) return std::nullopt;
        } else return std::nullopt;
    }
    if (!idPattern.match(result.projectId).hasMatch()
        || !idPattern.match(result.revisionId).hasMatch()) return std::nullopt;
    return result;
}

transport::HttpResponse draftChannelResponse(
    const project::Channel &channel, int status = 200)
{
    auto response = transport::HttpResponse::json(QJsonObject{
        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
        {QStringLiteral("projectId"), channel.projectId},
        {QStringLiteral("revisionId"), channel.revisionId},
        {QStringLiteral("channelId"), channel.channelId},
        {QStringLiteral("nodeId"), channel.nodeId},
        {QStringLiteral("role"), project::channelRoleName(channel.role)},
        {QStringLiteral("protocolId"), channel.protocolId},
        {QStringLiteral("enabled"), channel.enabled},
        {QStringLiteral("rowVersion"), QString::number(channel.rowVersion)},
        {QStringLiteral("iec104Client"), channel.iec104Client
            ? QJsonValue(QJsonDocument::fromJson(project::encodeIec104ClientSettings(*channel.iec104Client)).object())
            : QJsonValue::Null}}, status);
    disableCaching(&response);
    return response;
}

std::optional<project::DraftPointCreateRequest> parseDraftPointDefinition(
    const QJsonObject &object, bool update, bool paste = false)
{
    QSet<QString> allowed{
        QStringLiteral("schemaVersion"), QStringLiteral("projectId"),
        QStringLiteral("revisionId"), QStringLiteral("pointId"),
        QStringLiteral("type"), QStringLiteral("name"), QStringLiteral("unit"),
        QStringLiteral("expectedRevisionRowVersion"),
        QStringLiteral("iec104Inputs"), QStringLiteral("historyPolicy")};
    if (update) allowed.insert(QStringLiteral("expectedPointRowVersion"));
    if (object.contains(QStringLiteral("stateSemantics")))
        allowed.insert(QStringLiteral("stateSemantics"));
    if (object.contains("inputProtocol")) {
        if (update || object.value("inputProtocol")!="iec61850") return std::nullopt;
        allowed.insert("inputProtocol");
    }
    if (object.contains("sourceKind")) {
        if (update || object.value("sourceKind")!="unbound" || object.contains("inputProtocol")) return std::nullopt;
        allowed.insert("sourceKind");
    }
    if (object.contains("referencePointId") || object.contains("expectedReferenceRowVersion")) {
        if(update||!object.contains("referencePointId")||!object.contains("expectedReferenceRowVersion")||object.contains("sourceKind")||object.contains("inputProtocol"))return std::nullopt;
        allowed.insert("referencePointId");allowed.insert("expectedReferenceRowVersion");
    }
    if (object.contains("shiftGeneratedAddresses")) {
        if (!allowed.contains("referencePointId") || object.value("shiftGeneratedAddresses") != QJsonValue(true))
            return std::nullopt;
        allowed.insert("shiftGeneratedAddresses");
    }
    if (object.size() != allowed.size()
        || object.value(QStringLiteral("schemaVersion"))
            != QJsonValue(QStringLiteral("1"))) return std::nullopt;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!allowed.contains(it.key())) return std::nullopt;
    const auto version = object.value(QStringLiteral("expectedRevisionRowVersion"));
    static const QRegularExpression versionPattern(QStringLiteral("^[1-9][0-9]*$"));
    if (!version.isString() || !versionPattern.match(version.toString()).hasMatch()
        || !object.value(QStringLiteral("iec104Inputs")).isArray())
        return std::nullopt;
    bool okay = false;
    project::DraftPointCreateRequest result;
    result.expectedRevisionRowVersion = version.toString().toULongLong(&okay);
    if (!okay || !result.expectedRevisionRowVersion
        || result.expectedRevisionRowVersion == std::numeric_limits<quint64>::max())
        return std::nullopt;
    if (update) {
        const auto pointVersion = object.value(QStringLiteral("expectedPointRowVersion"));
        if (!pointVersion.isString() || !versionPattern.match(pointVersion.toString()).hasMatch())
            return std::nullopt;
        result.expectedPointRowVersion = pointVersion.toString().toULongLong(&okay);
        if (!okay || !result.expectedPointRowVersion
            || result.expectedPointRowVersion == std::numeric_limits<quint64>::max())
            return std::nullopt;
    }
    if(object.contains("referencePointId")) {
        result.referencePointId=object.value("referencePointId").toString();
        result.shiftGeneratedAddresses=object.contains("shiftGeneratedAddresses");
        const auto refVersion=object.value("expectedReferenceRowVersion");
        if(!project::isForwardingIdentifier(result.referencePointId)||!refVersion.isString()||!versionPattern.match(refVersion.toString()).hasMatch())return std::nullopt;
        result.expectedReferenceRowVersion=refVersion.toString().toULongLong(&okay);
        if(!okay||!result.expectedReferenceRowVersion||result.expectedReferenceRowVersion==std::numeric_limits<quint64>::max())return std::nullopt;
    }
    auto &point = result.point;
    result.stateSemanticsProvided = object.contains(QStringLiteral("stateSemantics"));
    for (const auto &key : {QStringLiteral("projectId"),
                            QStringLiteral("revisionId"),
                            QStringLiteral("pointId"), QStringLiteral("type"),
                            QStringLiteral("name"), QStringLiteral("unit")})
        if (!object.value(key).isString()) return std::nullopt;
    point.projectId = object.value(QStringLiteral("projectId")).toString();
    point.revisionId = object.value(QStringLiteral("revisionId")).toString();
    point.pointId = object.value(QStringLiteral("pointId")).toString();
    point.name = object.value(QStringLiteral("name")).toString();
    point.unit = object.value(QStringLiteral("unit")).toString();
    if (!project::parseLogicalPointType(
            object.value(QStringLiteral("type")).toString(), &point.type)
        || (!update && point.type != project::LogicalPointType::SinglePoint
            && point.type != project::LogicalPointType::DoublePoint
            && point.type != project::LogicalPointType::Analog
            && !(paste && point.type == project::LogicalPointType::Counter)))
        return std::nullopt;
    const auto inputs = object.value(QStringLiteral("iec104Inputs")).toArray();
    const bool explicitlyUnbound=object.value("sourceKind")=="unbound";
    if (((object.value("inputProtocol")=="iec61850" || explicitlyUnbound) && (!inputs.isEmpty()
            || (point.type != project::LogicalPointType::SinglePoint
                && point.type != project::LogicalPointType::Analog)))
        || (!update && inputs.isEmpty() && object.value("inputProtocol")!="iec61850" && !explicitlyUnbound)
        || !project::decodeIec104InputBindings(
            QJsonDocument(inputs).toJson(QJsonDocument::Compact),
            &point.iec104Inputs)) return std::nullopt;
    const auto policy = object.value(QStringLiteral("historyPolicy"));
    if (policy.isObject()) {
        history::HistoryRecordPolicy parsed;
        if (!project::decodeHistoryRecordPolicy(
                QJsonDocument(policy.toObject()).toJson(QJsonDocument::Compact),
                &parsed)) return std::nullopt;
        point.historyPolicy = parsed;
    } else if (!policy.isNull()) {
        return std::nullopt;
    }
    if (result.stateSemanticsProvided) {
        const auto semantics = object.value(QStringLiteral("stateSemantics"));
        if (semantics.isObject()) {
            project::SinglePointStateSemantics parsed;
            if (!project::decodeSinglePointStateSemantics(
                    QJsonDocument(semantics.toObject()).toJson(QJsonDocument::Compact), &parsed))
                return std::nullopt;
            point.stateSemantics = parsed;
        } else if (!semantics.isNull()) return std::nullopt;
    }
    if (!project::validateLogicalPoint(point)) return std::nullopt;
    return result;
}

std::optional<project::DraftPointCreateRequest> parseDraftPointCreate(
    const transport::HttpRequest &request, qsizetype maximumBodyBytes, bool update)
{
    if (!request.query.isEmpty() || !contentTypeIsJson(request)
        || request.body.isEmpty() || request.body.size() > maximumBodyBytes)
        return std::nullopt;
    const auto document = QJsonDocument::fromJson(request.body);
    return document.isObject() ? parseDraftPointDefinition(document.object(),update) : std::nullopt;
}

std::optional<project::DraftPointPasteRequest> parseDraftPointPaste(const transport::HttpRequest &request)
{
    if (!request.query.isEmpty() || !contentTypeIsJson(request)
        || request.body.isEmpty() || request.body.size()>128*1024)
        return std::nullopt;
    const auto document=QJsonDocument::fromJson(request.body);
    if(!document.isObject())return std::nullopt;
    auto envelope=document.object();
    const auto rows=envelope.take("points").toArray();
    const bool insert=envelope.contains("referencePointId");
    if(rows.isEmpty()||rows.size()>100||envelope.size()!=(insert?7:4)
        ||!envelope.contains("schemaVersion")||!envelope.contains("projectId")||!envelope.contains("revisionId")
        ||!envelope.contains("expectedRevisionRowVersion")
        ||(insert&&(!envelope.contains("expectedReferenceRowVersion")||envelope.value("shiftGeneratedAddresses")!=QJsonValue(true))))
        return std::nullopt;
    const QSet<QString> fields{"pointId","name","type","unit","iec104Inputs","historyPolicy","stateSemantics"};
    project::DraftPointPasteRequest result;
    result.points.reserve(rows.size());
    for(const auto &value:rows){
        if(!value.isObject())return std::nullopt;
        const auto row=value.toObject();
        auto merged=envelope;
        for(auto it=row.begin();it!=row.end();++it){
            if(!fields.contains(it.key()))return std::nullopt;
            merged.insert(it.key(),it.value());
        }
        auto parsed=parseDraftPointDefinition(merged,false,true);
        if(!parsed||parsed->point.iec104Inputs.size()!=1)return std::nullopt;
        if(result.points.isEmpty()){
            result.projectId=parsed->point.projectId;
            result.revisionId=parsed->point.revisionId;
            result.referencePointId=parsed->referencePointId;
            result.expectedRevisionRowVersion=parsed->expectedRevisionRowVersion;
            result.expectedReferenceRowVersion=parsed->expectedReferenceRowVersion;
        }
        result.points.append(std::move(parsed->point));
    }
    return result;
}

std::optional<QPair<QString, QStringList>> parseDraftPointQuery(
    const transport::HttpRequest &request)
{
    if (!request.body.isEmpty() || request.query.size() > 420)
        return std::nullopt;
    const auto fields = QUrlQuery(request.query).queryItems(QUrl::FullyDecoded);
    if (fields.size() != 3) return std::nullopt;
    QString projectId;
    QString revisionId;
    QString pointId;
    for (const auto &field : fields) {
        if (field.first == QStringLiteral("projectId") && projectId.isEmpty())
            projectId = field.second;
        else if (field.first == QStringLiteral("revisionId")
                 && revisionId.isEmpty()) revisionId = field.second;
        else if (field.first == QStringLiteral("pointId")
                 && pointId.isEmpty()) pointId = field.second;
        else return std::nullopt;
    }
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(projectId).hasMatch()
        || !idPattern.match(revisionId).hasMatch()
        || !idPattern.match(pointId).hasMatch()) return std::nullopt;
    return QPair<QString, QStringList>{projectId, {revisionId, pointId}};
}

std::optional<project::DraftPointListRequest> parseDraftPointList(
    const transport::HttpRequest &request)
{
    if (!request.body.isEmpty() || request.query.size() > 2048) return std::nullopt;
    project::DraftPointListRequest result;
    QSet<QString> seen;
    static const QRegularExpression idPattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    const auto fields = QUrlQuery(request.query).queryItems(QUrl::FullyDecoded);
    for (const auto &field : fields) {
        if (seen.contains(field.first)) return std::nullopt;
        seen.insert(field.first);
        if (field.first == u"limit") {
            bool okay = false;
            result.limit = field.second.toInt(&okay);
            if (!okay || QString::number(result.limit) != field.second
                || result.limit < 1 || result.limit > 100) return std::nullopt;
        } else if (field.first == u"page") {
            if (field.second == u"last") {result.lastPage = true; result.pageNumber = 1;}
            else {
                bool okay = false;
                result.pageNumber = field.second.toInt(&okay);
                if (!okay || result.pageNumber < 1 || QString::number(result.pageNumber) != field.second)
                    return std::nullopt;
            }
        } else if (field.first == u"expectedRevisionRowVersion") {
            bool okay = false;
            result.expectedRevisionRowVersion = field.second.toULongLong(&okay);
            if (!okay || !result.expectedRevisionRowVersion
                || QString::number(result.expectedRevisionRowVersion) != field.second) return std::nullopt;
        } else if (field.first == u"kind") {
            if(field.second!=u"signal"&&field.second!=u"measurement"&&field.second!=u"other")return std::nullopt;
            result.pointKind=field.second;
        } else if (field.first == u"text") {
            for (const auto ch : field.second) if (ch.isNull() || ch.unicode() < 32) return std::nullopt;
            result.searchText = field.second.trimmed();
            if (result.searchText.isEmpty() || result.searchText.size() > 128) return std::nullopt;
        } else {
            if (!idPattern.match(field.second).hasMatch()) return std::nullopt;
            if (field.first == u"projectId") result.projectId = field.second;
            else if (field.first == u"revisionId") result.revisionId = field.second;
            else if (field.first == u"afterPointId") result.afterPointId = field.second;
            else if (field.first == u"channelId") result.channelId = field.second;
            else return std::nullopt;
        }
    }
    if (!idPattern.match(result.projectId).hasMatch()
        || !idPattern.match(result.revisionId).hasMatch()) return std::nullopt;
    if (result.pageNumber && !result.afterPointId.isEmpty()) return std::nullopt;
    if(!result.pointKind.isEmpty()&&!result.pageNumber)return std::nullopt;
    return result;
}

QJsonObject draftPointJson(const project::LogicalPoint &point)
{
    return QJsonObject{
        {QStringLiteral("pointId"), point.pointId},
        {QStringLiteral("type"), project::logicalPointTypeName(point.type)},
        {QStringLiteral("name"), point.name},
        {QStringLiteral("unit"), point.unit},
        {QStringLiteral("iec104Inputs"), QJsonDocument::fromJson(
            project::encodeIec104InputBindings(point.iec104Inputs)).array()},
        {QStringLiteral("historyPolicy"), point.historyPolicy
            ? QJsonValue(QJsonDocument::fromJson(
                project::encodeHistoryRecordPolicy(*point.historyPolicy)).object())
            : QJsonValue::Null},
        {QStringLiteral("stateSemantics"), point.stateSemantics
            ? QJsonValue(QJsonDocument::fromJson(
                project::encodeSinglePointStateSemantics(*point.stateSemantics)).object())
            : QJsonValue::Null},
        {QStringLiteral("rowVersion"), QString::number(point.rowVersion)}};
}

transport::HttpResponse draftPointResponse(
    const project::LogicalPoint &point, int status = 200)
{
    auto object = draftPointJson(point);
    object.insert(QStringLiteral("schemaVersion"), QStringLiteral("1"));
    object.insert(QStringLiteral("projectId"), point.projectId);
    object.insert(QStringLiteral("revisionId"), point.revisionId);
    auto response = transport::HttpResponse::json(object, status);
    disableCaching(&response);
    return response;
}

std::optional<project::PublicationTaskCreationRequest> parsePublicationTaskCreate(
    const transport::HttpRequest &request, qsizetype maximumBodyBytes)
{
    if (!request.query.isEmpty() || !contentTypeIsJson(request)
        || request.body.isEmpty() || request.body.size() > maximumBodyBytes)
        return std::nullopt;
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(request.body, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return std::nullopt;
    const QJsonObject object = document.object();
    static const QSet<QString> allowed{
        QStringLiteral("schemaVersion"), QStringLiteral("publicationId"),
        QStringLiteral("projectId"), QStringLiteral("revisionId"),
        QStringLiteral("nodeId"), QStringLiteral("sourceRowVersion"),
        QStringLiteral("artifactRowVersion"),
        QStringLiteral("expectedActualRevision")};
    if (object.size() != allowed.size()) return std::nullopt;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!allowed.contains(it.key())) return std::nullopt;
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    static const QRegularExpression versionPattern(
        QStringLiteral("^[1-9][0-9]*$"));
    if (object.value(QStringLiteral("schemaVersion"))
            != QJsonValue(QStringLiteral("1")))
        return std::nullopt;
    project::PublicationTaskCreationRequest result;
    const auto id = [&](QStringView key, QString *destination) {
        const QJsonValue value = object.value(key.toString());
        if (!value.isString() || !idPattern.match(value.toString()).hasMatch())
            return false;
        *destination = value.toString();
        return true;
    };
    if (!id(u"publicationId", &result.publicationId)
        || !id(u"projectId", &result.projectId)
        || !id(u"revisionId", &result.revisionId)
        || !id(u"nodeId", &result.nodeId)) return std::nullopt;
    const auto version = [&](QStringView key, quint64 *destination) {
        const QJsonValue value = object.value(key.toString());
        if (!value.isString()
            || !versionPattern.match(value.toString()).hasMatch())
            return false;
        bool okay = false;
        *destination = value.toString().toULongLong(&okay);
        return okay && *destination > 0;
    };
    if (!version(u"sourceRowVersion", &result.sourceRowVersion)
        || !version(u"artifactRowVersion", &result.artifactRowVersion))
        return std::nullopt;
    const QJsonValue baseline = object.value(QStringLiteral("expectedActualRevision"));
    if (!baseline.isNull()
        && (!baseline.isString()
            || !idPattern.match(baseline.toString()).hasMatch()))
        return std::nullopt;
    result.expectedActualRevision = baseline.toString();
    return result;
}

struct PublicationDispatchRequest
{
    QString projectId;
    QString publicationId;
    QString nodeId;
};

std::optional<PublicationDispatchRequest> parsePublicationDispatch(
    const transport::HttpRequest &request, qsizetype maximumBodyBytes)
{
    if (!request.query.isEmpty() || !contentTypeIsJson(request)
        || request.body.isEmpty() || request.body.size() > maximumBodyBytes)
        return std::nullopt;
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(request.body, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject())
        return std::nullopt;
    const QJsonObject object = document.object();
    static const QSet<QString> allowed{
        QStringLiteral("schemaVersion"), QStringLiteral("projectId"),
        QStringLiteral("publicationId"), QStringLiteral("nodeId")};
    if (object.size() != allowed.size()
        || object.value(QStringLiteral("schemaVersion"))
            != QJsonValue(QStringLiteral("1"))) return std::nullopt;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!allowed.contains(it.key())) return std::nullopt;
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    PublicationDispatchRequest result;
    const auto id = [&](QStringView key, QString *destination) {
        const QJsonValue value = object.value(key.toString());
        if (!value.isString() || !idPattern.match(value.toString()).hasMatch())
            return false;
        *destination = value.toString();
        return true;
    };
    if (!id(u"projectId", &result.projectId)
        || !id(u"publicationId", &result.publicationId)
        || !id(u"nodeId", &result.nodeId)) return std::nullopt;
    return result;
}

transport::HttpResponse publicationTaskResponse(
    const project::PublicationTask &task, int status = 200)
{
    auto response = transport::HttpResponse::json(QJsonObject{
        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
        {QStringLiteral("projectId"), task.projectId},
        {QStringLiteral("publicationId"), task.publicationId},
        {QStringLiteral("revisionId"), task.revisionId},
        {QStringLiteral("nodeId"), task.nodeId},
        {QStringLiteral("expectedActualRevision"),
         task.expectedActualRevision.isEmpty()
             ? QJsonValue(QJsonValue::Null)
             : QJsonValue(task.expectedActualRevision)},
        {QStringLiteral("status"),
         project::publicationTaskStatusName(task.status)},
        {QStringLiteral("rowVersion"), QString::number(task.rowVersion)},
        {QStringLiteral("sourceRowVersion"), QString::number(task.sourceRowVersion)},
        {QStringLiteral("artifactRowVersion"), QString::number(task.artifactRowVersion)},
        {QStringLiteral("createdAt"),
         task.createdAtUtc.toString(Qt::ISODateWithMs)},
        {QStringLiteral("updatedAt"),
         task.updatedAtUtc.toString(Qt::ISODateWithMs)},
    }, status);
    disableCaching(&response);
    return response;
}

} // namespace

ProjectHttpApi::ProjectHttpApi(
    identity::BoundedAuthenticationWorker &worker,
    AuthenticationHttpPolicy policy,
    project::BoundedPublicationPreparationWorker *publications,
    PublicationDispatchStarter dispatch,
    project::BoundedDraftArtifactWorker *draftArtifacts,
    PublicationDispatchStarter reconcile, PublicationNodeOnline nodeOnline)
    : m_worker(worker), m_policy(std::move(policy)), m_publications(publications),
      m_dispatch(std::move(dispatch)), m_reconcile(std::move(reconcile)), m_nodeOnline(std::move(nodeOnline)), m_draftArtifacts(draftArtifacts)
{
}

QFuture<transport::HttpResponse> ProjectHttpApi::listProjects(
    const transport::HttpRequest &request)
{
    const transport::HttpRequest context = responseContext(request);
    const auto query = parseProjectDirectoryQuery(request);
    if (!query) {
        return ready(publicError(context, 400,
                                 QStringLiteral("PROJECT_QUERY_INVALID"),
                                 QStringLiteral("工程目录参数无效")));
    }
    CookieResult session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        auto response = publicError(context, 401,
                                    QStringLiteral("AUTH_SESSION_INVALID"),
                                    QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    identity::ProjectDirectoryRequest list;
    list.rawToken = QString::fromLatin1(session.value);
    list.afterProjectId = query->afterProjectId;
    list.limit = query->limit;
    wipe(session.value);
    auto submission = m_worker.submit(std::move(list));
    if (!submission.accepted()) {
        return ready(unavailableResponse(
            context, submission.status
                         == identity::AuthenticationSubmitStatus::CapacityExceeded));
    }
    return submission.result.then(
        QtFuture::Launch::Sync,
        [context](identity::ProjectDirectoryResult result) {
            using Outcome = identity::ProjectDirectoryOutcome;
            switch (result.outcome) {
            case Outcome::Success: {
                if (result.projects.size() > 100)
                    return unavailableResponse(context, false);
                QJsonArray projects;
                for (const auto &project : result.projects)
                    projects.append(projectDirectoryJson(project));
                auto response = transport::HttpResponse::json(QJsonObject{
                    {QStringLiteral("schemaVersion"), QStringLiteral("1")},
                    {QStringLiteral("projects"), projects},
                    {QStringLiteral("nextAfterProjectId"),
                     result.nextAfterProjectId.isEmpty()
                         ? QJsonValue(QJsonValue::Null)
                         : QJsonValue(result.nextAfterProjectId)},
                });
                disableCaching(&response);
                return response;
            }
            case Outcome::InvalidRequest:
                return publicError(context, 400,
                                   QStringLiteral("PROJECT_QUERY_INVALID"),
                                   QStringLiteral("工程目录参数无效"));
            case Outcome::InvalidSession: {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return response;
            }
            case Outcome::Forbidden:
                return publicError(context, 403,
                                   QStringLiteral("PROJECT_ACCESS_DENIED"),
                                   QStringLiteral("无权读取工程目录"));
            case Outcome::ServiceUnavailable:
                return unavailableResponse(context, false);
            }
            return unavailableResponse(context, false);
        });
}

QFuture<transport::HttpResponse> ProjectHttpApi::projectRebuild(
    const transport::HttpRequest &request, const QString &directory, bool submit)
{
    using Rebuild = project::ProjectRebuildRequest;
    const auto context = responseContext(request);
    const auto badRequest = [&] {
        return ready(publicError(context, 400, "REBUILD_REQUEST_INVALID", QStringLiteral("工程重建参数无效")));
    };
    CookieResult session;
    QString projectId;
    QString operationId;
    std::optional<Rebuild> parsed;
    if (submit) {
        if (auto rejected = readMutationSession(request, m_policy, session))
            return ready(std::move(*rejected));
        if (request.query.isEmpty() && request.body.size() <= 2048) {
            parsed = Rebuild::parse(QJsonDocument::fromJson(request.body).object());
        }
        if (!parsed) {
            wipe(session.value);
            return badRequest();
        }
        projectId = parsed->projectId;
        operationId = parsed->operationId;
    } else {
        if (!request.body.isEmpty() || request.query.size() > 200) return badRequest();
        const QUrlQuery query(request.query);
        projectId = query.queryItemValue("projectId");
        operationId = query.queryItemValue("operationId");
        if (!Rebuild::isIdentifier(projectId)
            || (query.hasQueryItem("operationId") && !Rebuild::isIdentifier(operationId))
            || query.queryItems().size() != (operationId.isEmpty() ? 1 : 2)) return badRequest();
        session = cookie(request, kSessionCookieName);
        if (session.state != CookieState::Found || !canonicalToken(session.value)) {
            wipe(session.value);
            return ready(publicError(context, 401, "AUTH_SESSION_INVALID", QStringLiteral("登录会话无效或已过期")));
        }
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context, current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    return current.result.then(QtFuture::Launch::Sync,
        [context, directory, projectId, operationId, parsed](identity::CurrentSessionResult result) {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession)
                return publicError(context, 401, "AUTH_SESSION_INVALID", QStringLiteral("登录会话无效或已过期"));
            if (!result.succeeded()) return unavailableResponse(context, false);
            const auto now = QDateTime::currentDateTimeUtc();
            const auto &user = *result.success;
            identity::ResourceContext resource;
            resource.projectId = projectId;
            if (user.authorization.authzVersion == 0 || user.authorization.authzVersion != user.user.authzVersion
                || identity::SessionTokenService{}.evaluate(user.session, user.user, now) != identity::SessionState::Active
                || !identity::AuthorizationEvaluator{}.allows(user.user.userId, user.authorization.bindings,
                                                               u"deployment.manage", resource, now))
                return publicError(context, 403, "REBUILD_ACCESS_DENIED", QStringLiteral("无权重建该工程"));
            InstanceConfigurationStore store(directory);
            const auto state = store.read();
            if (state.isEmpty()) return unavailableResponse(context, false);
            if (state.value("business") != QStringLiteral("auxiliary")
                || state.value("settings").toObject().value("managedForwardConfig").toString().isEmpty())
                return publicError(context, 404, "REBUILD_UNAVAILABLE", QStringLiteral("当前部署不支持工程重建"));
            if (parsed) {
                auto operation = parsed->toJson();
                operation.insert("actorId", user.user.userId);
                operation.insert("sessionId", user.session.sessionId);
                operation.insert("authzVersion", QString::number(user.user.authzVersion));
                if (!store.queueProjectRebuild(operation))
                    return publicError(context, 409, "REBUILD_CONFLICT", QStringLiteral("已有工程重建请求，请查询原操作"));
            }
            const auto operation = store.projectRebuild();
            if (!operation) return unavailableResponse(context, false);
            auto status = operation->value("stage").toString();
            const bool found = operation->value("projectId") == projectId
                && (operationId.isEmpty() || operation->value("operationId") == operationId);
            if (!found && !operationId.isEmpty())
                return publicError(context, 404, "REBUILD_OPERATION_NOT_FOUND", QStringLiteral("未找到原重建操作"));
            if (!found) status = "idle";
            else if (status == u"database_cleared" || status == u"restarting") status = "rebuilding";
            auto response = transport::HttpResponse::json({{"schemaVersion","1"}, {"projectId",projectId},
                {"operationId",found ? operation->value("operationId") : QJsonValue(QJsonValue::Null)},
                {"status",status}, {"code",found ? operation->value("code") : QJsonValue(QString{})}}, parsed ? 202 : 200);
            disableCaching(&response);
            return response;
        });
}

QFuture<transport::HttpResponse> ProjectHttpApi::publicationTask(
    const transport::HttpRequest &request)
{
    const transport::HttpRequest context = responseContext(request);
    const auto query = parsePublicationTaskQuery(request);
    if (!query)
        return ready(publicError(context, 400,
            QStringLiteral("PUBLICATION_QUERY_INVALID"),
            QStringLiteral("发布任务查询参数无效")));
    CookieResult session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        auto response = publicError(context, 401,
            QStringLiteral("AUTH_SESSION_INVALID"),
            QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    auto retainedToken = std::shared_ptr<QByteArray>(new QByteArray(session.value), [](QByteArray *value) {
        wipe(*value); delete value;
    });
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *publications = m_publications;
    return current.result.then(QtFuture::Launch::Sync,
        [context, query = *query, publications, identities = &m_worker, retainedToken](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !result.evaluatedAtUtc.isValid()
                || result.evaluatedAtUtc.timeSpec() != Qt::UTC)
                return ready(unavailableResponse(context, false));
            const auto &session = *result.success;
            identity::ResourceContext resource;
            resource.projectId = query.first;
            if (session.authorization.authzVersion == 0
                || session.authorization.authzVersion != session.user.authzVersion
                || identity::SessionTokenService{}.evaluate(
                    session.session, session.user, result.evaluatedAtUtc)
                       != identity::SessionState::Active
                || !identity::AuthorizationEvaluator{}.allows(
                    session.user.userId, session.authorization.bindings,
                    QStringLiteral("project.publish"), resource,
                    result.evaluatedAtUtc))
                return ready(publicError(context, 403,
                    QStringLiteral("PUBLICATION_ACCESS_DENIED"),
                    QStringLiteral("无权读取该工程发布任务")));
            if (!publications)
                return ready(publicationReadUnavailable(context, QStringLiteral("PUBLICATION_WORKER_MISSING")));
            auto lookup = publications->submitFind(query.second, query.first);
            if (!lookup.accepted())
                return ready(publicationReadUnavailable(context,
                    lookup.status == project::PublicationPreparationSubmitStatus::CapacityExceeded
                        ? QStringLiteral("PUBLICATION_WORKER_CAPACITY") : QStringLiteral("PUBLICATION_WORKER_NOT_RUNNING")));
            return lookup.result.then(QtFuture::Launch::Sync,
                [context, projectId = query.first, identities, retainedToken](
                    persistence::DbResult<std::optional<project::PublicationTask>> stored) -> QFuture<transport::HttpResponse> {
                    auto refreshed = identities->submit(identity::CurrentSessionRequest{
                        QString::fromLatin1(*retainedToken), {}, false});
                    if (!refreshed.accepted()) return ready(unavailableResponse(context,
                        refreshed.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
                    return refreshed.result.then(QtFuture::Launch::Sync,
                        [context, projectId, stored = std::move(stored)](identity::CurrentSessionResult current) {
                    if (current.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                        auto response = publicError(context, 401, QStringLiteral("AUTH_SESSION_INVALID"),
                            QStringLiteral("登录会话无效或已过期"));
                        addClearedCookies(&response); return response;
                    }
                    const auto now = QDateTime::currentDateTimeUtc();
                    if (!current.succeeded() || !current.evaluatedAtUtc.isValid()
                        || current.evaluatedAtUtc.timeSpec() != Qt::UTC || current.evaluatedAtUtc > now
                        || current.evaluatedAtUtc.msecsTo(now) > 2000) return unavailableResponse(context, false);
                    const auto &session = *current.success;
                    identity::ResourceContext resource; resource.projectId = projectId;
                    if (session.authorization.authzVersion == 0
                        || session.authorization.authzVersion != session.user.authzVersion
                        || identity::SessionTokenService{}.evaluate(session.session, session.user, now) != identity::SessionState::Active
                        || !identity::AuthorizationEvaluator{}.allows(session.user.userId, session.authorization.bindings,
                            QStringLiteral("project.publish"), resource, now))
                        return publicError(context, 403, QStringLiteral("PUBLICATION_ACCESS_DENIED"),
                            QStringLiteral("无权读取该工程发布任务"));
                    if (!stored) {
                        if (stored.error().code == persistence::DbErrorCode::NotFound)
                            return publicError(context, 404,
                                QStringLiteral("PUBLICATION_TASK_NOT_FOUND"),
                                QStringLiteral("发布任务不存在"));
                        return publicationReadUnavailable(context, stored.error().diagnosticCode);
                    }
                    if (!stored.value() || stored.value()->projectId != projectId)
                        return publicError(context, 404,
                            QStringLiteral("PUBLICATION_TASK_NOT_FOUND"),
                            QStringLiteral("发布任务不存在"));
                    const auto &task = *stored.value();
                    if (!project::validatePublicationTask(task))
                        return publicationReadUnavailable(context, QStringLiteral("PUBLICATION_TASK_INVALID"));
                    return publicationTaskResponse(task);
                    });
                }).unwrap();
        }).unwrap();
}

QFuture<transport::HttpResponse> ProjectHttpApi::createDraftRevision(
    const transport::HttpRequest &request)
{
    const auto context = responseContext(request);
    CookieResult session;
    if (auto rejection = readMutationSession(request, m_policy, session))
        return ready(std::move(*rejection));
    const auto parsed = parseDraftCreate(request, m_policy.maximumLoginBodyBytes);
    if (!parsed) {
        wipe(session.value);
        return ready(publicError(context, 400,
            QStringLiteral("DRAFT_CREATE_INVALID"),
            QStringLiteral("草稿创建参数无效")));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, requestData = *parsed, drafts](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !drafts)
                return ready(unavailableResponse(context, false));
            auto created = drafts->submitCreateDraft(requestData, std::move(result));
            if (!created.accepted())
                return ready(unavailableResponse(context,
                    created.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
            return created.result.then(QtFuture::Launch::Sync,
                [context, requestData](
                    persistence::DbResult<project::ProjectRevision> stored) {
                    if (!stored) {
                        switch (stored.error().code) {
                        case persistence::DbErrorCode::PermissionDenied:
                            return publicError(context, 403,
                                QStringLiteral("DRAFT_ACCESS_DENIED"),
                                QStringLiteral("无权创建该工程草稿"));
                        case persistence::DbErrorCode::NotFound:
                            return publicError(context, 404,
                                QStringLiteral("PROJECT_NOT_FOUND"),
                                QStringLiteral("工程不存在"));
                        case persistence::DbErrorCode::Conflict:
                            return publicError(context, 409,
                                QStringLiteral("DRAFT_BASELINE_CONFLICT"),
                                QStringLiteral("工程版本、基线或修订 ID 已变化"));
                        case persistence::DbErrorCode::InvalidData:
                            return publicError(context, 400,
                                QStringLiteral("DRAFT_CREATE_INVALID"),
                                QStringLiteral("草稿创建参数无效"));
                        case persistence::DbErrorCode::CommitResultUnknown:
                            return publicError(context, 503,
                                QStringLiteral("DRAFT_CREATE_RESULT_UNKNOWN"),
                                QStringLiteral("创建结果未知，请按修订 ID 查询"), true);
                        default:
                            return unavailableResponse(context, false);
                        }
                    }
                    const auto &draft = stored.value();
                    if (draft.projectId != requestData.projectId
                        || draft.revisionId != requestData.revisionId
                        || draft.basedOnRevisionId
                            != requestData.expectedActiveRevisionId
                        || draft.status != project::ProjectRevisionStatus::Draft
                        || !draft.rowVersion || !draft.revisionNumber)
                        return unavailableResponse(context, false);
                    return draftRevisionResponse(draft, 201);
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> ProjectHttpApi::draftRevision(
    const transport::HttpRequest &request)
{
    return draftRevisionWithAccess(request, false);
}

QFuture<transport::HttpResponse> ProjectHttpApi::draftRevisionList(
    const transport::HttpRequest &request)
{
    const auto context = responseContext(request);
    const auto query = parseDraftRevisionList(request);
    if (!query) return ready(publicError(context, 400,
        QStringLiteral("DRAFT_LIST_QUERY_INVALID"), QStringLiteral("草稿列表查询参数无效")));
    auto session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        auto response = publicError(context, 401, QStringLiteral("AUTH_SESSION_INVALID"),
            QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted()) return ready(unavailableResponse(context,
        current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, query = *query, drafts](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401, QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded()) return ready(unavailableResponse(context, false));
            if (!drafts) return ready(draftListUnavailable(context, QStringLiteral("DRAFT_WORKER_MISSING")));
            auto listed = drafts->submitListDrafts(query, std::move(result));
            if (!listed.accepted()) return ready(draftListUnavailable(context,
                listed.status == project::DraftArtifactSubmitStatus::CapacityExceeded
                    ? QStringLiteral("DRAFT_WORKER_CAPACITY") : QStringLiteral("DRAFT_WORKER_NOT_RUNNING")));
            return listed.result.then(QtFuture::Launch::Sync,
                [context, query](persistence::DbResult<project::DraftRevisionPage> stored) {
                    if (!stored) {
                        switch (stored.error().code) {
                        case persistence::DbErrorCode::PermissionDenied:
                            return publicError(context, 403, QStringLiteral("DRAFT_ACCESS_DENIED"),
                                QStringLiteral("无权读取该工程草稿"));
                        case persistence::DbErrorCode::NotFound:
                            return publicError(context, 404, QStringLiteral("PROJECT_NOT_FOUND"),
                                QStringLiteral("工程不存在"));
                        case persistence::DbErrorCode::Conflict:
                            return publicError(context, 409, QStringLiteral("DRAFT_PROJECT_NOT_EDITABLE"),
                                QStringLiteral("工程不可编辑或生效基线已变化"));
                        default: return draftListUnavailable(context, stored.error().diagnosticCode);
                        }
                    }
                    const auto &page = stored.value();
                    static const QRegularExpression idPattern(
                        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
                    if (page.projectId != query.projectId || !page.projectRowVersion
                        || (!page.activeRevisionId.isEmpty()
                            && !idPattern.match(page.activeRevisionId).hasMatch())
                        || page.drafts.size() > query.limit
                        || (page.nextBeforeRevisionNumber
                            && (page.drafts.size() != query.limit
                                || page.drafts.last().revisionNumber != page.nextBeforeRevisionNumber)))
                        return draftListUnavailable(context, QStringLiteral("DRAFT_LIST_PAGE_INVALID"));
                    QJsonArray items;
                    quint64 previous = query.beforeRevisionNumber;
                    for (const auto &draft : page.drafts) {
                        if (draft.projectId != query.projectId
                            || draft.basedOnRevisionId != page.activeRevisionId
                            || !idPattern.match(draft.revisionId).hasMatch()
                            || draft.revisionId == draft.basedOnRevisionId
                            || !draft.revisionNumber || !draft.rowVersion
                            || (previous && draft.revisionNumber >= previous)
                            || draft.changeNote.size() > 500 || !draft.updatedAtUtc.isValid()
                            || draft.updatedAtUtc.timeSpec() != Qt::UTC)
                            return draftListUnavailable(context, QStringLiteral("DRAFT_LIST_ITEM_INVALID"));
                        previous = draft.revisionNumber;
                        items.append(QJsonObject{
                            {QStringLiteral("schemaVersion"), QStringLiteral("1")},
                            {QStringLiteral("projectId"), draft.projectId},
                            {QStringLiteral("revisionId"), draft.revisionId},
                            {QStringLiteral("basedOnRevisionId"), draft.basedOnRevisionId.isEmpty()
                                ? QJsonValue(QJsonValue::Null) : QJsonValue(draft.basedOnRevisionId)},
                            {QStringLiteral("revisionNumber"), QString::number(draft.revisionNumber)},
                            {QStringLiteral("rowVersion"), QString::number(draft.rowVersion)},
                            {QStringLiteral("status"), QStringLiteral("draft")},
                            {QStringLiteral("changeNote"), draft.changeNote},
                            {QStringLiteral("updatedAtUtc"), draft.updatedAtUtc.toString(Qt::ISODateWithMs)}});
                    }
                    auto response = transport::HttpResponse::json(QJsonObject{
                        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
                        {QStringLiteral("projectId"), page.projectId},
                        {QStringLiteral("activeRevisionId"), page.activeRevisionId.isEmpty()
                            ? QJsonValue(QJsonValue::Null) : QJsonValue(page.activeRevisionId)},
                        {QStringLiteral("projectRowVersion"), QString::number(page.projectRowVersion)},
                        {QStringLiteral("drafts"), items},
                        {QStringLiteral("nextBeforeRevisionNumber"), page.nextBeforeRevisionNumber
                            ? QJsonValue(QString::number(page.nextBeforeRevisionNumber)) : QJsonValue(QJsonValue::Null)}});
                    disableCaching(&response);
                    return response;
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> ProjectHttpApi::draftChannelRevision(
    const transport::HttpRequest &request)
{
    return draftRevisionWithAccess(request, true);
}

QFuture<transport::HttpResponse> ProjectHttpApi::draftPointRevision(
    const transport::HttpRequest &request)
{
    return draftRevisionWithAccess(request, false, true);
}

QFuture<transport::HttpResponse> ProjectHttpApi::draftRevisionWithAccess(
    const transport::HttpRequest &request, bool channelAccess, bool pointAccess)
{
    const auto context = responseContext(request);
    const auto query = parseDraftRevisionQuery(request);
    if (!query)
        return ready(publicError(context, 400,
            QStringLiteral("DRAFT_QUERY_INVALID"),
            QStringLiteral("草稿修订查询参数无效")));
    CookieResult session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        auto response = publicError(context, 401,
            QStringLiteral("AUTH_SESSION_INVALID"),
            QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, query = *query, drafts, channelAccess, pointAccess]
            (identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !drafts)
                return ready(unavailableResponse(context, false));
            auto found = drafts->submitFindDraft(
                query.first, query.second, std::move(result),
                pointAccess ? project::DraftReadScope::PointEdit
                    : channelAccess ? project::DraftReadScope::ChannelEdit
                        : project::DraftReadScope::ProjectEdit);
            if (!found.accepted())
                return ready(unavailableResponse(context,
                    found.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
            return found.result.then(QtFuture::Launch::Sync,
                [context](persistence::DbResult<
                    std::optional<project::ProjectRevision>> stored) {
                    if (!stored) {
                        if (stored.error().code == persistence::DbErrorCode::PermissionDenied)
                            return publicError(context, 403,
                                QStringLiteral("DRAFT_ACCESS_DENIED"),
                                QStringLiteral("无权读取该工程草稿"));
                        return unavailableResponse(context, false);
                    }
                    if (!stored.value())
                        return publicError(context, 404,
                            QStringLiteral("DRAFT_REVISION_NOT_FOUND"),
                            QStringLiteral("草稿修订不存在"));
                    const auto &draft = *stored.value();
                    if (!draft.rowVersion || !draft.revisionNumber)
                        return unavailableResponse(context, false);
                    return draftRevisionResponse(draft);
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> ProjectHttpApi::createDraftChannel(
    const transport::HttpRequest &request)
{
    return saveDraftChannel(request, false);
}

QFuture<transport::HttpResponse> ProjectHttpApi::updateDraftChannel(
    const transport::HttpRequest &request)
{
    return saveDraftChannel(request, true);
}

QFuture<transport::HttpResponse> ProjectHttpApi::saveDraftChannel(
    const transport::HttpRequest &request, bool update)
{
    const auto context = responseContext(request);
    CookieResult session;
    if (auto rejection = readMutationSession(request, m_policy, session))
        return ready(std::move(*rejection));
    const auto parsed = parseDraftChannelCreate(request,
                                                m_policy.maximumLoginBodyBytes, update);
    if (!parsed) {
        wipe(session.value);
        return ready(publicError(context, 400,
            QStringLiteral("DRAFT_CHANNEL_INVALID"),
            QStringLiteral("草稿通道参数无效")));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, requestData = *parsed, drafts, update](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !drafts)
                return ready(unavailableResponse(context, false));
            auto created = drafts->submitCreateChannel(requestData, std::move(result), update);
            if (!created.accepted())
                return ready(unavailableResponse(context,
                    created.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
            return created.result.then(QtFuture::Launch::Sync,
                [context, requestData, update](persistence::DbResult<project::Channel> stored) {
                    if (!stored) {
                        switch (stored.error().code) {
                        case persistence::DbErrorCode::PermissionDenied:
                            return publicError(context, 403,
                                QStringLiteral("DRAFT_CHANNEL_ACCESS_DENIED"),
                                QStringLiteral("无权编辑该工程通道"));
                        case persistence::DbErrorCode::NotFound:
                            return publicError(context, 404,
                                QStringLiteral("DRAFT_REVISION_NOT_FOUND"),
                                QStringLiteral("草稿修订不存在"));
                        case persistence::DbErrorCode::Conflict:
                            return publicError(context, 409,
                                QStringLiteral("DRAFT_CHANNEL_CONFLICT"),
                                QStringLiteral("草稿版本、通道版本或通道 ID 已变化"));
                        case persistence::DbErrorCode::InvalidData:
                            return publicError(context, 400,
                                QStringLiteral("DRAFT_CHANNEL_INVALID"),
                                QStringLiteral("草稿通道参数无效"));
                        case persistence::DbErrorCode::CommitResultUnknown:
                            return publicError(context, 503,
                                QStringLiteral("DRAFT_CHANNEL_RESULT_UNKNOWN"),
                                QStringLiteral("保存结果未知，请重新读取通道核验"), true);
                        default:
                            return unavailableResponse(context, false);
                        }
                    }
                    const auto &channel = stored.value();
                    if (channel.projectId != requestData.channel.projectId
                        || channel.revisionId != requestData.channel.revisionId
                        || channel.channelId != requestData.channel.channelId
                        || (channel.protocolId=="iec104" && !channel.iec104Client) || !channel.rowVersion)
                        return unavailableResponse(context, false);
                    return draftChannelResponse(channel, update ? 200 : 201);
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> ProjectHttpApi::deleteDraftChannel(
    const transport::HttpRequest &request)
{
    const auto context = responseContext(request);
    CookieResult session;
    if (auto rejection = readMutationSession(request, m_policy, session))
        return ready(std::move(*rejection));
    const auto parsed = parseDraftChannelDelete(request, m_policy.maximumLoginBodyBytes);
    if (!parsed) {
        wipe(session.value);
        return ready(publicError(context, 400,
            QStringLiteral("DRAFT_CHANNEL_INVALID"),
            QStringLiteral("草稿通道删除参数无效")));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, requestData = *parsed, drafts](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !drafts)
                return ready(unavailableResponse(context, false));
            auto deleted = drafts->submitDeleteChannel(requestData, std::move(result));
            if (!deleted.accepted())
                return ready(unavailableResponse(context,
                    deleted.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
            return deleted.result.then(QtFuture::Launch::Sync,
                [context, requestData](persistence::DbResult<quint64> stored) {
                    if (!stored) {
                        switch (stored.error().code) {
                        case persistence::DbErrorCode::PermissionDenied:
                            return publicError(context, 403,
                                QStringLiteral("DRAFT_CHANNEL_ACCESS_DENIED"),
                                QStringLiteral("无权编辑该工程通道"));
                        case persistence::DbErrorCode::NotFound:
                            return publicError(context, 404,
                                QStringLiteral("DRAFT_CHANNEL_NOT_FOUND"),
                                QStringLiteral("草稿修订或通道不存在"));
                        case persistence::DbErrorCode::Conflict:
                            if (stored.error().diagnosticCode == u"CHANNEL_REFERENCED")
                                return publicError(context, 409,
                                    QStringLiteral("DRAFT_CHANNEL_REFERENCED"),
                                    QStringLiteral("通道仍被逻辑点引用，请先移除输入绑定（含禁用绑定）"));
                            return publicError(context, 409,
                                QStringLiteral("DRAFT_CHANNEL_CONFLICT"),
                                QStringLiteral("草稿或通道版本已变化，请重新读取后确认删除"));
                        case persistence::DbErrorCode::InvalidData:
                            return publicError(context, 400,
                                QStringLiteral("DRAFT_CHANNEL_INVALID"),
                                QStringLiteral("草稿通道删除参数无效"));
                        case persistence::DbErrorCode::CommitResultUnknown:
                            return publicError(context, 503,
                                QStringLiteral("DRAFT_CHANNEL_RESULT_UNKNOWN"),
                                QStringLiteral("删除结果未知，请重新读取草稿和通道核验"), true);
                        default:
                            return unavailableResponse(context, false);
                        }
                    }
                    if (stored.value() != requestData.expectedRevisionRowVersion + 1)
                        return unavailableResponse(context, false);
                    auto response = transport::HttpResponse::json(QJsonObject{
                        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
                        {QStringLiteral("projectId"), requestData.projectId},
                        {QStringLiteral("revisionId"), requestData.revisionId},
                        {QStringLiteral("channelId"), requestData.channelId},
                        {QStringLiteral("deleted"), true},
                        {QStringLiteral("revisionRowVersion"), QString::number(stored.value())}});
                    disableCaching(&response);
                    return response;
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> ProjectHttpApi::deleteDraftPoint(
    const transport::HttpRequest &request)
{
    const auto context = responseContext(request);
    CookieResult session;
    if (auto rejection = readMutationSession(request, m_policy, session))
        return ready(std::move(*rejection));
    const auto parsed = parseDraftPointDelete(request, m_policy.maximumLoginBodyBytes);
    if (!parsed) {
        wipe(session.value);
        return ready(publicError(context, 400,
            QStringLiteral("DRAFT_POINT_INVALID"),
            QStringLiteral("草稿点位删除参数无效")));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, requestData = *parsed, drafts](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !drafts)
                return ready(unavailableResponse(context, false));
            auto deleted = drafts->submitDeletePoint(requestData, std::move(result));
            if (!deleted.accepted())
                return ready(unavailableResponse(context,
                    deleted.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
            return deleted.result.then(QtFuture::Launch::Sync,
                [context, requestData](persistence::DbResult<quint64> stored) {
                    if (!stored) {
                        switch (stored.error().code) {
                        case persistence::DbErrorCode::PermissionDenied:
                            return publicError(context, 403,
                                QStringLiteral("DRAFT_POINT_ACCESS_DENIED"),
                                QStringLiteral("无权编辑该工程点位"));
                        case persistence::DbErrorCode::NotFound:
                            return publicError(context, 404,
                                QStringLiteral("DRAFT_POINT_NOT_FOUND"),
                                QStringLiteral("草稿修订或点位不存在"));
                        case persistence::DbErrorCode::Conflict:
                            if (stored.error().diagnosticCode == u"POINT_REFERENCED")
                                return publicError(context, 409,
                                    QStringLiteral("DRAFT_POINT_REFERENCED"),
                                    stored.error().userMessage);
                            return publicError(context, 409,
                                QStringLiteral("DRAFT_POINT_CONFLICT"),
                                QStringLiteral("草稿或点位版本已变化，请重新读取后确认删除"));
                        case persistence::DbErrorCode::InvalidData:
                            return publicError(context, 400,
                                QStringLiteral("DRAFT_POINT_INVALID"),
                                QStringLiteral("草稿点位删除参数无效"));
                        case persistence::DbErrorCode::CommitResultUnknown:
                            return publicError(context, 503,
                                QStringLiteral("DRAFT_POINT_RESULT_UNKNOWN"),
                                QStringLiteral("删除结果未知，请重新读取草稿和点位核验"), true);
                        default:
                            return unavailableResponse(context, false);
                        }
                    }
                    if (stored.value() != requestData.expectedRevisionRowVersion + 1)
                        return unavailableResponse(context, false);
                    auto response = transport::HttpResponse::json(QJsonObject{
                        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
                        {QStringLiteral("projectId"), requestData.projectId},
                        {QStringLiteral("revisionId"), requestData.revisionId},
                        {QStringLiteral("pointId"), requestData.pointId},
                        {QStringLiteral("deleted"), true},
                        {QStringLiteral("revisionRowVersion"), QString::number(stored.value())}});
                    disableCaching(&response);
                    return response;
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> ProjectHttpApi::draftChannelList(
    const transport::HttpRequest &request)
{
    const auto context = responseContext(request);
    const auto query = parseDraftChannelList(request);
    if (!query) return ready(publicError(context, 400,
        QStringLiteral("DRAFT_CHANNEL_QUERY_INVALID"), QStringLiteral("通道列表查询参数无效")));
    auto session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        auto response = publicError(context, 401, QStringLiteral("AUTH_SESSION_INVALID"),
            QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted()) return ready(unavailableResponse(context,
        current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, query = *query, drafts](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401, QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !drafts) return ready(unavailableResponse(context, false));
            auto listed = drafts->submitListChannels(query, std::move(result));
            if (!listed.accepted()) return ready(unavailableResponse(context,
                listed.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
            return listed.result.then(QtFuture::Launch::Sync,
                [context, query](persistence::DbResult<project::DraftChannelPage> stored) {
                    if (!stored) {
                        const auto code = stored.error().code;
                        if (code == persistence::DbErrorCode::PermissionDenied)
                            return publicError(context, 403, QStringLiteral("DRAFT_CHANNEL_ACCESS_DENIED"),
                                QStringLiteral("无权读取该工程通道"));
                        if (code == persistence::DbErrorCode::NotFound)
                            return publicError(context, 404, QStringLiteral("DRAFT_REVISION_NOT_FOUND"),
                                QStringLiteral("草稿修订不存在"));
                        if (code == persistence::DbErrorCode::Conflict)
                            return publicError(context, 409, QStringLiteral("DRAFT_CHANNEL_CONFLICT"),
                                QStringLiteral("草稿版本已变化，请重新加载"));
                        return unavailableResponse(context, false);
                    }
                    if (!stored.value().revisionRowVersion
                        || stored.value().channels.size() > query.limit)
                        return unavailableResponse(context, false);
                    QJsonArray channels;
                    for (const auto &channel : stored.value().channels) {
                        if (channel.projectId != query.projectId || channel.revisionId != query.revisionId
                            || !project::validateChannel(channel))
                            return unavailableResponse(context, false);
                        QJsonValue settings = QJsonValue::Null;
                        if (channel.iec104Client) settings = QJsonDocument::fromJson(
                            project::encodeIec104ClientSettings(*channel.iec104Client)).object();
                        channels.append(QJsonObject{
                            {QStringLiteral("channelId"), channel.channelId},
                            {QStringLiteral("nodeId"), channel.nodeId},
                            {QStringLiteral("role"), project::channelRoleName(channel.role)},
                            {QStringLiteral("protocolId"), channel.protocolId},
                            {QStringLiteral("enabled"), channel.enabled},
                            {QStringLiteral("rowVersion"), QString::number(channel.rowVersion)},
                            {QStringLiteral("iec104Client"), settings}});
                    }
                    auto response = transport::HttpResponse::json(QJsonObject{
                        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
                        {QStringLiteral("projectId"), query.projectId},
                        {QStringLiteral("revisionId"), query.revisionId},
                        {QStringLiteral("revisionRowVersion"), QString::number(stored.value().revisionRowVersion)},
                        {QStringLiteral("channels"), channels},
                        {QStringLiteral("nextAfterChannelId"), stored.value().nextAfterChannelId.isEmpty()
                            ? QJsonValue(QJsonValue::Null) : QJsonValue(stored.value().nextAfterChannelId)}});
                    disableCaching(&response);
                    return response;
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> ProjectHttpApi::draftChannel(
    const transport::HttpRequest &request)
{
    const auto context = responseContext(request);
    const auto query = parseDraftChannelQuery(request);
    if (!query)
        return ready(publicError(context, 400,
            QStringLiteral("DRAFT_CHANNEL_QUERY_INVALID"),
            QStringLiteral("草稿通道查询参数无效")));
    CookieResult session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        auto response = publicError(context, 401,
            QStringLiteral("AUTH_SESSION_INVALID"),
            QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, query = *query, drafts](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !drafts)
                return ready(unavailableResponse(context, false));
            auto found = drafts->submitFindChannel(query.first,
                query.second.at(0), query.second.at(1), std::move(result));
            if (!found.accepted())
                return ready(unavailableResponse(context,
                    found.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
            return found.result.then(QtFuture::Launch::Sync,
                [context](persistence::DbResult<std::optional<project::Channel>> stored) {
                    if (!stored) {
                        if (stored.error().code == persistence::DbErrorCode::PermissionDenied)
                            return publicError(context, 403,
                                QStringLiteral("DRAFT_CHANNEL_ACCESS_DENIED"),
                                QStringLiteral("无权读取该工程通道"));
                        return unavailableResponse(context, false);
                    }
                    if (!stored.value())
                        return publicError(context, 404,
                            QStringLiteral("DRAFT_CHANNEL_NOT_FOUND"),
                            QStringLiteral("草稿通道不存在"));
                    const auto &channel = *stored.value();
                    if ((channel.protocolId==u"iec104" && !channel.iec104Client)
                        || (channel.protocolId!=u"iec104" && channel.protocolId!=u"iec61850"))
                        return publicError(context, 409,
                            QStringLiteral("DRAFT_CHANNEL_UNSUPPORTED"),
                            QStringLiteral("该通道协议暂不支持在此入口读取"));
                    return draftChannelResponse(channel);
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> ProjectHttpApi::createDraftPoint(
    const transport::HttpRequest &request)
{
    return saveDraftPoint(request, false);
}

QFuture<transport::HttpResponse> ProjectHttpApi::updateDraftPoint(
    const transport::HttpRequest &request)
{
    return saveDraftPoint(request, true);
}

QFuture<transport::HttpResponse> ProjectHttpApi::saveDraftPoint(
    const transport::HttpRequest &request, bool update)
{
    const auto context = responseContext(request);
    CookieResult session;
    if (auto rejection = readMutationSession(request, m_policy, session))
        return ready(std::move(*rejection));
    const auto parsed = parseDraftPointCreate(request,
                                              m_policy.maximumLoginBodyBytes, update);
    if (!parsed) {
        wipe(session.value);
        return ready(publicError(context, 400,
            QStringLiteral("DRAFT_POINT_INVALID"),
            QStringLiteral("草稿逻辑点参数无效")));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, requestData = *parsed, drafts, update](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !drafts)
                return ready(unavailableResponse(context, false));
            auto created = drafts->submitCreatePoint(requestData, std::move(result), update);
            if (!created.accepted())
                return ready(unavailableResponse(context,
                    created.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
            return created.result.then(QtFuture::Launch::Sync,
                [context, requestData, update](persistence::DbResult<project::LogicalPoint> stored) {
                    if (!stored) {
                        switch (stored.error().code) {
                        case persistence::DbErrorCode::PermissionDenied:
                            return publicError(context, 403,
                                QStringLiteral("DRAFT_POINT_ACCESS_DENIED"),
                                QStringLiteral("无权编辑该工程点位"));
                        case persistence::DbErrorCode::NotFound:
                            return publicError(context, 404,
                                update ? QStringLiteral("DRAFT_POINT_NOT_FOUND")
                                       : QStringLiteral("DRAFT_REVISION_NOT_FOUND"),
                                update ? QStringLiteral("草稿点位不存在")
                                       : QStringLiteral("草稿修订不存在"));
                        case persistence::DbErrorCode::Conflict:
                            if (stored.error().diagnosticCode == u"POINT_SHIFT_UNSAFE")
                                return publicError(context, 409, QStringLiteral("DRAFT_POINT_SHIFT_UNSAFE"), stored.error().userMessage);
                            return publicError(context, 409,
                                QStringLiteral("DRAFT_POINT_CONFLICT"),
                                QStringLiteral("草稿版本或点位版本已变化，请重新加载"));
                        case persistence::DbErrorCode::InvalidData:
                            return publicError(context, 400,
                                QStringLiteral("DRAFT_POINT_INVALID"),
                                QStringLiteral("草稿逻辑点参数或通道绑定无效"));
                        case persistence::DbErrorCode::CommitResultUnknown:
                            return publicError(context, 503,
                                QStringLiteral("DRAFT_POINT_RESULT_UNKNOWN"),
                                QStringLiteral("写入结果未知，请按点位 ID 核验"), true);
                        default:
                            return unavailableResponse(context, false);
                        }
                    }
                    const auto &point = stored.value();
                    if (point.projectId != requestData.point.projectId
                        || point.revisionId != requestData.point.revisionId
                        || point.pointId != requestData.point.pointId
                        || !project::validateLogicalPoint(point))
                        return unavailableResponse(context, false);
                    return draftPointResponse(point, update ? 200 : 201);
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> ProjectHttpApi::pasteDraftPoints(const transport::HttpRequest &request)
{
    const auto context=responseContext(request);
    CookieResult session;
    if(auto rejection=readMutationSession(request,m_policy,session))return ready(std::move(*rejection));
    auto parsed=parseDraftPointPaste(request);
    if(!parsed){
        wipe(session.value);
        return ready(publicError(context,400,"DRAFT_POINT_PASTE_INVALID","粘贴点位参数无效，最多 100 个点"));
    }
    auto current=m_worker.submit(identity::CurrentSessionRequest{QString::fromLatin1(session.value),{},false});
    wipe(session.value);
    if(!current.accepted())return ready(unavailableResponse(context,
        current.status==identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts=m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context,requestData=std::move(*parsed),drafts](identity::CurrentSessionResult result) mutable -> QFuture<transport::HttpResponse>{
            if(result.outcome==identity::CurrentSessionOutcome::InvalidSession){
                auto response=publicError(context,401,"AUTH_SESSION_INVALID","登录会话无效或已过期");
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if(!result.succeeded()||!drafts)return ready(unavailableResponse(context,false));
            QJsonArray ids;
            for(const auto &point:requestData.points)ids.append(point.pointId);
            auto receipt=QJsonObject{{"schemaVersion","1"},{"projectId",requestData.projectId},
                {"revisionId",requestData.revisionId},{"pointIds",ids}};
            const auto expected=requestData.expectedRevisionRowVersion;
            auto saved=drafts->submitPastePoints(std::move(requestData),std::move(result));
            if(!saved.accepted())return ready(unavailableResponse(context,
                saved.status==project::DraftArtifactSubmitStatus::CapacityExceeded));
            return saved.result.then(QtFuture::Launch::Sync,
                [context,receipt=std::move(receipt),expected](persistence::DbResult<quint64> stored) mutable {
                    if(!stored){
                        switch(stored.error().code){
                        case persistence::DbErrorCode::PermissionDenied:
                            return publicError(context,403,"DRAFT_POINT_ACCESS_DENIED","无权编辑该工程点位");
                        case persistence::DbErrorCode::NotFound:
                            return publicError(context,404,"DRAFT_REVISION_NOT_FOUND","草稿修订不存在");
                        case persistence::DbErrorCode::Conflict:
                            if(stored.error().diagnosticCode==u"POINT_SHIFT_UNSAFE")
                                return publicError(context,409,"DRAFT_POINT_SHIFT_UNSAFE",stored.error().userMessage);
                            return publicError(context,409,"DRAFT_POINT_CONFLICT","草稿、参考点或采集地址已变化，请重新预览");
                        case persistence::DbErrorCode::InvalidData:
                            return publicError(context,400,"DRAFT_POINT_PASTE_INVALID","粘贴点位参数或通道绑定无效");
                        case persistence::DbErrorCode::CommitResultUnknown:
                            return publicError(context,503,"DRAFT_POINT_RESULT_UNKNOWN","写入结果未知，请按原点位 ID 核验",true);
                        default:
                            return unavailableResponse(context,false);
                        }
                    }
                    if(stored.value()!=expected+1)
                        return publicError(context,503,"DRAFT_POINT_RESULT_UNKNOWN","写入版本无法确认，请按原点位 ID 核验",true);
                    receipt.insert("revisionRowVersion",QString::number(stored.value()));
                    auto response=transport::HttpResponse::json(receipt,201);
                    disableCaching(&response);
                    return response;
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> ProjectHttpApi::draftPointList(
    const transport::HttpRequest &request)
{
    const auto context = responseContext(request);
    const auto query = parseDraftPointList(request);
    if (!query) return ready(publicError(context, 400,
        QStringLiteral("DRAFT_POINT_QUERY_INVALID"), QStringLiteral("点位列表查询参数无效")));
    auto session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        auto response = publicError(context, 401, QStringLiteral("AUTH_SESSION_INVALID"),
            QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted()) return ready(unavailableResponse(context,
        current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, query = *query, drafts](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401, QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !drafts) return ready(unavailableResponse(context, false));
            auto listed = drafts->submitListPoints(query, std::move(result));
            if (!listed.accepted()) return ready(unavailableResponse(context,
                listed.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
            return listed.result.then(QtFuture::Launch::Sync,
                [context, query](persistence::DbResult<project::DraftPointPage> stored) {
                    if (!stored) {
                        const auto code = stored.error().code;
                        if (code == persistence::DbErrorCode::PermissionDenied)
                            return publicError(context, 403, QStringLiteral("DRAFT_POINT_ACCESS_DENIED"),
                                QStringLiteral("无权读取该工程点位"));
                        if (code == persistence::DbErrorCode::NotFound)
                            return publicError(context, 404, QStringLiteral("DRAFT_REVISION_NOT_FOUND"),
                                QStringLiteral("草稿修订不存在"));
                        if (code == persistence::DbErrorCode::Conflict)
                            return publicError(context, 409, QStringLiteral("DRAFT_POINT_CONFLICT"),
                                QStringLiteral("草稿版本已变化，请重新加载"));
                        return unavailableResponse(context, false);
                    }
                    const auto &page = stored.value();
                    if (!page.revisionRowVersion || page.points.size() > query.limit)
                        return unavailableResponse(context, false);
                    if (query.expectedRevisionRowVersion
                        && query.expectedRevisionRowVersion != page.revisionRowVersion)
                        return publicError(context, 409, QStringLiteral("DRAFT_POINT_CONFLICT"),
                            QStringLiteral("草稿版本已变化，请重新加载"));
                    if (query.pageNumber) {
                        const auto expectedPages = qMax(quint64(1), (page.totalCount + quint64(query.limit) - 1) / quint64(query.limit));
                        const auto expectedPage = query.lastPage ? expectedPages : qMin(quint64(query.pageNumber), expectedPages);
                        const auto offset = (expectedPage - 1) * quint64(query.limit);
                        const auto expectedSize = qMin(quint64(query.limit), page.totalCount - offset);
                        if (page.pageNumber != expectedPage || page.totalPages != expectedPages
                            || page.pageSize != query.limit || page.points.size() != expectedSize
                            || (page.pageNumber == 1 ? !page.afterPointId.isEmpty() : page.afterPointId.isEmpty())
                            || (page.pageNumber < page.totalPages) != !page.nextAfterPointId.isEmpty())
                            return unavailableResponse(context, false);
                    }
                    QJsonArray points;
                    QString previousId = query.pageNumber ? page.afterPointId : query.afterPointId;
                    const bool sortByAddress=query.pageNumber&&!query.channelId.isEmpty()&&!query.pointKind.isEmpty();
                    PointMaintenanceOrder addressOrder(query.channelId,previousId);
                    for (const auto &point : page.points) {
                        if (point.projectId != query.projectId || point.revisionId != query.revisionId
                            || !project::validateLogicalPoint(point))
                            return unavailableResponse(context, false);
                        if(sortByAddress?!addressOrder.accept(point):point.pointId<=previousId)
                            return publicError(context,502,QStringLiteral("DRAFT_POINT_ORDER_INVALID"),
                                QStringLiteral("草稿点表顺序无法核验，请重新读取"));
                        if (!query.channelId.isEmpty()) {
                            bool referenced = false;
                            for (const auto &input : point.iec104Inputs)
                                referenced = referenced || input.channelId == query.channelId;
                            if (!referenced) return unavailableResponse(context, false);
                        }
                        if (!query.searchText.isEmpty()
                            && !point.pointId.contains(query.searchText, Qt::CaseInsensitive)
                            && !point.name.contains(query.searchText, Qt::CaseInsensitive))
                            return unavailableResponse(context, false);
                        points.append(draftPointJson(point));
                        previousId = point.pointId;
                    }
                    if (!page.nextAfterPointId.isEmpty()
                        && (page.points.size() != query.limit || page.nextAfterPointId != previousId))
                        return unavailableResponse(context, false);
                    QJsonObject payload{
                        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
                        {QStringLiteral("projectId"), query.projectId},
                        {QStringLiteral("revisionId"), query.revisionId},
                        {QStringLiteral("revisionRowVersion"), QString::number(page.revisionRowVersion)},
                        {QStringLiteral("points"), points},
                        {QStringLiteral("nextAfterPointId"), page.nextAfterPointId.isEmpty()
                            ? QJsonValue(QJsonValue::Null) : QJsonValue(page.nextAfterPointId)}};
                    if (query.pageNumber) {
                        payload.insert(QStringLiteral("pageNumber"), page.pageNumber);
                        payload.insert(QStringLiteral("pageSize"), page.pageSize);
                        payload.insert(QStringLiteral("totalCount"), qint64(page.totalCount));
                        payload.insert(QStringLiteral("totalPages"), page.totalPages);
                        payload.insert(QStringLiteral("afterPointId"), page.afterPointId.isEmpty()
                            ? QJsonValue(QJsonValue::Null) : QJsonValue(page.afterPointId));
                    }
                    auto response = transport::HttpResponse::json(payload);
                    disableCaching(&response);
                    return response;
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> ProjectHttpApi::draftPoint(
    const transport::HttpRequest &request)
{
    const auto context = responseContext(request);
    const auto query = parseDraftPointQuery(request);
    if (!query)
        return ready(publicError(context, 400,
            QStringLiteral("DRAFT_POINT_QUERY_INVALID"),
            QStringLiteral("草稿点位查询参数无效")));
    CookieResult session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        auto response = publicError(context, 401,
            QStringLiteral("AUTH_SESSION_INVALID"),
            QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, query = *query, drafts](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !drafts)
                return ready(unavailableResponse(context, false));
            auto found = drafts->submitFindPoint(query.first,
                query.second.at(0), query.second.at(1), std::move(result));
            if (!found.accepted())
                return ready(unavailableResponse(context,
                    found.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
            return found.result.then(QtFuture::Launch::Sync,
                [context](persistence::DbResult<std::optional<project::LogicalPoint>> stored) {
                    if (!stored) {
                        if (stored.error().code == persistence::DbErrorCode::PermissionDenied)
                            return publicError(context, 403,
                                QStringLiteral("DRAFT_POINT_ACCESS_DENIED"),
                                QStringLiteral("无权读取该工程点位"));
                        return unavailableResponse(context, false);
                    }
                    if (!stored.value())
                        return publicError(context, 404,
                            QStringLiteral("DRAFT_POINT_NOT_FOUND"),
                            QStringLiteral("草稿点位不存在"));
                    return draftPointResponse(*stored.value());
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> ProjectHttpApi::draftArtifactVersions(
    const transport::HttpRequest &request)
{
    const auto context = responseContext(request);
    const auto query = parsePublicationSourceQuery(request);
    if (!query)
        return ready(publicError(context, 400,
            QStringLiteral("DRAFT_ARTIFACT_QUERY_INVALID"),
            QStringLiteral("草稿工件查询参数无效")));
    CookieResult session = cookie(request, kSessionCookieName);
    if (session.state != CookieState::Found || !canonicalToken(session.value)) {
        wipe(session.value);
        auto response = publicError(context, 401,
            QStringLiteral("AUTH_SESSION_INVALID"),
            QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, query = *query, drafts](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !drafts)
                return ready(unavailableResponse(context, false));
            auto lookup = drafts->submitVersions(query.projectId, query.revisionId,
                query.nodeId, std::move(result));
            if (!lookup.accepted())
                return ready(unavailableResponse(context,
                    lookup.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
            return lookup.result.then(QtFuture::Launch::Sync,
                [context, query](persistence::DbResult<project::DraftArtifactVersions> stored) {
                    if (!stored) {
                        if (stored.error().code == persistence::DbErrorCode::PermissionDenied)
                            return publicError(context, 403,
                                QStringLiteral("DRAFT_ARTIFACT_ACCESS_DENIED"),
                                QStringLiteral("无权读取该工程草稿"));
                        if (stored.error().code == persistence::DbErrorCode::NotFound)
                            return publicError(context, 404,
                                QStringLiteral("DRAFT_REVISION_NOT_FOUND"),
                                QStringLiteral("草稿修订不存在"));
                        if (stored.error().code == persistence::DbErrorCode::Conflict)
                            return publicError(context, 409,
                                QStringLiteral("DRAFT_REVISION_CONFLICT"),
                                QStringLiteral("修订已变化或不可编辑"));
                        return unavailableResponse(context, false);
                    }
                    const auto &versions = stored.value();
                    if (versions.projectId != query.projectId
                        || versions.revisionId != query.revisionId
                        || versions.nodeId != query.nodeId
                        || !versions.revisionRowVersion)
                        return unavailableResponse(context, false);
                    auto response = transport::HttpResponse::json(QJsonObject{
                        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
                        {QStringLiteral("projectId"), versions.projectId},
                        {QStringLiteral("revisionId"), versions.revisionId},
                        {QStringLiteral("nodeId"), versions.nodeId},
                        {QStringLiteral("revisionRowVersion"),
                         QString::number(versions.revisionRowVersion)},
                        {QStringLiteral("artifactRowVersion"),
                         QString::number(versions.artifactRowVersion)},
                        {QStringLiteral("artifactCurrent"), versions.artifactCurrent},
                        {QStringLiteral("artifactFormat"), versions.artifactFormat},
                        {QStringLiteral("bundlePreparationEnabled"), versions.bundlePreparationEnabled},
                        {QStringLiteral("iec104ControlInventoryRequired"), versions.iec104ControlInventoryRequired}});
                    disableCaching(&response);
                    return response;
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> ProjectHttpApi::saveDraftArtifact(
    const transport::HttpRequest &request)
{
    const auto context = responseContext(request);
    CookieResult session;
    if (auto rejection = readMutationSession(request, m_policy, session))
        return ready(std::move(*rejection));
    const auto parsed = parseDraftArtifactSave(request, project::MaximumForwardRuntimeModelRecordBytes);
    if (!parsed) {
        wipe(session.value);
        return ready(publicError(context, 400,
            QStringLiteral("DRAFT_ARTIFACT_SAVE_INVALID"),
            QStringLiteral("草稿工件保存参数无效")));
    }
    // Retain the cookie only until the asynchronous result is handled. A
    // conflict can reveal a task ID only after a fresh publish authorization.
    auto retainedToken = std::shared_ptr<QByteArray>(new QByteArray(session.value), [](QByteArray *value) {
        wipe(*value); delete value;
    });
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *drafts = m_draftArtifacts;
    return current.result.then(QtFuture::Launch::Sync,
        [context, requestData = *parsed, drafts, identities = &m_worker, retainedToken](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !drafts)
                return ready(unavailableResponse(context, false));
            if (requestData.artifactFormat == "bundle_v1") {
                auto saved = drafts->submitBundle(requestData, std::move(result));
                if (!saved.accepted()) return ready(unavailableResponse(context,
                    saved.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
                return saved.result.then(QtFuture::Launch::Sync,
                    [context, requestData](persistence::DbResult<project::DraftArtifactVersions> stored) {
                    if (!stored) {
                        const auto code=stored.error().code;
                        if (code==persistence::DbErrorCode::CapacityExceeded && stored.error().diagnosticCode=="MODEL_SOURCE_POINT_LIMIT")
                            return publicError(context,422,"DRAFT_ARTIFACT_POINT_LIMIT","草稿点数超过节点工件生成上限，请减少点数后重试。");
                        if (code==persistence::DbErrorCode::PermissionDenied)
                            return publicError(context,403,"DRAFT_ARTIFACT_ACCESS_DENIED","无权准备该发布工件");
                        if (code==persistence::DbErrorCode::InvalidData)
                            return publicError(context,400,"DRAFT_ARTIFACT_INVALID",draftModelFailureMessage(stored.error().diagnosticCode));
                        if (code==persistence::DbErrorCode::NotFound)
                            return publicError(context,404,"DRAFT_REVISION_NOT_FOUND","草稿不存在");
                        if (code==persistence::DbErrorCode::Conflict)
                            return publicError(context,409,"DRAFT_ARTIFACT_CONFLICT","草稿、工件或发布状态已变化，请重新核查");
                        if (code==persistence::DbErrorCode::CommitResultUnknown)
                            return publicError(context,503,"DRAFT_ARTIFACT_RESULT_UNKNOWN","工件保存结果未知，请查询原修订和节点版本",true);
                        return unavailableResponse(context,code==persistence::DbErrorCode::CapacityExceeded);
                    }
                    const auto &v=stored.value();
                    if (v.projectId!=requestData.projectId || v.revisionId!=requestData.revisionId
                        || v.nodeId!=requestData.nodeId || v.revisionRowVersion!=requestData.expectedRevisionRowVersion
                        || !v.artifactRowVersion || v.artifactFormat!="bundle_v1" || !v.artifactCurrent)
                        return unavailableResponse(context,false);
                    auto response=transport::HttpResponse::json(QJsonObject{{"schemaVersion","1"},
                        {"projectId",v.projectId},{"revisionId",v.revisionId},{"nodeId",v.nodeId},
                        {"sourceRowVersion",QString::number(v.revisionRowVersion)},
                        {"artifactRowVersion",QString::number(v.artifactRowVersion)},{"artifactFormat","bundle_v1"}});
                    disableCaching(&response); return response;
                });
            }
            auto saved = drafts->submitSave(requestData, std::move(result));
            if (!saved.accepted())
                return ready(unavailableResponse(context,
                    saved.status == project::DraftArtifactSubmitStatus::CapacityExceeded));
            return saved.result.then(QtFuture::Launch::Sync,
                [context, requestData, identities, retainedToken](
                    persistence::DbResult<project::NodeRuntimeArtifact> stored)
                    -> QFuture<transport::HttpResponse> {
                    if (!stored) {
                        if (stored.error().code == persistence::DbErrorCode::CapacityExceeded
                            && stored.error().diagnosticCode == QStringLiteral("MODEL_SOURCE_POINT_LIMIT"))
                            return ready(publicError(context, 422,
                                QStringLiteral("DRAFT_ARTIFACT_POINT_LIMIT"),
                                QStringLiteral("草稿点数超过节点工件生成上限，请减少点数后重试。")));
                        const QString marker = QStringLiteral("NODE_ARTIFACT_PUBLICATION_UNSETTLED/");
                        if (stored.error().code == persistence::DbErrorCode::Conflict
                            && stored.error().diagnosticCode.startsWith(marker)) {
                            const QString relatedId = stored.error().diagnosticCode.mid(marker.size());
                            static const QRegularExpression idPattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
                            if (!idPattern.match(relatedId).hasMatch()) return ready(unavailableResponse(context, false));
                            auto refreshed = identities->submit(identity::CurrentSessionRequest{
                                QString::fromLatin1(*retainedToken), {}, false});
                            if (!refreshed.accepted())
                                return ready(unavailableResponse(context,
                                    refreshed.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
                            return refreshed.result.then(QtFuture::Launch::Sync,
                                [context, requestData, relatedId](identity::CurrentSessionResult current) {
                                    if (current.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                                        auto response = publicError(context, 401, QStringLiteral("AUTH_SESSION_INVALID"),
                                            QStringLiteral("登录会话无效或已过期"));
                                        addClearedCookies(&response); return response;
                                    }
                                    const auto now = QDateTime::currentDateTimeUtc();
                                    if (!current.succeeded() || !current.evaluatedAtUtc.isValid()
                                        || current.evaluatedAtUtc.timeSpec() != Qt::UTC
                                        || current.evaluatedAtUtc > now || current.evaluatedAtUtc.msecsTo(now) > 2000)
                                        return unavailableResponse(context, false);
                                    const auto &session = *current.success;
                                    identity::ResourceContext resource; resource.projectId = requestData.projectId;
                                    const bool mayRead = session.authorization.authzVersion != 0
                                        && session.authorization.authzVersion == session.user.authzVersion
                                        && identity::SessionTokenService{}.evaluate(session.session, session.user, now) == identity::SessionState::Active
                                        && identity::AuthorizationEvaluator{}.allows(session.user.userId,
                                            session.authorization.bindings, QStringLiteral("project.publish"), resource, now);
                                    const auto message = QStringLiteral("节点工件属于未完成的发布任务，须先核查原任务。");
                                    auto payload = transport::makeErrorPayload(QStringLiteral("NODE_ARTIFACT_PUBLICATION_UNSETTLED"),
                                        message, context.requestId, context.path);
                                    if (mayRead) payload.insert(QStringLiteral("relatedPublicationId"), relatedId);
                                    auto response = transport::HttpResponse::json(payload, 409);
                                    disableCaching(&response); return response;
                                });
                        }
                        if (stored.error().code == persistence::DbErrorCode::PermissionDenied)
                            return ready(publicError(context, 403,
                                QStringLiteral("DRAFT_ARTIFACT_ACCESS_DENIED"),
                                QStringLiteral("无权生成该工程草稿工件")));
                        if (stored.error().code == persistence::DbErrorCode::NotFound)
                            return ready(publicError(context, 404,
                                QStringLiteral("DRAFT_REVISION_NOT_FOUND"),
                                QStringLiteral("草稿修订不存在")));
                        if (stored.error().code == persistence::DbErrorCode::Conflict)
                            return ready(publicError(context, 409,
                                QStringLiteral("DRAFT_ARTIFACT_CONFLICT"),
                                QStringLiteral("草稿或工件版本已变化")));
                        if (stored.error().code == persistence::DbErrorCode::InvalidData)
                            return ready(publicError(context, 400,
                                QStringLiteral("DRAFT_ARTIFACT_INVALID"),
                                draftModelFailureMessage(stored.error().diagnosticCode)));
                        if (stored.error().code == persistence::DbErrorCode::CommitResultUnknown)
                            return ready(publicError(context, 503,
                                QStringLiteral("DRAFT_ARTIFACT_RESULT_UNKNOWN"),
                                QStringLiteral("保存结果未知，请重新查询草稿工件版本"), true));
                        return ready(unavailableResponse(context, false));
                    }
                    const auto &artifact = stored.value();
                    if (artifact.projectId != requestData.projectId
                        || artifact.revisionId != requestData.revisionId
                        || artifact.nodeId != requestData.nodeId
                        || artifact.sourceRowVersion != requestData.expectedRevisionRowVersion
                        || !artifact.rowVersion)
                        return ready(unavailableResponse(context, false));
                    auto response = transport::HttpResponse::json(QJsonObject{
                        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
                        {QStringLiteral("projectId"), artifact.projectId},
                        {QStringLiteral("revisionId"), artifact.revisionId},
                        {QStringLiteral("nodeId"), artifact.nodeId},
                        {QStringLiteral("sourceRowVersion"),
                         QString::number(artifact.sourceRowVersion)},
                        {QStringLiteral("artifactRowVersion"),
                         QString::number(artifact.rowVersion)}});
                    disableCaching(&response);
                    return ready(std::move(response));
                }).unwrap();
        }).unwrap();
}

QFuture<transport::HttpResponse> ProjectHttpApi::publicationSource(
    const transport::HttpRequest &request)
{
    const transport::HttpRequest context = responseContext(request);
    const auto query = parsePublicationSourceQuery(request);
    if (!query)
        return ready(publicError(context, 400,
            QStringLiteral("PUBLICATION_SOURCE_QUERY_INVALID"),
            QStringLiteral("发布来源参数无效")));
    CookieResult cookieValue = cookie(request, kSessionCookieName);
    if (cookieValue.state != CookieState::Found
        || !canonicalToken(cookieValue.value)) {
        wipe(cookieValue.value);
        auto response = publicError(context, 401,
            QStringLiteral("AUTH_SESSION_INVALID"),
            QStringLiteral("登录会话无效或已过期"));
        addClearedCookies(&response);
        return ready(std::move(response));
    }
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(cookieValue.value), {}, false});
    wipe(cookieValue.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *publications = m_publications;
    return current.result.then(QtFuture::Launch::Sync,
        [context, query = *query, publications](identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !result.evaluatedAtUtc.isValid()
                || result.evaluatedAtUtc.timeSpec() != Qt::UTC)
                return ready(unavailableResponse(context, false));
            const auto &session = *result.success;
            identity::ResourceContext resource;
            resource.projectId = query.projectId;
            if (session.authorization.authzVersion == 0
                || session.authorization.authzVersion != session.user.authzVersion
                || identity::SessionTokenService{}.evaluate(
                    session.session, session.user, result.evaluatedAtUtc)
                       != identity::SessionState::Active
                || !identity::AuthorizationEvaluator{}.allows(
                    session.user.userId, session.authorization.bindings,
                    QStringLiteral("project.publish"), resource,
                    result.evaluatedAtUtc))
                return ready(publicError(context, 403,
                    QStringLiteral("PUBLICATION_ACCESS_DENIED"),
                    QStringLiteral("无权读取该工程发布来源")));
            if (!publications) return ready(unavailableResponse(context, false));
            auto lookup = publications->submitPublicationSource(
                query.projectId, query.revisionId, query.nodeId);
            if (!lookup.accepted())
                return ready(unavailableResponse(context,
                    lookup.status == project::PublicationPreparationSubmitStatus::CapacityExceeded));
            return lookup.result.then(QtFuture::Launch::Sync,
                [context, query, userId = session.user.userId,
                 bindings = session.authorization.bindings,
                 evaluatedAtUtc = result.evaluatedAtUtc](
                    persistence::DbResult<project::PublicationSourceSummary> stored) {
                    if (!stored) {
                        if (stored.error().code == persistence::DbErrorCode::NotFound)
                            return publicError(context, 404,
                                QStringLiteral("PUBLICATION_SOURCE_NOT_FOUND"),
                                QStringLiteral("发布来源不存在"));
                        if (stored.error().code == persistence::DbErrorCode::Conflict)
                            return publicError(context, 409,
                                QStringLiteral("PUBLICATION_SOURCE_CONFLICT"),
                                QStringLiteral("草稿、工件或工程基线已变化"));
                        return unavailableResponse(context, false);
                    }
                    const auto &source = stored.value();
                    if (source.projectId != query.projectId
                        || source.revisionId != query.revisionId
                        || source.nodeId != query.nodeId
                        || !source.sourceRowVersion || !source.artifactRowVersion
                        || (source.expectedActualRevision.isEmpty()
                            != source.activationRequired))
                        return unavailableResponse(context, false);
                    identity::ResourceContext activationResource;
                    activationResource.projectId = query.projectId;
                    if (source.activationRequired
                        && !identity::AuthorizationEvaluator{}.allows(
                            userId, bindings, QStringLiteral("project.activate"),
                            activationResource, evaluatedAtUtc))
                        return publicError(context, 403,
                            QStringLiteral("PUBLICATION_ACCESS_DENIED"),
                            QStringLiteral("无权读取该工程激活来源"));
                    auto response = transport::HttpResponse::json(QJsonObject{
                        {QStringLiteral("schemaVersion"), QStringLiteral("1")},
                        {QStringLiteral("projectId"), source.projectId},
                        {QStringLiteral("revisionId"), source.revisionId},
                        {QStringLiteral("nodeId"), source.nodeId},
                        {QStringLiteral("sourceRowVersion"),
                         QString::number(source.sourceRowVersion)},
                        {QStringLiteral("artifactRowVersion"),
                         QString::number(source.artifactRowVersion)},
                        {QStringLiteral("activationRequired"), source.activationRequired},
                        {QStringLiteral("expectedActualRevision"),
                         source.activationRequired
                            ? QJsonValue(QJsonValue::Null)
                            : QJsonValue(source.expectedActualRevision)}});
                    disableCaching(&response);
                    return response;
                });
        }).unwrap().then(QtFuture::Launch::Sync,
            [nodeOnline = m_nodeOnline, projectId = query->projectId, nodeId = query->nodeId](transport::HttpResponse response) {
                if (response.status != 200 || !nodeOnline) return ready(std::move(response));
                return nodeOnline(projectId, nodeId).then(QtFuture::Launch::Sync,
                    [response = std::move(response)](bool online) mutable {
                        auto body = QJsonDocument::fromJson(response.body).object();
                        body.insert(QStringLiteral("nodeOnline"), online);
                        response.body = QJsonDocument(body).toJson(QJsonDocument::Compact);
                        return response;
                    });
            }).unwrap();
}

QFuture<transport::HttpResponse> ProjectHttpApi::createPublicationTask(
    const transport::HttpRequest &request)
{
    return createPublicationTaskWithScope(request, false);
}

QFuture<transport::HttpResponse> ProjectHttpApi::createActivationTask(
    const transport::HttpRequest &request)
{
    return createPublicationTaskWithScope(request, true);
}

QFuture<transport::HttpResponse> ProjectHttpApi::createPublicationTaskWithScope(
    const transport::HttpRequest &request, bool activationRequired)
{
    const transport::HttpRequest context = responseContext(request);
    CookieResult session;
    if (auto rejection = readMutationSession(request, m_policy, session))
        return ready(std::move(*rejection));
    const auto parsed = parsePublicationTaskCreate(
        request, m_policy.maximumLoginBodyBytes);
    if (!parsed) {
        wipe(session.value);
        return ready(publicError(context, 400,
            QStringLiteral("PUBLICATION_CREATE_INVALID"),
            QStringLiteral("发布任务创建参数无效")));
    }
    if (activationRequired != parsed->expectedActualRevision.isEmpty()) {
        wipe(session.value);
        return ready(publicError(context, 400,
            QStringLiteral("PUBLICATION_CREATE_INVALID"),
            QStringLiteral("发布任务创建参数无效")));
    }
    auto requestData = *parsed;
    requestData.activationRequired = activationRequired;
    requestData.auditContext.requestId=request.requestId;
    requestData.auditContext.sourceId=request.peerAddress.isEmpty()?QStringLiteral("transport"):QStringLiteral("peer:")+request.peerAddress;
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        QString::fromLatin1(session.value), {}, false});
    wipe(session.value);
    if (!current.accepted())
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    auto *publications = m_publications;
    return current.result.then(QtFuture::Launch::Sync,
        [context, requestData = std::move(requestData), publications](
            identity::CurrentSessionResult result)
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded())
                return ready(unavailableResponse(context, false));
            if (!publications)
                return ready(unavailableResponse(context, false));
            auto creation = publications->submitCreatePending(
                requestData, std::move(result));
            if (!creation.accepted())
                return ready(unavailableResponse(context,
                    creation.status == project::PublicationPreparationSubmitStatus::CapacityExceeded));
            return creation.result.then(QtFuture::Launch::Sync,
                [context, requestData](
                    persistence::DbResult<project::PublicationTask> stored) {
                    if (!stored) {
                        switch (stored.error().code) {
                        case persistence::DbErrorCode::PermissionDenied:
                            return publicError(context, 403,
                                QStringLiteral("PUBLICATION_ACCESS_DENIED"),
                                QStringLiteral("无权创建该工程发布任务"));
                        case persistence::DbErrorCode::NotFound:
                            return publicError(context, 404,
                                QStringLiteral("PUBLICATION_SOURCE_NOT_FOUND"),
                                QStringLiteral("发布来源不存在"));
                        case persistence::DbErrorCode::Conflict:
                            if (stored.error().diagnosticCode.startsWith(u"PUBLICATION_UNSETTLED_TASK/")) {
                                const auto relatedId = stored.error().diagnosticCode.mid(27);
                                auto payload = transport::makeErrorPayload(
                                    QStringLiteral("PUBLICATION_UNSETTLED_TASK"), stored.error().userMessage,
                                    context.requestId, context.path);
                                payload.insert(QStringLiteral("relatedPublicationId"), relatedId);
                                auto response = transport::HttpResponse::json(payload, 409);
                                disableCaching(&response);
                                return response;
                            }
                            return publicError(context, 409,
                                QStringLiteral("PUBLICATION_SOURCE_CONFLICT"),
                                QStringLiteral("发布来源或工程版本已变化"));
                        case persistence::DbErrorCode::InvalidData:
                            return publicError(context, 400,
                                QStringLiteral("PUBLICATION_CREATE_INVALID"),
                                QStringLiteral("发布任务创建参数无效"));
                        case persistence::DbErrorCode::CommitResultUnknown:
                            return publicError(context, 503,
                                QStringLiteral("PUBLICATION_CREATE_RESULT_UNKNOWN"),
                                QStringLiteral("创建结果未知，请按任务 ID 查询"), true);
                        default:
                            return unavailableResponse(context, false);
                        }
                    }
                    const auto &task = stored.value();
                    if (!project::validatePublicationTask(task)
                        || task.status != project::PublicationTaskStatus::PendingAuthorization
                        || task.publicationId != requestData.publicationId
                        || task.projectId != requestData.projectId
                        || task.revisionId != requestData.revisionId
                        || task.nodeId != requestData.nodeId
                        || task.activationRequired != requestData.activationRequired)
                        return unavailableResponse(context, false);
                    return publicationTaskResponse(task, 201);
                });
        }).unwrap();
}

QFuture<transport::HttpResponse> ProjectHttpApi::cancelPublicationTask(const transport::HttpRequest &request)
{
    const transport::HttpRequest context = responseContext(request);
    CookieResult session;
    if (auto rejection = readMutationSession(request, m_policy, session))
        return ready(std::move(*rejection));
    const auto parsed=parsePublicationDispatch(request,m_policy.maximumLoginBodyBytes);
    if(!parsed){wipe(session.value);return ready(publicError(context,400,QStringLiteral("PUBLICATION_CANCEL_INVALID"),QStringLiteral("取消任务参数无效")));}
    project::PublicationTaskCreationRequest data;data.projectId=parsed->projectId;data.publicationId=parsed->publicationId;data.nodeId=parsed->nodeId;
    data.auditContext.requestId=request.requestId;
    auto current=m_worker.submit(identity::CurrentSessionRequest{QString::fromLatin1(session.value),{},false});wipe(session.value);
    if(!current.accepted())return ready(unavailableResponse(context,false));
    return current.result.then(QtFuture::Launch::Sync,[context,data,publications=m_publications](identity::CurrentSessionResult actor)->QFuture<transport::HttpResponse>{
        if(actor.outcome==identity::CurrentSessionOutcome::InvalidSession)return ready(publicError(context,401,QStringLiteral("AUTH_SESSION_INVALID"),QStringLiteral("登录会话已过期")));
        if(!actor.succeeded()||!publications)return ready(unavailableResponse(context,false));
        auto cancelled=publications->submitCancelPending(data,std::move(actor));
        if(!cancelled.accepted())return ready(unavailableResponse(context,false));
        return cancelled.result.then(QtFuture::Launch::Sync,[context](persistence::DbResult<project::PublicationTask> result){
            if(result)return publicationTaskResponse(result.value());
            const auto code=result.error().code;
            const int status=code==persistence::DbErrorCode::PermissionDenied?403:code==persistence::DbErrorCode::NotFound?404:code==persistence::DbErrorCode::Conflict?409:503;
            return publicError(context,status,QStringLiteral("PUBLICATION_CANCEL_FAILED"),status==409?QStringLiteral("任务已开始下发或属于分区批次，不能取消，请查询原任务"):status==403?QStringLiteral("无权取消该发布任务"):status==404?QStringLiteral("发布任务不存在"):QStringLiteral("取消结果待核验，请查询原任务"));
        });
    }).unwrap();
}

QFuture<transport::HttpResponse> ProjectHttpApi::dispatchPublicationTask(
    const transport::HttpRequest &request)
{
    return dispatchOrReconcile(request, false);
}
QFuture<transport::HttpResponse> ProjectHttpApi::reconcilePublicationTask(
    const transport::HttpRequest &request)
{
    return dispatchOrReconcile(request, true);
}
QFuture<transport::HttpResponse> ProjectHttpApi::dispatchOrReconcile(
    const transport::HttpRequest &request, bool reconcile)
{
    const transport::HttpRequest context = responseContext(request);
    CookieResult session;
    if (auto rejection = readMutationSession(request, m_policy, session))
        return ready(std::move(*rejection));
    const auto parsed = parsePublicationDispatch(
        request, m_policy.maximumLoginBodyBytes);
    if (!parsed) {
        wipe(session.value);
        return ready(publicError(context, 400,
            QStringLiteral("PUBLICATION_DISPATCH_INVALID"),
            QStringLiteral("发布操作参数无效")));
    }
    QString rawToken = QString::fromLatin1(session.value);
    auto current = m_worker.submit(identity::CurrentSessionRequest{
        rawToken, {}, false});
    wipe(session.value);
    if (!current.accepted()) {
        wipe(rawToken);
        return ready(unavailableResponse(context,
            current.status == identity::AuthenticationSubmitStatus::CapacityExceeded));
    }
    auto *publications = m_publications;
    auto dispatch = reconcile ? m_reconcile : m_dispatch;
    return current.result.then(QtFuture::Launch::Sync,
        [context, query = *parsed, publications, reconcile, dispatch = std::move(dispatch),
         token = std::move(rawToken)](identity::CurrentSessionResult result) mutable
            -> QFuture<transport::HttpResponse> {
            if (result.outcome == identity::CurrentSessionOutcome::InvalidSession) {
                wipe(token);
                auto response = publicError(context, 401,
                    QStringLiteral("AUTH_SESSION_INVALID"),
                    QStringLiteral("登录会话无效或已过期"));
                addClearedCookies(&response);
                return ready(std::move(response));
            }
            if (!result.succeeded() || !result.evaluatedAtUtc.isValid()
                || result.evaluatedAtUtc.timeSpec() != Qt::UTC) {
                wipe(token);
                return ready(unavailableResponse(context, false));
            }
            const auto &session = *result.success;
            identity::ResourceContext resource;
            resource.projectId = query.projectId;
            if (session.authorization.authzVersion == 0
                || session.authorization.authzVersion != session.user.authzVersion
                || identity::SessionTokenService{}.evaluate(
                    session.session, session.user, result.evaluatedAtUtc)
                       != identity::SessionState::Active
                || !identity::AuthorizationEvaluator{}.allows(
                    session.user.userId, session.authorization.bindings,
                    QStringLiteral("project.publish"), resource,
                    result.evaluatedAtUtc)) {
                wipe(token);
                return ready(publicError(context, 403,
                    QStringLiteral("PUBLICATION_ACCESS_DENIED"),
                    QStringLiteral("无权操作该工程发布任务")));
            }
            if (!publications || !dispatch) {
                wipe(token);
                return ready(unavailableResponse(context, false));
            }
            auto lookup = publications->submitFind(query.publicationId);
            if (!lookup.accepted()) {
                wipe(token);
                return ready(unavailableResponse(context,
                    lookup.status == project::PublicationPreparationSubmitStatus::CapacityExceeded));
            }
            return lookup.result.then(QtFuture::Launch::Sync,
                [context, query, reconcile, userId = session.user.userId,
                 bindings = session.authorization.bindings,
                 evaluatedAtUtc = result.evaluatedAtUtc,
                 dispatch = std::move(dispatch), token = std::move(token)](
                    persistence::DbResult<std::optional<project::PublicationTask>> stored)
                    mutable -> QFuture<transport::HttpResponse> {
                    if (!stored) {
                        wipe(token);
                        return ready(unavailableResponse(context, false));
                    }
                    if (!stored.value() || stored.value()->projectId != query.projectId) {
                        wipe(token);
                        return ready(publicError(context, 404,
                            QStringLiteral("PUBLICATION_TASK_NOT_FOUND"),
                            QStringLiteral("发布任务不存在")));
                    }
                    const auto &task = *stored.value();
                    if (!project::validatePublicationTask(task)) {
                        wipe(token);
                        return ready(unavailableResponse(context, false));
                    }
                    if (task.initiatedBy != userId) {
                        wipe(token);
                        return ready(publicError(context, 403,
                            QStringLiteral("PUBLICATION_ACCESS_DENIED"),
                            QStringLiteral("只能操作本人创建的发布任务")));
                    }
                    identity::ResourceContext activationResource;
                    activationResource.projectId = query.projectId;
                    if (task.activationRequired
                        && !identity::AuthorizationEvaluator{}.allows(
                            userId, bindings, QStringLiteral("project.activate"),
                            activationResource, evaluatedAtUtc)) {
                        wipe(token);
                        return ready(publicError(context, 403,
                            QStringLiteral("PUBLICATION_ACCESS_DENIED"),
                            QStringLiteral("无权操作该工程激活任务")));
                    }
                    if (task.nodeId != query.nodeId
                        || task.status != (reconcile ? project::PublicationTaskStatus::ActualUnknown
                            : project::PublicationTaskStatus::PendingAuthorization)) {
                        wipe(token);
                        return ready(publicError(context, 409,
                            QStringLiteral("PUBLICATION_DISPATCH_CONFLICT"),
                            QStringLiteral("发布任务状态或节点不符合操作条件")));
                    }
                    auto started = dispatch(task, std::move(token));
                    wipe(token);
                    return started.then(QtFuture::Launch::Sync,
                        [context, query](PublicationDispatchStartResult outcome) {
                            switch (outcome) {
                            case PublicationDispatchStartResult::Accepted: {
                                auto response = transport::HttpResponse::json(QJsonObject{
                                    {QStringLiteral("schemaVersion"), QStringLiteral("1")},
                                    {QStringLiteral("projectId"), query.projectId},
                                    {QStringLiteral("publicationId"), query.publicationId},
                                    {QStringLiteral("accepted"), true},
                                }, 202);
                                disableCaching(&response);
                                return response;
                            }
                            case PublicationDispatchStartResult::NodeOffline:
                                return publicError(context, 409,
                                    QStringLiteral("PUBLICATION_NODE_OFFLINE"),
                                    QStringLiteral("目标节点当前不在线"));
                            case PublicationDispatchStartResult::NodeRecovering:
                                return publicError(context, 409,
                                    QStringLiteral("PUBLICATION_NODE_RECOVERING"),
                                    QStringLiteral("节点正在恢复当前采集数据，尚未满足发布条件；请检查采集连接及点位首值"));
                            case PublicationDispatchStartResult::Conflict:
                                return publicError(context, 409,
                                    QStringLiteral("PUBLICATION_DISPATCH_CONFLICT"),
                                    QStringLiteral("发布任务状态已变化"));
                            case PublicationDispatchStartResult::Busy:
                                return publicError(context, 409,
                                    QStringLiteral("PUBLICATION_DISPATCH_BUSY"),
                                    QStringLiteral("目标节点已有发布任务正在执行"));
                            case PublicationDispatchStartResult::Unavailable:
                                return publicError(context, 503,
                                    QStringLiteral("PUBLICATION_DISPATCH_UNAVAILABLE"),
                                    QStringLiteral("发布派发服务暂不可用"));
                            }
                            return unavailableResponse(context, false);
                        });
                }).unwrap();
        }).unwrap();
}

} // namespace powercommscada::app
