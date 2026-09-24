#pragma once

#include <QDateTime>
#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <QStringView>

#include <optional>

namespace powercommscada::project {

enum class ChannelRole { Acquisition, Forward, Bidirectional };

struct Iec104ClientSettings
{
    QString remoteAddress;
    quint16 port = 2404;
    QString localAddress;
    quint16 commonAddress = 1;
    QString stationTimeZone;
    bool autoReconnect = true;
    int reconnectIntervalMs = 5000;
    bool automaticGeneralInterrogation = true;

    bool operator==(const Iec104ClientSettings &other) const;
    bool operator!=(const Iec104ClientSettings &other) const
    { return !(*this == other); }
};

/// 草稿中的通道公共元数据与首个类型化协议参数；其他协议参数暂不支持。
struct Channel
{
    QString projectId;
    QString revisionId;
    QString channelId;
    QString nodeId;
    ChannelRole role = ChannelRole::Acquisition;
    QString protocolId;
    std::optional<Iec104ClientSettings> iec104Client;
    bool enabled = false;
    quint64 rowVersion = 1;
    QDateTime createdAtUtc;
    QDateTime updatedAtUtc;

    bool operator==(const Channel &other) const;
};

QString channelRoleName(ChannelRole role);
bool parseChannelRole(QStringView text, ChannelRole *role);
bool validateIec104ClientSettings(const Iec104ClientSettings &settings,
                                  QString *error = nullptr);
QByteArray encodeIec104ClientSettings(const Iec104ClientSettings &settings);
bool decodeIec104ClientSettings(QByteArrayView payload,
                                Iec104ClientSettings *settings,
                                QString *error = nullptr);
bool validateChannel(const Channel &channel, QString *error = nullptr);

}  // namespace powercommscada::project
