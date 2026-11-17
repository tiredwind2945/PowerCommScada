#pragma once

#include "powercomm/forwardwire/LocalRuntimeFrame.h"
#include <QLocalServer>
#include <QLocalSocket>
#include <QLockFile>
#include <QObject>
#include <memory>

namespace PowerComm::ForwardWire {

// One accepted socket, owned by this object. Frames are bounded; a slow peer
// is disconnected instead of allowing output to grow without bound.
class LocalRuntimeConnection final : public QObject {
    Q_OBJECT
public:
    static constexpr qint64 MaximumPendingBytes = 2 * 1024 * 1024;
    explicit LocalRuntimeConnection(QLocalSocket *socket, QObject *parent = nullptr);
    bool send(const QJsonObject &message);
    void close();
signals:
    void message(const QJsonObject &message);
    void closed();
    void protocolError();
private:
    void readAvailable();
    QLocalSocket *m_socket;
    LocalRuntimeFrameReader m_reader;
};

// Owns a private user-only endpoint and a runtime-directory writer lock.
// The lock prevents two instances from removing each other's socket on restart.
class LocalRuntimeListener final : public QObject {
    Q_OBJECT
public:
    explicit LocalRuntimeListener(QObject *parent = nullptr);
    ~LocalRuntimeListener() override;
    bool listen(const QString &absoluteSocketPath, QString *error);
    void close();
signals:
    void connected(PowerComm::ForwardWire::LocalRuntimeConnection *connection);
private:
    QLocalServer m_server;
    std::unique_ptr<QLockFile> m_lock;
    LocalRuntimeConnection *m_connection = nullptr;
    QString m_path;
};
}
