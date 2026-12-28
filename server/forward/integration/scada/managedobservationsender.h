#pragma once
#include "forwardhandshake.h"
#include "observationreplaypacer.h"
#include <QElapsedTimer>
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
    // Snapshot frames temporarily own the shared socket. Pausing never
    // advances the sent cursor or changes a durable receipt.
    void pauseTransport(bool paused);
    // Admission for freezing a snapshot, not a claim that recovery completed.
    // Both current tails must be within one existing transport frame of this
    // session's verified durable receipt; no old probe cursor is sufficient.
    bool snapshotTailWithinBudget(const QJsonObject &queueStatus, QStringView captureId,
                                  quint64 lastObservedInputStoreSequence) const;
    void suspend();
    QJsonObject stats() const;
signals:
    void failed();
private:
    void pump();void page(const QString &,const QJsonObject &);void armDeadline();
    void fail();
    void resetPacing();
    void observeReceipt(qint64 age, quint64 acknowledgedNext);
    ObservationReplayPacer m_pacer;
    QElapsedTimer m_elapsed;
    QTimer m_resumeRead;
    quint64 m_delayedReads=0;
    struct InFlight { QJsonObject batch;qsizetype bytes=0;QDeadlineTimer deadline; };
    QPointer<DurableObservationQueue> m_queue;ForwardWelcome m_welcome;QString m_project,m_request,m_readStream;
    QHash<QString,QJsonObject> m_deferredStreams;
    QList<InFlight> m_inFlight;QJsonObject m_lastAck;qsizetype m_inFlightBytes=0;
    QJsonObject m_acknowledgedContext;quint64 m_acknowledgedStoreSequence=0;
    std::function<bool(QByteArrayView)> m_send;QTimer m_deadline;bool m_suspended=false,m_waitingForPrune=false,m_failed=false,m_transportPaused=false;
    QDeadlineTimer m_requestDeadline,m_pruneDeadline;
    // m_after is the SENT cursor, independent of cumulative durable receipts.
    quint64 m_after=0,m_locallyPrunedNext=0;
    qsizetype m_peakFrames=0,m_peakBytes=0;
    quint64 m_sentFrames=0,m_acknowledgedFrames=0,m_rejectedReceipts=0,m_timeouts=0,m_rejectedDeferrals=0;
};
}
