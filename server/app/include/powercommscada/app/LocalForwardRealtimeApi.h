#pragma once
#include "powercommscada/app/LocalForwardHttpApi.h"
#include "powercommscada/transport/IWebSocketPeer.h"
#include <QHash>
#include <QPointer>
#include <QTimer>
#include <memory>

namespace powercommscada::app {
// Each subscription has an independent cursor into Forward's bounded in-memory
// journal. Overflow or a new runtime epoch forces an explicit fresh snapshot.
class LocalForwardRealtimeApi final : public QObject {
public:
    LocalForwardRealtimeApi(LocalForwardHttpApi &, AuthenticationHttpPolicy, QObject *parent=nullptr);
    bool canAccept(const transport::HttpRequest &) const;
    void accept(const transport::HttpRequest &,transport::IWebSocketPeer *);
private:
    struct Client;
    void refresh(const std::shared_ptr<Client> &);
    bool send(const std::shared_ptr<Client> &,const QJsonObject &);
    LocalForwardHttpApi &m_http;
    AuthenticationHttpPolicy m_policy;
    QTimer m_timer;
    QHash<transport::IWebSocketPeer *,std::shared_ptr<Client>> m_clients;
    qsizetype m_nextClient=0;
};
}
