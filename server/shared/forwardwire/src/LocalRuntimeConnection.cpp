#include "powercomm/forwardwire/LocalRuntimeConnection.h"

#include <QFileInfo>
#include <QFile>
#include <QDir>
#include <QPointer>
#ifdef Q_OS_UNIX
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace PowerComm::ForwardWire {
LocalRuntimeConnection::LocalRuntimeConnection(QLocalSocket *socket, QObject *parent)
    : QObject(parent), m_socket(socket) {
    Q_ASSERT(socket);
    socket->setParent(this);
    socket->setReadBufferSize(LocalRuntimeFrame::MaximumPayloadBytes + 4);
    connect(socket,&QLocalSocket::readyRead,this,&LocalRuntimeConnection::readAvailable);
    connect(socket,&QLocalSocket::disconnected,this,&LocalRuntimeConnection::closed);
    if (socket->bytesAvailable()) QMetaObject::invokeMethod(this,&LocalRuntimeConnection::readAvailable,Qt::QueuedConnection);
}
bool LocalRuntimeConnection::send(const QJsonObject &message) {
    const auto frame = LocalRuntimeFrame::encode(message);
    if (frame.isEmpty() || m_socket->state() != QLocalSocket::ConnectedState
        || m_socket->bytesToWrite() > MaximumPendingBytes - frame.size()) {
        close(); return false;
    }
    if (m_socket->write(frame) != frame.size()) { close(); return false; }
    return true;
}
void LocalRuntimeConnection::close() { m_socket->abort(); }
void LocalRuntimeConnection::readAvailable() {
    while (m_socket->bytesAvailable() > 0) {
        const auto chunk = m_socket->read(qMin<qint64>(m_socket->bytesAvailable(),64 * 1024));
        if (chunk.isEmpty()) { close(); return; }
        qsizetype position = 0;
        while (position < chunk.size()) {
            qsizetype used = 0;
            const auto state = m_reader.feed(QByteArrayView(chunk).sliced(position),&used);
            position += used;
            if (state == LocalRuntimeFrameReader::Status::Invalid || !used) {
                QPointer<LocalRuntimeConnection> self(this);
                emit protocolError(); if (self) close(); return;
            }
            if (state == LocalRuntimeFrameReader::Status::Ready) {
                const auto frame = m_reader.take(); QPointer<LocalRuntimeConnection> self(this);
                emit message(frame);
                if (!self || m_socket->state() != QLocalSocket::ConnectedState) return;
            }
        }
    }
}

LocalRuntimeListener::LocalRuntimeListener(QObject *parent) : QObject(parent) {
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    m_server.setMaxPendingConnections(1);
    connect(&m_server,&QLocalServer::newConnection,this,[this] {
        auto *socket = m_server.nextPendingConnection();
        if (!socket) return;
        if (m_connection) { socket->abort(); socket->deleteLater(); return; }
        m_connection = new LocalRuntimeConnection(socket,this);
        connect(m_connection,&LocalRuntimeConnection::closed,this,[this] {
            auto *old = m_connection; m_connection = nullptr; old->deleteLater();
        });
        emit connected(m_connection);
    });
}
LocalRuntimeListener::~LocalRuntimeListener() { close(); }
bool LocalRuntimeListener::listen(const QString &path, QString *error) {
    if (!error || m_server.isListening() || m_lock) return false;
    const QFileInfo socketInfo(path), directory(socketInfo.absolutePath());
    const auto permissions = directory.permissions();
    const auto others = QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup
        | QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther;
    if (!socketInfo.isAbsolute() || QDir::cleanPath(path) != path || !directory.isDir() || directory.isSymLink() || socketInfo.isSymLink()
        || directory.canonicalFilePath() != QDir::cleanPath(directory.absoluteFilePath())
        || QFileInfo(path + ".lock").isSymLink()
        || (permissions & others)
#ifdef Q_OS_UNIX
        || directory.ownerId() != uint(geteuid())
#endif
        ) { *error = "local runtime directory is not private"; return false; }
    m_lock = std::make_unique<QLockFile>(path + ".lock"); m_lock->setStaleLockTime(0);
    if (!m_lock->tryLock()) { m_lock.reset(); *error = "local runtime endpoint already owned"; return false; }
    // The lock serializes our own instances. An unrelated live listener must
    // never be unlinked merely because it does not use our lock.
    if (QFileInfo::exists(path)) {
#ifdef Q_OS_UNIX
        struct stat info{};
        const auto encoded = QFile::encodeName(path);
        if (::lstat(encoded.constData(),&info) != 0 || !S_ISSOCK(info.st_mode) || info.st_uid != geteuid()) {
            m_lock.reset(); *error = "existing local runtime endpoint is not a private socket"; return false;
        }
#else
        if (QFileInfo(path).isFile()) { m_lock.reset(); *error = "local runtime endpoint is a file"; return false; }
#endif
        QLocalSocket probe; probe.connectToServer(path);
        if (probe.waitForConnected(200) || !QLocalServer::removeServer(path)) {
            m_lock.reset(); *error = "local runtime endpoint unavailable"; return false;
        }
    }
    if (!m_server.listen(path)) { m_lock.reset(); *error = "cannot listen on local runtime endpoint"; return false; }
    m_path = path; return true;
}
void LocalRuntimeListener::close() {
    if (m_connection) { auto *old = m_connection; m_connection = nullptr; disconnect(old,nullptr,this,nullptr); old->close(); delete old; }
    m_server.close();
    if (!m_path.isEmpty()) { QLocalServer::removeServer(m_path); m_path.clear(); }
    m_lock.reset();
}
}
