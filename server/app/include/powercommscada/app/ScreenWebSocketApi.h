#pragma once
#include "powercommscada/app/RealtimePointSetHttpApi.h"
#include <QObject>
#include <QTimer>
#include <QHash>
#include <QSet>
#include <memory>
namespace powercommscada::transport { class IWebSocketPeer; }
namespace powercommscada::app {
class ScreenHttpApi;
class ScreenWebSocketApi final : public QObject {
public:
    ScreenWebSocketApi(ScreenHttpApi &, RealtimePointSetHttpApi &, QSet<QString> origins, QObject *parent=nullptr);
    bool canAccept(const transport::HttpRequest &) const;
    void accept(const transport::HttpRequest &, transport::IWebSocketPeer *);
    void invalidateScopes(QStringView projectId={});
    qsizetype activeSubscriptions() const {return m_clients.size();}
private:
    struct Client;
    void tick(const std::shared_ptr<Client> &);
    void close(const std::shared_ptr<Client> &);
    ScreenHttpApi &m_screens;
    RealtimePointSetHttpApi &m_points;
    QSet<QString> m_origins;
    QHash<transport::IWebSocketPeer *,std::shared_ptr<Client>> m_clients;
    QTimer m_timer;
};
}
