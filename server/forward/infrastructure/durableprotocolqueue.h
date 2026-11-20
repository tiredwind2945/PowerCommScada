#pragma once
#include <QObject>
#include <QJsonObject>
#include <QJsonArray>
#include <QMutex>
#include <atomic>
#include <memory>
namespace PowerCommForwarder {
// Diagnostic evidence only; its receipts never acknowledge point/control data.
class DurableProtocolQueue final:public QObject {
    Q_OBJECT
public:
    static constexpr int MaximumRows=4096,MaximumPending=128;
    static constexpr qint64 MaximumBytes=16*1024*1024;
    explicit DurableProtocolQueue(QObject *parent=nullptr);
    ~DurableProtocolQueue() override;
    void open(QString path);
    bool enqueue(QJsonObject event);
    bool requestPage(QString project,QString node,QString requestId={});
    bool acknowledge(QJsonArray events,QString requestId={});
    bool backup(QString newPath);
    QJsonObject status()const;
    // Caller has stopped and detached every producer. FIFO drain, then close.
    bool closeForMaintenance();

signals:
    void ready(bool);
    void stored();
    void writeRejected(quint64 representedLoss);
    void pageReady(const QJsonArray &,const QString &requestId);
    void acknowledged(bool,const QString &requestId);
    void backedUp(bool);
    void failed();
private:
    class Impl;std::unique_ptr<Impl> d;
    std::atomic_int pending{0};
    mutable QMutex mutex;QJsonObject state;
};
}
