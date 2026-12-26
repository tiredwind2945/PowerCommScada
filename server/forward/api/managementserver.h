#pragma once
#include "../application/managementservice.h"
#include "../../web/WebBuildManifest.h"
#include <powercomm/network/NetworkRuntime.h>
#include <QHash>
#include <QHostAddress>
#include <QStringList>
#include <QThread>
#include <QTimer>
#include <functional>
#include <memory>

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
        bool useTls = false;
        std::string certificatePem, privateKeyPem;
    };
    explicit ManagementServer(QObject *parent = nullptr);
    ~ManagementServer() override;
    bool start(Options options, QString *error);
    quint16 port() const;
    void shutdown();
    void probeLiveness(std::function<void()> completed);
signals:
    void stopped();
private:
    using Reply = std::shared_ptr<powercomm::network::Reply>;
    void readRequest(const powercomm::network::HttpRequest &request, const Reply &reply);
    void upgradeEvents(const Reply &reply);
    void dispatch(const Reply &reply, const QString &method, const QString &path,
                  const QJsonObject &body, qint64 bodyBytes, int offset, int limit,
                  const QJsonObject &query);
    void broadcast(const QJsonObject &event);
    void serveStatic(const Reply &reply, const QString &path);

    PowerComm::WebDelivery::WebBuildManifest m_webBuild;
    QByteArray m_token;
    QStringList m_allowedHosts;
    bool m_useTls = false;
    powercomm::network::NetworkRuntime m_network;
    QTimer m_networkMetrics;
    quint64 m_nextClient = 0;
    QHash<quint64, std::shared_ptr<powercomm::network::WebSocket>> m_clients;
    QHash<QString,qint64> m_tickets;
    QHash<QString,Reply> m_eventPages;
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
