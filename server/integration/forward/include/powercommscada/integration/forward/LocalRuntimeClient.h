#pragma once

#include <powercomm/forwardwire/LocalRuntimeFrame.h>
#include <QLocalSocket>
#include <QJsonArray>
#include <QString>

namespace powercommscada::integration::forward_ {

// Blocking, bounded interface for a dedicated worker thread, never the Web or
// protocol thread. After an uncertain result callers must reconnect and query.
class LocalRuntimeClient final {
public:
    struct Result {
        bool ok = false;
        bool unknown = false;
        QString code, state, instanceId, configSha256;
        qint64 generation = 0;
        QString error;
        QJsonArray points;
        QString streamEpoch;
        quint64 nextSequence=0, droppedEvents=0;
        QJsonArray channels;
        quint64 soeRetained=0, soeDropped=0, pointDropped=0, soeRejected=0;
        QString soeEpoch;
        quint64 soeFirst=0,soeNext=0;
        QJsonObject controlContext, soeContinuity;
    };
    explicit LocalRuntimeClient(QString path);
    bool connectToRuntime(QString *error);
    void disconnect();
    bool connected() const { return m_socket.state() == QLocalSocket::ConnectedState; }
    Result status();
    Result prepare(qint64 generation, const QByteArray &configSha256, const QByteArray &model);
    Result stop();
    Result activate(qint64 generation, const QByteArray &configSha256);
    Result reloadControl(qint64 generation,const QByteArray &hash,qint64 routeGeneration);
    Result readPoints(const QStringList &pointIds);
    Result readChanges(const QString &streamEpoch,quint64 afterSequence);
    Result readSoe(const QString &streamEpoch,quint64 afterSequence);
    Result readChannels(const QStringList &channelIds);
    // A context proof for the current monitoring instance, never permission to send.
    Result readControlPreflight(qint64 generation,QByteArrayView configSha256,
        QStringView channelId,QStringView pointId,QStringView bindingId,quint16 commonAddress);
private:
    Result request(QJsonObject body, int timeoutMs);
    Result readJournal(const QString &type,const QString &epoch,quint64 after);
    Result uncertain(const QString &code);
    QString m_path, m_clientId, m_runtimeId;
    QLocalSocket m_socket;
    PowerComm::ForwardWire::LocalRuntimeFrameReader m_reader;
};
}
