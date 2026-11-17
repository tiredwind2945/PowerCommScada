#include "powercommscada/integration/forward/ConfigPublication.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>

#include <algorithm>
#include <utility>

namespace powercommscada::integration::forward_ {
namespace {

bool fail(QStringView reason, QString *error)
{
    if (error) *error = reason.toString();
    return false;
}

bool stableId(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.match(value.toString()).hasMatch();
}

bool decodeId(const QJsonValue &value, QString *output)
{
    if (!value.isString() || !stableId(value.toString())) return false;
    *output = value.toString();
    return true;
}

bool validHash(const QByteArray &hash)
{
    static const QRegularExpression pattern(QStringLiteral("^[0-9a-f]{64}$"));
    return pattern.match(QString::fromLatin1(hash)).hasMatch();
}

bool validContext(const ForwardConfigContext &context)
{
    return stableId(context.projectId) && stableId(context.nodeId)
        && stableId(context.instanceId) && context.sessionEpoch > 0
        && stableId(context.publicationId) && stableId(context.configRevision)
        && validHash(context.modelSha256);
}

QJsonObject baseObject(const ForwardConfigContext &context, QStringView kind)
{
    return {
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), kind.toString()},
        {QStringLiteral("projectId"), context.projectId},
        {QStringLiteral("nodeId"), context.nodeId},
        {QStringLiteral("instanceId"), context.instanceId},
        {QStringLiteral("sessionEpoch"), QString::number(context.sessionEpoch)},
        {QStringLiteral("publicationId"), context.publicationId},
        {QStringLiteral("configRevision"), context.configRevision},
        {QStringLiteral("modelSha256"), QString::fromLatin1(context.modelSha256)},
    };
}

bool decodeEpoch(const QJsonValue &value, quint64 *output)
{
    static const QRegularExpression pattern(QStringLiteral("^[1-9][0-9]*$"));
    if (!value.isString() || !pattern.match(value.toString()).hasMatch()) return false;
    bool ok = false;
    *output = value.toString().toULongLong(&ok);
    return ok;
}

bool validErrorCode(QStringView code)
{
    return code == u"INVALID_CONFIG" || code == u"REVISION_CONFLICT"
        || code == u"STALE_SESSION" || code == u"NOT_PREPARED"
        || code == u"ACTIVATION_FAILED" || code == u"UNSUPPORTED_OPERATION"
        || code == u"ACTUAL_UNKNOWN";
}

} // namespace

bool ForwardConfigCodec::encodePrepare(const PrepareForwardConfig &request,
                                       QByteArray *payload, QString *error)
{
    if (!payload || !validContext(request.context)
        || !stableId(request.initiatedBy)
        || request.requiredCapabilities.size() > 32
        || (!request.expectedActualRevision.isEmpty()
            && !stableId(request.expectedActualRevision))
        || request.projectModelJson.isEmpty()
        || request.projectModelJson.size() > MaximumModelBytes
        || QCryptographicHash::hash(request.projectModelJson,
                                    QCryptographicHash::Sha256).toHex()
               != request.context.modelSha256)
        return fail(u"PrepareConfig 参数或摘要无效", error);
    QStringList required = request.requiredCapabilities.values();
    for (const QString &capability : required)
        if (!stableId(capability))
            return fail(u"PrepareConfig 能力要求无效", error);
    std::sort(required.begin(), required.end());
    QJsonArray capabilities;
    for (const QString &capability : required) capabilities.append(capability);
    QJsonObject object = baseObject(request.context, u"PrepareConfig");
    object.insert(QStringLiteral("expectedActualRevision"),
                  request.expectedActualRevision.isEmpty()
                      ? QJsonValue(QJsonValue::Null)
                      : QJsonValue(request.expectedActualRevision));
    const auto modelObject=QJsonDocument::fromJson(request.projectModelJson).object();
    const auto version=modelObject.value("schemaVersion").toInt(6);
    if(version!=6&&version!=7)return fail(u"PrepareConfig 运行模型版本无效",error);
    object.insert(QStringLiteral("modelSchemaVersion"), version);
    object.insert(QStringLiteral("initiatedBy"), request.initiatedBy);
    object.insert(QStringLiteral("changeScope"), QStringLiteral("fullNodeRuntime"));
    object.insert(QStringLiteral("requiredCapabilities"), capabilities);
    object.insert(QStringLiteral("modelBytes"), request.projectModelJson.size());
    object.insert(QStringLiteral("projectModelBase64"),
                  QString::fromLatin1(request.projectModelJson.toBase64()));
    const QByteArray encoded = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (encoded.size() > MaximumPrepareBytes)
        return fail(u"PrepareConfig 载荷超限", error);
    *payload = encoded;
    return true;
}

