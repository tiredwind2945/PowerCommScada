#include "configpublication.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>

#include <cmath>
#include <utility>

namespace PowerCommForwarder::Scada {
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

bool decodeEpoch(const QJsonValue &value, quint64 *output)
{
    static const QRegularExpression positiveDecimal(QStringLiteral("^[1-9][0-9]*$"));
    if (!value.isString() || !positiveDecimal.match(value.toString()).hasMatch())
        return false;
    bool converted = false;
    *output = value.toString().toULongLong(&converted);
    return converted;
}

bool validHash(const QByteArray &hash)
{
    static const QRegularExpression pattern(QStringLiteral("^[0-9a-f]{64}$"));
    return pattern.match(QString::fromLatin1(hash)).hasMatch();
}

bool decodeContext(const QJsonObject &object, ConfigContext *context)
{
    if (!decodeId(object.value(QStringLiteral("projectId")), &context->projectId)
        || !decodeId(object.value(QStringLiteral("nodeId")), &context->nodeId)
        || !decodeId(object.value(QStringLiteral("instanceId")), &context->instanceId)
        || !decodeEpoch(object.value(QStringLiteral("sessionEpoch")),
                        &context->sessionEpoch)
        || !decodeId(object.value(QStringLiteral("publicationId")),
                     &context->publicationId)
        || !decodeId(object.value(QStringLiteral("configRevision")),
                     &context->configRevision)) return false;
    const QJsonValue hash = object.value(QStringLiteral("modelSha256"));
    if (!hash.isString()) return false;
    context->modelSha256 = hash.toString().toLatin1();
    return validHash(context->modelSha256);
}

bool validContext(const ConfigContext &context)
{
    return stableId(context.projectId) && stableId(context.nodeId)
        && stableId(context.instanceId) && context.sessionEpoch > 0
        && stableId(context.publicationId) && stableId(context.configRevision)
        && validHash(context.modelSha256);
}

bool parseObject(QByteArrayView payload, qsizetype maximum,
                 QJsonObject *object, QString *error)
{
    if (payload.isEmpty() || payload.size() > maximum)
        return fail(u"配置消息长度无效", error);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(u"配置消息不是有效 JSON 对象", error);
    *object = document.object();
    return true;
}

bool versioned(const QJsonObject &object, QStringView messageType)
{
    return object.value(QStringLiteral("protocolVersion")) == QStringLiteral("1")
        && object.value(QStringLiteral("schemaVersion")) == 1
        && object.value(QStringLiteral("messageType")) == messageType.toString();
}

QString phaseName(ConfigPhase phase)
{
    switch (phase) {
    case ConfigPhase::Prepared: return QStringLiteral("prepared");
    case ConfigPhase::Applied: return QStringLiteral("applied");
    case ConfigPhase::Rejected: return QStringLiteral("rejected");
    case ConfigPhase::Failed: return QStringLiteral("failed");
    case ConfigPhase::ActualUnknown: return QStringLiteral("actualUnknown");
    }
    return {};
}

bool validErrorCode(QStringView code)
{
    return code == u"INVALID_CONFIG" || code == u"REVISION_CONFLICT"
        || code == u"STALE_SESSION" || code == u"NOT_PREPARED"
        || code == u"ACTIVATION_FAILED" || code == u"UNSUPPORTED_OPERATION"
        || code == u"ACTUAL_UNKNOWN";
}

} // namespace

bool ConfigPublicationCodec::decodePrepare(QByteArrayView payload,
                                           PrepareConfig *request, QString *error)
{
    if (!request) return fail(u"PrepareConfig 输出无效", error);
    QJsonObject object;
    if (!parseObject(payload, MaximumPrepareBytes, &object, error)) return false;
    if (object.size() != 17 || !versioned(object, u"PrepareConfig"))
        return fail(u"PrepareConfig 版本或字段无效", error);
    PrepareConfig decoded;
    if (!decodeContext(object, &decoded.context))
        return fail(u"PrepareConfig 上下文无效", error);
    const QJsonValue expected = object.value(QStringLiteral("expectedActualRevision"));
    if (!expected.isNull() && !decodeId(expected, &decoded.expectedActualRevision))
        return fail(u"PrepareConfig 当前版本条件无效", error);
    if (!decodeId(object.value(QStringLiteral("initiatedBy")), &decoded.initiatedBy)
        || object.value(QStringLiteral("changeScope"))
               != QStringLiteral("fullNodeRuntime"))
        return fail(u"PrepareConfig 发起者或范围无效", error);
    const QJsonValue required = object.value(QStringLiteral("requiredCapabilities"));
    if (!required.isArray() || required.toArray().size() > 32)
        return fail(u"PrepareConfig 能力要求无效", error);
    for (const QJsonValue &entry : required.toArray()) {
        QString capability;
        if (!decodeId(entry, &capability)
            || decoded.requiredCapabilities.contains(capability))
            return fail(u"PrepareConfig 能力要求无效", error);
        decoded.requiredCapabilities.insert(capability);
    }
    if (object.value(QStringLiteral("modelSchemaVersion")) != 6 && object.value(QStringLiteral("modelSchemaVersion")) != 7)
        return fail(u"PrepareConfig 运行模型版本无效", error);
    const QJsonValue count = object.value(QStringLiteral("modelBytes"));
    if (!count.isDouble() || count.toDouble() < 1
        || count.toDouble() > MaximumModelBytes
        || std::floor(count.toDouble()) != count.toDouble())
        return fail(u"PrepareConfig 模型长度无效", error);
    const QJsonValue encoded = object.value(QStringLiteral("projectModelBase64"));
    if (!encoded.isString() || encoded.toString().size() > ((MaximumModelBytes + 2) / 3) * 4)
        return fail(u"PrepareConfig 模型编码无效", error);
    const QByteArray base64 = encoded.toString().toLatin1();
    const auto decodedBase64 = QByteArray::fromBase64Encoding(
        base64, QByteArray::AbortOnBase64DecodingErrors);
    if (!decodedBase64 || decodedBase64.decoded.toBase64() != base64
        || decodedBase64.decoded.size() != qsizetype(count.toDouble())
        || QCryptographicHash::hash(decodedBase64.decoded,
                                    QCryptographicHash::Sha256).toHex()
               != decoded.context.modelSha256)
        return fail(u"PrepareConfig 模型摘要或长度无效", error);
    decoded.projectModelJson = decodedBase64.decoded;
    const auto modelVersion=QJsonDocument::fromJson(decoded.projectModelJson).object().value("schemaVersion");
    if(!modelVersion.isUndefined() && modelVersion!=object.value("modelSchemaVersion"))return fail(u"PrepareConfig 模型版本不一致",error);
    *request = std::move(decoded);
    return true;
}

