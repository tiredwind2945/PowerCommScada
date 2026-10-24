#pragma once
#include <QJsonObject>
#include <QObject>
#include <memory>

namespace PowerCommForwarder {
// Independent SQLite writer. No SQL runs in acquisition callbacks. Every
// accepted capture begins with a gap; completeness requires a later baseline.
class DurableObservationQueue final:public QObject {
    Q_OBJECT
public:
    struct Limits { int maximumObservations=10000; qint64 maximumBytes=64*1024*1024; int maximumPendingWrites=256; };
    explicit DurableObservationQueue(QObject *parent=nullptr);
    explicit DurableObservationQueue(Limits,QObject *parent=nullptr);
    ~DurableObservationQueue() override;
    void open(const QString &path);
    // Identity is fixed by a trusted runtime assembly, never a browser.
    bool beginCapture(const QJsonObject &context,int recordSchemaVersion=1);
    bool observe(const QJsonObject &point,quint64 storeSequence,quint64 monotonicNanos);
    bool fence(QJsonObject proof,quint64 storeSequence,quint64 monotonicNanos,bool sourceChanged=false);
    void invalidate(const QString &reason="sourceDiscontinuity");
    void requestPage(const QString &requestId,const QString &streamId,quint64 afterSequence=0,int limit=100);
    void requestNextPage(const QString &requestId,int limit=100);
    bool requestCursor(const QString &requestId,quint64 storeThroughSequence,quint64 monotonicNanos,QJsonObject finalFence={});
    // Only a current authenticated transport may pass an exact durable receipt.
    void acknowledge(const QString &streamId,quint64 nextSequence,const QString &checkpointId);
    QJsonObject status() const;
signals:
    void ready(bool);
    void captureStarted(const QString &streamId);
    void stored(const QString &streamId,quint64 sequence);
    void failed(const QString &code);
    void pageReady(const QString &requestId,const QJsonObject &page);
    void cursorReady(const QString &requestId,const QJsonObject &cursor);
    void acknowledged(const QString &streamId,quint64 nextSequence);
private:
    class Impl;std::unique_ptr<Impl> m_impl;
};
}
