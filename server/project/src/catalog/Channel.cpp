#include "powercommscada/project/Channel.h"

#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>

namespace powercommscada::project {

bool Iec104ClientSettings::operator==(const Iec104ClientSettings &other) const
{
    return remoteAddress == other.remoteAddress && port == other.port
        && localAddress == other.localAddress
        && commonAddress == other.commonAddress
        && stationTimeZone == other.stationTimeZone
        && autoReconnect == other.autoReconnect
        && reconnectIntervalMs == other.reconnectIntervalMs
        && automaticGeneralInterrogation == other.automaticGeneralInterrogation;
}

bool Channel::operator==(const Channel &other) const
{
    return projectId == other.projectId && revisionId == other.revisionId
        && channelId == other.channelId && nodeId == other.nodeId
        && role == other.role && protocolId == other.protocolId
        && iec104Client == other.iec104Client
        && enabled == other.enabled && rowVersion == other.rowVersion
        && createdAtUtc == other.createdAtUtc && updatedAtUtc == other.updatedAtUtc;
}

QString channelRoleName(ChannelRole role)
{
    switch (role) {
    case ChannelRole::Acquisition: return QStringLiteral("acquisition");
    case ChannelRole::Forward: return QStringLiteral("forward");
    case ChannelRole::Bidirectional: return QStringLiteral("bidirectional");
    }
    return {};
}

bool parseChannelRole(QStringView text, ChannelRole *role)
{
    if (!role) return false;
    for (const auto candidate : {ChannelRole::Acquisition,
                                 ChannelRole::Forward,
                                 ChannelRole::Bidirectional}) {
        if (text == channelRoleName(candidate)) {
            *role = candidate;
            return true;
        }
    }
    return false;
}

bool validateIec104ClientSettings(const Iec104ClientSettings &settings,
                                  QString *error)
{
    QHostAddress remote;
    QHostAddress local;
    if (settings.remoteAddress.size() > 128
        || !remote.setAddress(settings.remoteAddress)
        || settings.port == 0 || settings.commonAddress == 0
        || settings.localAddress.size() > 128
        || (!settings.localAddress.isEmpty()
            && !local.setAddress(settings.localAddress))
        || settings.stationTimeZone.size() > 128
        || (!settings.stationTimeZone.isEmpty()
            && !QTimeZone(settings.stationTimeZone.toUtf8()).isValid())
        || settings.reconnectIntervalMs < 1
        || settings.reconnectIntervalMs > 3600000) {
        if (error) *error = QStringLiteral("IEC 104 Client 地址、端口、时区或重连参数无效");
        return false;
    }
    return true;
}

QByteArray encodeIec104ClientSettings(const Iec104ClientSettings &settings)
{
    if (!validateIec104ClientSettings(settings)) return {};
    return QJsonDocument(QJsonObject{
        {QStringLiteral("schemaVersion"), 1},
        {QStringLiteral("configType"), QStringLiteral("iec104Client")},
        {QStringLiteral("remoteAddress"), settings.remoteAddress},
        {QStringLiteral("port"), static_cast<int>(settings.port)},
        {QStringLiteral("localAddress"), settings.localAddress},
        {QStringLiteral("commonAddress"), static_cast<int>(settings.commonAddress)},
        {QStringLiteral("stationTimeZone"), settings.stationTimeZone},
        {QStringLiteral("autoReconnect"), settings.autoReconnect},
        {QStringLiteral("reconnectIntervalMs"), settings.reconnectIntervalMs},
        {QStringLiteral("automaticGeneralInterrogation"),
         settings.automaticGeneralInterrogation},
    }).toJson(QJsonDocument::Compact);
}

bool decodeIec104ClientSettings(QByteArrayView payload,
                                Iec104ClientSettings *settings, QString *error)
{
    if (!settings || payload.isEmpty() || payload.size() > 4096) {
        if (error) *error = QStringLiteral("IEC 104 Client 参数为空或超限");
        return false;
    }
    const QJsonDocument document = QJsonDocument::fromJson(payload.toByteArray());
    if (!document.isObject()) {
        if (error) *error = QStringLiteral("IEC 104 Client 参数不是 JSON 对象");
        return false;
    }
    const QJsonObject object = document.object();
    static const QSet<QString> keys{
        QStringLiteral("schemaVersion"), QStringLiteral("configType"),
        QStringLiteral("remoteAddress"), QStringLiteral("port"),
        QStringLiteral("localAddress"), QStringLiteral("commonAddress"),
        QStringLiteral("stationTimeZone"), QStringLiteral("autoReconnect"),
        QStringLiteral("reconnectIntervalMs"),
        QStringLiteral("automaticGeneralInterrogation")};
    if (object.size() != keys.size()
        || object.value(QStringLiteral("schemaVersion")).toInt() != 1
        || object.value(QStringLiteral("configType")).toString()
               != QStringLiteral("iec104Client")
        || !object.value(QStringLiteral("remoteAddress")).isString()
        || !object.value(QStringLiteral("localAddress")).isString()
        || !object.value(QStringLiteral("stationTimeZone")).isString()
        || !object.value(QStringLiteral("autoReconnect")).isBool()
        || !object.value(QStringLiteral("automaticGeneralInterrogation")).isBool()) {
        if (error) *error = QStringLiteral("IEC 104 Client 参数字段或版本无效");
        return false;
    }
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (!keys.contains(it.key())) {
            if (error) *error = QStringLiteral("IEC 104 Client 参数含未知字段");
            return false;
        }
    }
    const auto port = object.value(QStringLiteral("port")).toInteger(-1);
    const auto commonAddress =
        object.value(QStringLiteral("commonAddress")).toInteger(-1);
    const auto reconnect =
        object.value(QStringLiteral("reconnectIntervalMs")).toInteger(-1);
    if (port < 1 || port > 65535 || commonAddress < 1
        || commonAddress > 65535 || reconnect < 1 || reconnect > 3600000) {
        if (error) *error = QStringLiteral("IEC 104 Client 数值字段无效");
        return false;
    }
    Iec104ClientSettings result;
    result.remoteAddress = object.value(QStringLiteral("remoteAddress")).toString();
    result.port = static_cast<quint16>(port);
    result.localAddress = object.value(QStringLiteral("localAddress")).toString();
    result.commonAddress = static_cast<quint16>(commonAddress);
    result.stationTimeZone = object.value(QStringLiteral("stationTimeZone")).toString();
    result.autoReconnect = object.value(QStringLiteral("autoReconnect")).toBool();
    result.reconnectIntervalMs = static_cast<int>(reconnect);
    result.automaticGeneralInterrogation = object.value(
        QStringLiteral("automaticGeneralInterrogation")).toBool();
    if (!validateIec104ClientSettings(result, error)) return false;
    *settings = std::move(result);
    return true;
}

bool validateChannel(const Channel &channel, QString *error)
{
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(channel.projectId).hasMatch()
        || !idPattern.match(channel.revisionId).hasMatch()
        || !idPattern.match(channel.channelId).hasMatch()
        || !idPattern.match(channel.nodeId).hasMatch()
        || !idPattern.match(channel.protocolId).hasMatch()
        || (channel.iec104Client
            && (channel.protocolId != QStringLiteral("iec104")
                || !validateIec104ClientSettings(*channel.iec104Client)))
        || channelRoleName(channel.role).isEmpty()
        || (channel.enabled && channel.nodeId == QStringLiteral("unassigned"))
        || channel.rowVersion == 0
        || (channel.createdAtUtc.isValid() != channel.updatedAtUtc.isValid())
        || (channel.createdAtUtc.isValid()
            && (channel.createdAtUtc.timeSpec() != Qt::UTC
                || channel.updatedAtUtc.timeSpec() != Qt::UTC
                || channel.updatedAtUtc < channel.createdAtUtc))) {
        if (error) *error = QStringLiteral("通道身份、角色、协议、版本或时间无效");
        return false;
    }
    return true;
}

}  // namespace powercommscada::project