bool ConfigPublicationCodec::decodeActivate(QByteArrayView payload,
                                            ActivateConfig *request, QString *error)
{
    if (!request) return fail(u"ActivateConfig 输出无效", error);
    QJsonObject object;
    if (!parseObject(payload, MaximumSmallMessageBytes, &object, error)) return false;
    if (object.size() != 10 || !versioned(object, u"ActivateConfig"))
        return fail(u"ActivateConfig 版本或字段无效", error);
    ActivateConfig decoded;
    if (!decodeContext(object, &decoded.context))
        return fail(u"ActivateConfig 上下文无效", error);
    *request = std::move(decoded);
    return true;
}

bool ConfigPublicationCodec::encodeResult(const ConfigResult &result,
                                          QByteArray *payload, QString *error)
{
    if (!payload || !validContext(result.context)
        || (!result.actualRevision.isEmpty() && !stableId(result.actualRevision)))
        return fail(u"ConfigResult 上下文无效", error);
    const bool success = result.phase == ConfigPhase::Prepared
        || result.phase == ConfigPhase::Applied;
    if ((success && !result.errorCode.isEmpty())
        || (!success && !validErrorCode(result.errorCode))
        || (result.phase == ConfigPhase::Applied
            && result.actualRevision != result.context.configRevision))
        return fail(u"ConfigResult 状态无效", error);
    const QJsonObject object{
        {QStringLiteral("protocolVersion"), QStringLiteral("1")},
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("messageType"), QStringLiteral("ConfigResult")},
        {QStringLiteral("projectId"), result.context.projectId},
        {QStringLiteral("nodeId"), result.context.nodeId},
        {QStringLiteral("instanceId"), result.context.instanceId},
        {QStringLiteral("sessionEpoch"), QString::number(result.context.sessionEpoch)},
        {QStringLiteral("publicationId"), result.context.publicationId},
        {QStringLiteral("targetRevision"), result.context.configRevision},
        {QStringLiteral("phase"), phaseName(result.phase)},
        {QStringLiteral("actualRevision"), result.actualRevision.isEmpty()
            ? QJsonValue(QJsonValue::Null) : QJsonValue(result.actualRevision)},
        {QStringLiteral("errorCode"), result.errorCode.isEmpty()
            ? QJsonValue(QJsonValue::Null) : QJsonValue(result.errorCode)},
    };
    const QByteArray encoded = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (encoded.size() > MaximumSmallMessageBytes)
        return fail(u"ConfigResult 载荷超限", error);
    *payload = encoded;
    return true;
}

bool ConfigPublicationCodec::matchesWelcome(
    const ConfigContext &context, const ForwardWelcome &trustedWelcome)
{
    return validContext(context)
        && context.nodeId == trustedWelcome.nodeId
        && context.instanceId == trustedWelcome.instanceId
        && context.sessionEpoch == trustedWelcome.sessionEpoch
        && trustedWelcome.expectedConfigRevisions.contains(context.projectId);
}

bool ConfigPublicationCodec::samePublication(const ConfigContext &left,
                                             const ConfigContext &right)
{
    return left.projectId == right.projectId && left.nodeId == right.nodeId
        && left.instanceId == right.instanceId
        && left.sessionEpoch == right.sessionEpoch
        && left.publicationId == right.publicationId
        && left.configRevision == right.configRevision
        && left.modelSha256 == right.modelSha256;
}

} // namespace PowerCommForwarder::Scada
