#pragma once
#include "../../infrastructure/durableprotocolqueue.h"
#include <powercomm/app/runtime/projectruntime.h>
#include <QTimer>
#include <QHash>
namespace PowerCommForwarder::Scada {
class ProtocolEventCollector final:public QObject {
    Q_OBJECT
public:
    explicit ProtocolEventCollector(PowerComm::App::ProjectRuntime *,QObject *parent=nullptr);
    void setQueue(DurableProtocolQueue *);
    void setContext(QString project,QString node,QString revision);
    void transport(QString phase,QString reason="none");
    QJsonObject status()const;
private:
    void capture(QString channel,quint64 generation,QString kind,QString phase,QString reason="none",QString request={},QString effect="none",QString evidence="state_observed",QString command={});
    QString protocol(const QString &)const;
    PowerComm::App::ProjectRuntime *m_runtime;
    DurableProtocolQueue *m_queue=nullptr;
    QString m_source,m_project,m_node,m_revision;
    quint64 m_sequence=0,m_lost=0;
    QMetaObject::Connection m_failure;
    QTimer m_retry;
    QHash<QString,PowerComm::App::ChannelState> m_states;
    QHash<QString,quint64> m_generations;
};
}
