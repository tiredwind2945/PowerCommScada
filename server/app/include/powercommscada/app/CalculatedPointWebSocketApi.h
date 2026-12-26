#pragma once
#include "powercommscada/app/CalculationHttpApi.h"
#include "powercommscada/transport/IWebSocketPeer.h"
#include <QHash>
#include <QPointer>
#include <QTimer>
namespace powercommscada::app {
class CalculatedPointWebSocketApi final : public QObject {
    Q_OBJECT
public:
    static constexpr qsizetype MaximumClients=32;
    static constexpr qint64 MaximumQueuedBytes=1024*1024;
    CalculatedPointWebSocketApi(CalculationHttpApi &,CalculationRuntime &,QSet<QString>,QObject *parent=nullptr);
    bool canAccept(const transport::HttpRequest &) const;
    void accept(const transport::HttpRequest &,transport::IWebSocketPeer *);
    bool canAcceptSet(const transport::HttpRequest &) const;
    void acceptSet(const transport::HttpRequest &,transport::IWebSocketPeer *);
    void invalidateScopes(QStringView projectId={});
private:
    struct Client {QPointer<transport::IWebSocketPeer> peer;transport::HttpRequest request;QString project,point;QStringList points;QSet<QString> pointSet;QByteArray prior;bool pending=false,dirty=true,resync=false;quint64 generation=0;};
    void refresh(const std::shared_ptr<Client> &);
    CalculationHttpApi &m_http;
    QSet<QString> m_origins;
    QHash<transport::IWebSocketPeer *,std::shared_ptr<Client>> m_clients;
    QTimer m_flush,m_recheck;
};
}
