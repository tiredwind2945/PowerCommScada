#include "powercommscada/integration/forward/ForwardHello.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>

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

bool decodeSet(const QJsonValue &value, qsizetype maximum, QSet<QString> *output)
{
    if (!value.isArray()) return false;
    const QJsonArray array = value.toArray();
    if (array.size() > maximum) return false;
    for (const QJsonValue &entry : array) {
        QString item;
        if (!decodeId(entry, &item) || output->contains(item)) return false;
        output->insert(std::move(item));
    }
    return true;
}

bool validSet(const QSet<QString> &values)
{
    for (const QString &value : values)
        if (!stableId(value)) return false;
    return true;
}

bool containsAll(const QSet<QString> &available, const QSet<QString> &required)
{
    for (const QString &item : required)
        if (!available.contains(item)) return false;
    return true;
}

}  // namespace

bool ForwardHelloCodec::decode(QByteArrayView payload, ForwardHello *hello,
                               QString *error)
{
    if (!hello || payload.isEmpty() || payload.size() > MaximumPayloadBytes)
        return fail(u"Forward 握手输出或长度无效", error);
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(
        payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(u"Forward 握手不是有效 JSON 对象", error);
    const QJsonObject object = document.object();
    if (object.size() != 12
        || object.value(QStringLiteral("protocolVersion")) != QStringLiteral("1")
        || object.value(QStringLiteral("schemaVersion")) != 1
        || object.value(QStringLiteral("messageType")) != QStringLiteral("ForwardHello")) {
        return fail(u"Forward 握手版本、消息类型或字段无效", error);
    }

    ForwardHello result;
    if (!decodeId(object.value(QStringLiteral("nodeId")), &result.nodeId)
        || !decodeId(object.value(QStringLiteral("instanceId")), &result.instanceId)
        || !decodeId(object.value(QStringLiteral("machineIdentityId")),
                     &result.machineIdentityId)) {
        return fail(u"Forward 握手节点或机器身份声明无效", error);
    }
    const QJsonValue mode = object.value(QStringLiteral("mode"));
    if (!mode.isString()) return fail(u"Forward 握手模式无效", error);
    if (mode.toString() == QStringLiteral("managed"))
        result.mode = ForwardMode::Managed;
    else if (mode.toString() == QStringLiteral("independent"))
        result.mode = ForwardMode::Independent;
    else
        return fail(u"Forward 握手模式无效", error);

    const QJsonValue config = object.value(QStringLiteral("appliedConfigRevision"));
    if (!config.isNull()
        && !decodeId(config, &result.appliedConfigRevision)) {
        return fail(u"Forward 握手配置修订无效", error);
    }
    const QJsonValue batchBytes = object.value(QStringLiteral("maxBatchBytes"));
    if (!batchBytes.isDouble()
        || batchBytes.toDouble() < 1
        || batchBytes.toDouble() > MaximumBatchBytes
        || std::floor(batchBytes.toDouble()) != batchBytes.toDouble()) {
        return fail(u"Forward 握手批次容量无效", error);
    }
    result.maxBatchBytes = static_cast<int>(batchBytes.toDouble());
    if (!decodeSet(object.value(QStringLiteral("capabilities")), 32,
                   &result.capabilities)
        || !decodeSet(object.value(QStringLiteral("supportedValueKinds")), 32,
                      &result.supportedValueKinds)
        || !decodeSet(object.value(QStringLiteral("sourceProtocols")), 64,
                      &result.sourceProtocols)) {
        return fail(u"Forward 握手能力、值类型或协议列表无效", error);
    }
    *hello = std::move(result);
    return true;
}

ForwardHelloAdmissionResult ForwardHelloAdmission::evaluate(
    const ForwardHello &hello, QStringView authenticatedMachineIdentityId,
    const std::optional<RegisteredForwardNode> &registration,
    const QSet<QString> &requiredCapabilities,
    const QSet<QString> &requiredValueKinds,
    const QSet<QString> &requiredSourceProtocols)
{
    using Outcome = ForwardHelloAdmissionOutcome;
    if (!stableId(hello.nodeId) || !stableId(hello.instanceId)
        || !stableId(hello.machineIdentityId)
        || (!hello.appliedConfigRevision.isEmpty()
            && !stableId(hello.appliedConfigRevision))
        || hello.maxBatchBytes < 1
        || hello.maxBatchBytes > ForwardHelloCodec::MaximumBatchBytes
        || !validSet(hello.capabilities)
        || !validSet(hello.supportedValueKinds)
        || !validSet(hello.sourceProtocols)
        || !validSet(requiredCapabilities)
        || !validSet(requiredValueKinds)
        || !validSet(requiredSourceProtocols)) {
        return {Outcome::InvalidHello, {}, 0};
    }
    if (!stableId(authenticatedMachineIdentityId))
        return {Outcome::Unauthenticated, {}, 0};
    if (hello.machineIdentityId != authenticatedMachineIdentityId)
        return {Outcome::IdentityMismatch, {}, 0};
    if (!registration)
        return {Outcome::RegistrationRequired, {}, 0};
    if (registration->nodeId != hello.nodeId
        || registration->machineIdentityId != authenticatedMachineIdentityId) {
        return {Outcome::IdentityMismatch, {}, 0};
    }
    if (!registration->enabled || !registration->managed
        || hello.mode != ForwardMode::Managed
        || registration->projectIds.isEmpty()
        || !validSet(registration->projectIds)) {
        return {Outcome::DisabledOrUnmanaged, {}, 0};
    }
    if (!containsAll(hello.capabilities, requiredCapabilities)
        || !containsAll(hello.supportedValueKinds, requiredValueKinds)
        || !containsAll(hello.sourceProtocols, requiredSourceProtocols)) {
        return {Outcome::CapabilityMismatch, {}, 0};
    }
    return {Outcome::EligibleForSession, registration->projectIds,
            std::min(hello.maxBatchBytes, ForwardHelloCodec::MaximumBatchBytes)};
}

}  // namespace powercommscada::integration::forward_