bool ForwardConfigCodec::encodeActivate(const ForwardConfigContext &context,
                                        QByteArray *payload, QString *error)
{
    if (!payload || !validContext(context))
        return fail(u"ActivateConfig 参数无效", error);
    const QByteArray encoded = QJsonDocument(
        baseObject(context, u"ActivateConfig")).toJson(QJsonDocument::Compact);
    if (encoded.size() > MaximumSmallMessageBytes)
        return fail(u"ActivateConfig 载荷超限", error);
    *payload = encoded;
    return true;
}

bool ForwardConfigCodec::decodeResult(QByteArrayView payload,
                                      ForwardConfigResult *result, QString *error)
{
    if (!result || payload.isEmpty() || payload.size() > MaximumSmallMessageBytes)
        return fail(u"ConfigResult 输出或长度无效", error);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(u"ConfigResult 不是有效 JSON 对象", error);
    const QJsonObject object = document.object();
    if (object.size() != 12
        || object.value(QStringLiteral("protocolVersion")) != QStringLiteral("1")
        || object.value(QStringLiteral("schemaVersion")) != 1
        || object.value(QStringLiteral("messageType")) != QStringLiteral("ConfigResult"))
        return fail(u"ConfigResult 版本或字段无效", error);
    ForwardConfigResult decoded;
    if (!decodeId(object.value(QStringLiteral("projectId")), &decoded.context.projectId)
        || !decodeId(object.value(QStringLiteral("nodeId")), &decoded.context.nodeId)
        || !decodeId(object.value(QStringLiteral("instanceId")), &decoded.context.instanceId)
        || !decodeEpoch(object.value(QStringLiteral("sessionEpoch")),
                        &decoded.context.sessionEpoch)
        || !decodeId(object.value(QStringLiteral("publicationId")),
                     &decoded.context.publicationId)
        || !decodeId(object.value(QStringLiteral("targetRevision")),
                     &decoded.context.configRevision))
        return fail(u"ConfigResult 上下文无效", error);
    const QJsonValue phase = object.value(QStringLiteral("phase"));
    if (!phase.isString()) return fail(u"ConfigResult 阶段无效", error);
    if (phase == QStringLiteral("prepared")) decoded.phase = ForwardConfigPhase::Prepared;
    else if (phase == QStringLiteral("applied")) decoded.phase = ForwardConfigPhase::Applied;
    else if (phase == QStringLiteral("rejected")) decoded.phase = ForwardConfigPhase::Rejected;
    else if (phase == QStringLiteral("failed")) decoded.phase = ForwardConfigPhase::Failed;
    else if (phase == QStringLiteral("actualUnknown"))
        decoded.phase = ForwardConfigPhase::ActualUnknown;
    else return fail(u"ConfigResult 阶段无效", error);
    const QJsonValue actual = object.value(QStringLiteral("actualRevision"));
    if (!actual.isNull() && !decodeId(actual, &decoded.actualRevision))
        return fail(u"ConfigResult 实际版本无效", error);
    const QJsonValue code = object.value(QStringLiteral("errorCode"));
    if (!code.isNull()) {
        if (!code.isString() || !validErrorCode(code.toString()))
            return fail(u"ConfigResult 错误码无效", error);
        decoded.errorCode = code.toString();
    }
    const bool success = decoded.phase == ForwardConfigPhase::Prepared
        || decoded.phase == ForwardConfigPhase::Applied;
    if ((success && !decoded.errorCode.isEmpty())
        || (!success && decoded.errorCode.isEmpty())
        || (decoded.phase == ForwardConfigPhase::Applied
            && decoded.actualRevision != decoded.context.configRevision))
        return fail(u"ConfigResult 状态组合无效", error);
    *result = std::move(decoded);
    return true;
}

} // namespace powercommscada::integration::forward_
