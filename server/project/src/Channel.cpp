#include "powercommscada/project/Channel.h"

#include <QRegularExpression>

namespace powercommscada::project {

bool Channel::operator==(const Channel &other) const
{
    return projectId == other.projectId && revisionId == other.revisionId
        && channelId == other.channelId && nodeId == other.nodeId
        && role == other.role && protocolId == other.protocolId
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

bool validateChannel(const Channel &channel, QString *error)
{
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(channel.projectId).hasMatch()
        || !idPattern.match(channel.revisionId).hasMatch()
        || !idPattern.match(channel.channelId).hasMatch()
        || !idPattern.match(channel.nodeId).hasMatch()
        || !idPattern.match(channel.protocolId).hasMatch()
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
