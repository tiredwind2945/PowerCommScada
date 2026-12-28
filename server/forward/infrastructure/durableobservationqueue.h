#pragma once
#include <QJsonObject>
#include <QObject>
#include <QVector>
#include <QStringList>
#include <memory>

namespace PowerCommForwarder {
// Independent SQLite writer. No SQL runs in acquisition callbacks. Every
// accepted capture begins with a gap; completeness requires a later baseline.
class DurableObservationQueue final:public QObject {
    Q_OBJECT
public:
    // Keep the measured point immutable so admission can reuse its exact
    // encoded size without trusting a caller-supplied charge.
    struct Observation {
        Observation(QJsonObject point, quint64 sequence, quint64 nanos);
        const QJsonObject &point() const { return m_point; }
        qsizetype pointBytes() const { return m_pointBytes; }
        quint64 storeSequence, monotonicNanos;
    private:
        QJsonObject m_point;
        qsizetype m_pointBytes;
    };
    static constexpr int MaximumBatchObservations=1024;
    static constexpr qint64 MaximumBatchBytes=1024*1024;
    // Independent of offline retention. At 4,096/s the count covers at
    // most eight seconds of stalled writes, subject to the byte budget.
    static constexpr qint64 MaximumPendingBytes=64*1024*1024;
    static constexpr int MaximumPendingObservations=32768;
    static constexpr int MaximumPendingReceipts=64;
    static constexpr int ReceiptFlushMilliseconds=250;
    static constexpr int MaximumRetainedObservations=2097152;
    static constexpr qint64 MinimumRetainedBytes=64*1024;
    static constexpr qint64 MaximumRetainedBytes=2LL*1024*1024*1024;
    // Defaults retain at most sixteen seconds at 4096 updates/s; deployments
    // can explicitly enlarge disk retention without changing pending writes
    // or the four-frame transport window. Encoded bytes are not file bytes.
    struct Limits {
        int maximumObservations=65536;
        qint64 maximumBytes=64*1024*1024;
        int maximumPendingWrites=MaximumPendingObservations;
        qint64 maximumPendingBytes=MaximumPendingBytes;
    };
    static bool validLimits(const Limits &limits);
    explicit DurableObservationQueue(QObject *parent=nullptr);
    explicit DurableObservationQueue(Limits,QObject *parent=nullptr);
    ~DurableObservationQueue() override;
    void open(const QString &path);
    // Identity is fixed by a trusted runtime assembly, never a browser.
    bool beginCapture(const QJsonObject &context,int recordSchemaVersion=1);
    bool observe(const QJsonObject &point,quint64 storeSequence,quint64 monotonicNanos);
    bool observeBatch(QVector<Observation> observations);
    bool fence(QJsonObject proof,quint64 storeSequence,quint64 monotonicNanos,bool sourceChanged=false);
    void invalidate(const QString &reason="sourceDiscontinuity");
    // FIFO close after already accepted observations, without poisoning or
    // acknowledging/deleting the retained backlog.
    bool finishCapture();
    void requestPage(const QString &requestId,const QString &streamId,quint64 afterSequence=0,int limit=1024);
    void requestNextPage(const QString &requestId,int limit=1024,QStringList excludedStreams={});
    bool requestCursor(const QString &requestId,quint64 storeThroughSequence,quint64 monotonicNanos,QJsonObject finalFence={});
    // Only a current authenticated transport may pass an exact durable receipt.
    void acknowledge(const QString &streamId,quint64 nextSequence,const QString &checkpointId);
    QJsonObject status() const;
    // Caller has stopped and detached every producer. FIFO drain, then close.
    bool closeForMaintenance();

signals:
    void ready(bool);
    void captureStarted(const QString &streamId);
    // Transport wake-up only. Per-record receipts remain available via stored().
    void recordsCommitted();
    void stored(const QString &streamId,quint64 sequence);
    void failed(const QString &code);
    void pageReady(const QString &requestId,const QJsonObject &page);
    void cursorReady(const QString &requestId,const QJsonObject &cursor);
    void acknowledged(const QString &streamId,quint64 nextSequence);
private:
    class Impl;std::unique_ptr<Impl> m_impl;
};
}
