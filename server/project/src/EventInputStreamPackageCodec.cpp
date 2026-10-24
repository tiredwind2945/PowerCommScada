#include "powercommscada/project/EventInputStreamPackageCodec.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <utility>

namespace powercommscada::project {
namespace {

bool fail(QStringView reason, QString *error)
{
    if (error) *error = reason.toString();
    return false;
}

bool id(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
    return pattern.matchView(value).hasMatch();
}

bool valid(const event::EventInputStreamCheckpoint &checkpoint)
{
    return id(checkpoint.projectId) && id(checkpoint.nodeId)
        && id(checkpoint.streamId) && id(checkpoint.checkpointId)
        && checkpoint.nextSequence > 0 && checkpoint.retainedFrom > 0 && checkpoint.retainedFrom<=checkpoint.nextSequence;
}

} // namespace

PackageParticipantDescriptor EventInputStreamPackageCodec::descriptor()
{
    return {QStringLiteral("event.inputStreamCheckpoints"), QStringLiteral("event"),
        SchemaVersion, {QStringLiteral("event.inputs"), QStringLiteral("project.revisions")},
        {PackageCoverage::FullBackup}};
}

QByteArray EventInputStreamPackageCodec::encode(
    const event::EventInputStreamCheckpoint &checkpoint)
{
    if (!valid(checkpoint)) return {};
    QJsonObject encoded{
        {QStringLiteral("recordType"), QStringLiteral("eventInputStreamCheckpoint")},
        {QStringLiteral("schemaVersion"),checkpoint.retainedFrom>1?2:1},
        {QStringLiteral("projectId"), checkpoint.projectId},
        {QStringLiteral("nodeId"), checkpoint.nodeId},
        {QStringLiteral("streamId"), checkpoint.streamId},
        {QStringLiteral("nextSequence"), QString::number(checkpoint.nextSequence)},
        {QStringLiteral("checkpointId"), checkpoint.checkpointId},
    };if(checkpoint.retainedFrom>1)encoded["retainedFrom"]=QString::number(checkpoint.retainedFrom);return QJsonDocument(encoded).toJson(QJsonDocument::Compact);
}

bool EventInputStreamPackageCodec::decode(
    QByteArrayView payload, ProjectPackageImportMode mode,
    std::optional<event::EventInputStreamCheckpoint> *checkpoint, QString *error)
{
    return decode(payload, mode, {}, checkpoint, error);
}

bool EventInputStreamPackageCodec::decode(
    QByteArrayView payload, ProjectPackageImportMode mode,
    const ReferenceRewriteMap &rewrites,
    std::optional<event::EventInputStreamCheckpoint> *checkpoint, QString *error)
{
    if (!checkpoint || payload.isEmpty() || payload.size() > MaximumRecordBytes)
        return fail(u"事件输入流包记录大小或输出无效", error);
    if (mode != ProjectPackageImportMode::BackupRestore
        && mode != ProjectPackageImportMode::ProjectImport
        && mode != ProjectPackageImportMode::Clone)
        return fail(u"事件输入流包记录导入模式无效", error);
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(u"事件输入流包记录不是有效 JSON 对象", error);
    const auto object = document.object();
    const bool retained=object["schemaVersion"]==QJsonValue(2);QSet<QString> keys{
        QStringLiteral("recordType"), QStringLiteral("schemaVersion"),
        QStringLiteral("projectId"), QStringLiteral("nodeId"),
        QStringLiteral("streamId"), QStringLiteral("nextSequence"),
        QStringLiteral("checkpointId")};
    if(retained)keys.insert("retainedFrom");
    if (object.size() != keys.size()
        || object.value(QStringLiteral("recordType")) != QStringLiteral("eventInputStreamCheckpoint")
        || (object.value(QStringLiteral("schemaVersion")) !=1&&!retained))
        return fail(u"事件输入流包记录字段或版本无效", error);
    for (auto it = object.constBegin(); it != object.constEnd(); ++it)
        if (!keys.contains(it.key()) || (it.key() != QStringLiteral("schemaVersion")
                                        && !it.value().isString()))
            return fail(u"事件输入流包记录字段类型无效", error);
    event::EventInputStreamCheckpoint result;
    result.projectId = object.value(QStringLiteral("projectId")).toString();
    result.nodeId = object.value(QStringLiteral("nodeId")).toString();
    result.streamId = object.value(QStringLiteral("streamId")).toString();
    result.checkpointId = object.value(QStringLiteral("checkpointId")).toString();
    const auto sequence = object.value(QStringLiteral("nextSequence")).toString();
    bool numeric = false;
    result.nextSequence = sequence.toULongLong(&numeric);
    if(retained){bool ok=false;result.retainedFrom=object["retainedFrom"].toString().toULongLong(&ok);if(!ok||QString::number(result.retainedFrom)!=object["retainedFrom"].toString()||result.retainedFrom<=1)return fail(u"事件输入保留起点无效",error);}
    if (!numeric || QString::number(result.nextSequence) != sequence || !valid(result))
        return fail(u"事件输入流包记录身份或连续水位无效", error);
    if (mode == ProjectPackageImportMode::BackupRestore) {
        if (rewrites.contains(u"project", result.projectId))
            result.projectId = rewrites.rewrite(u"project", result.projectId);
        if (!valid(result)) return fail(u"事件输入流工程引用重写无效", error);
        *checkpoint = std::move(result);
    } else {
        checkpoint->reset();
    }
    if (error) error->clear();
    return true;
}

} // namespace powercommscada::project
