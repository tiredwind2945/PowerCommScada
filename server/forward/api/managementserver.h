#pragma once
#include "../application/managementservice.h"
#include "../../web/WebBuildManifest.h"
#include <QHash>
#include <QHostAddress>
#include <QPointer>
#include <QSet>
#include <QTcpServer>
#include <QThread>
#include <QWebSocketServer>
#include <QSslConfiguration>
#include <memory>
#include <functional>

namespace PowerCommForwarder {
class ManagementServer final : public QObject {
    Q_OBJECT
public:
    struct Options {
        QHostAddress address = QHostAddress::LocalHost;
        quint16 port = 8080;
        QString dataDirectory;
        QString webRoot;
        QString tokenFile;
        QString hostname;
        QSslConfiguration tls;
        bool useTls = false;
    };
    explicit ManagementServer(QObject *parent = nullptr);
    ~ManagementServer() override;
    bool start(const Options &options, QString *error);
    quint16 port() const;
    void shutdown();
    void probeLiveness(std::function<void()> completed);
signals:
    void stopped();
private:
    void acceptConnections();
    void readRequest(QTcpSocket *socket);
    void respond(QTcpSocket *socket, int status, const QByteArray &body,
                 const QByteArray &type = "application/json; charset=utf-8", bool head = false,
                 const QByteArray &cache = "no-store");
    void error(QTcpSocket *socket,int status,const QString &code,const QString &message,const QString &resource={});
    void dispatch(QTcpSocket *socket,const QString &method,const QString &path,const QJsonObject &body,int offset,int limit,const QJsonObject &query = {});
    void broadcast(const QJsonObject &event);
    void serveStatic(QTcpSocket *socket,const QString &path,bool head);
    Options m_options;
    PowerComm::WebDelivery::WebBuildManifest m_webBuild;
    QByteArray m_token;
    std::unique_ptr<QTcpServer> m_listener;
    QWebSocketServer m_websockets;
    QSet<QTcpSocket *> m_sockets;
    QSet<QWebSocket *> m_clients;
    QHash<QString,qint64> m_tickets;
    QHash<QString,QPointer<QTcpSocket>> m_eventPages;
    QThread m_worker;
    QObject *m_workerContext=nullptr;
    ManagementService *m_service=nullptr;
    qint64 m_rateSecond=0;
    int m_rateCount=0;
    int m_pendingRequests=0;
    qint64 m_pendingBytes=0;
    bool m_closing=false;
};
}
