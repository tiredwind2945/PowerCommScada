#pragma once
#include "forwardhandshake.h"
#include "../../infrastructure/durableobservationqueue.h"
#include <QPointer>
#include <QTimer>
#include <QDeadlineTimer>
#include <functional>
namespace PowerCommForwarder::Scada {
class ManagedObservationSender final:public QObject {
    Q_OBJECT
public:
    ManagedObservationSender(DurableObservationQueue *,ForwardWelcome,QString project,std::function<bool(QByteArrayView)>,QObject *parent=nullptr);
    bool acknowledge(const QJsonObject &);
    bool defer(const QJsonObject &);
    void suspend();
    QJsonObject stats() const;
signals:
    void failed();
private:
    void pump();void page(const QString &,const QJsonObject &);void armDeadline();
    void fail();
    struct InFlight { QJsonObject batch;qsizetype bytes=0;QDeadlineTimer deadline; };
    QPointer<DurableObservationQueue> m_queue;ForwardWelcome m_welcome;QString m_project,m_request,m_readStream;
    QHash<QString,QJsonObject> m_deferredStreams;
    QList<InFlight> m_inFlight;QJsonObject m_lastAck;qsizetype m_inFlightBytes=0;
    std::function<bool(QByteArrayView)> m_send;QTimer m_deadline;bool m_suspended=false,m_waitingForPrune=false,m_failed=false;
    QDeadlineTimer m_requestDeadline,m_pruneDeadline;
    // m_after is the SENT cursor, independent of cumulative durable receipts.
    quint64 m_after=0,m_locallyPrunedNext=0;
    qsizetype m_peakFrames=0,m_peakBytes=0;
    quint64 m_sentFrames=0,m_acknowledgedFrames=0,m_rejectedReceipts=0,m_timeouts=0,m_rejectedDeferrals=0;
};
}
