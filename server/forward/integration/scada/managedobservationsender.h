#pragma once
#include "forwardhandshake.h"
#include "../../infrastructure/durableobservationqueue.h"
#include <QPointer>
#include <QTimer>
#include <functional>
namespace PowerCommForwarder::Scada {
class ManagedObservationSender final:public QObject {
    Q_OBJECT
public:
    ManagedObservationSender(DurableObservationQueue *,ForwardWelcome,QString project,std::function<bool(QByteArrayView)>,QObject *parent=nullptr);
    bool acknowledge(const QJsonObject &);
    void suspend();
signals:
    void failed();
    void transportSuspended(const QString &reason);
private:
    void pump();void page(const QString &,const QJsonObject &);
    QPointer<DurableObservationQueue> m_queue;ForwardWelcome m_welcome;QString m_project,m_request;QJsonObject m_batch;
    std::function<bool(QByteArrayView)> m_send;QTimer m_deadline;bool m_busy=false,m_deleting=false,m_suspended=false;quint64 m_end=0;
};
}
