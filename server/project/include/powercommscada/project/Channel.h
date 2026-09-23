#pragma once

#include <QDateTime>
#include <QString>
#include <QStringView>

namespace powercommscada::project {

enum class ChannelRole { Acquisition, Forward, Bidirectional };

/// 草稿中的通道公共元数据；协议参数和 SecretRef 后续由能力契约单独定义。
struct Channel
{
    QString projectId;
    QString revisionId;
    QString channelId;
    QString nodeId;
    ChannelRole role = ChannelRole::Acquisition;
    QString protocolId;
    bool enabled = false;
    quint64 rowVersion = 1;
    QDateTime createdAtUtc;
    QDateTime updatedAtUtc;

    bool operator==(const Channel &other) const;
};

QString channelRoleName(ChannelRole role);
bool parseChannelRole(QStringView text, ChannelRole *role);
bool validateChannel(const Channel &channel, QString *error = nullptr);

}  // namespace powercommscada::project
