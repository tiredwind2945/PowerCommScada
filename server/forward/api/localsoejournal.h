#pragma once
#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QQueue>
#include <QThread>
#include <QTimer>
#include <functional>
#include <memory>

namespace PowerCommForwarder {

// Standalone, append-only SOE history. The protocol thread never waits for
// disk during normal capture or reads; only committed entries get a cursor.
class LocalSoeJournal final : public QObject {
public:
    static constexpr qsizetype MaximumRecords = 100000;
    static constexpr qint64 DatabaseBytes = 64 * 1024 * 1024;
    struct Limits {
        qsizetype records = MaximumRecords;
        qint64 payloadBytes = 48 * 1024 * 1024;
        qint64 retentionMs = 7 * 24 * 60 * 60 * qint64(1000);
        int databasePages = int(DatabaseBytes / 4096); // internal bound; not a user setting
    };
    struct Status {
        QString epoch;
        quint64 first = 1, next = 1, dropped = 0, rejected = 0;
        bool ready = false, pastUncleanShutdown = false;
        qint64 oldestRetainedMs = 0, newestRetainedMs = 0;
        quint64 retained() const { return next - first; }
    };
    struct Page { Status status; QString code; QJsonArray events; };
    using ReadCallback = std::function<void(Page)>;
    explicit LocalSoeJournal(QObject *parent = nullptr);
    LocalSoeJournal(Limits, std::function<qint64()> clock, QObject *parent = nullptr);
    ~LocalSoeJournal() override;
    bool open(const QString &path); // Call while holding the local runtime endpoint lock.
    void append(const QString &pointId, const QJsonObject &event);
    void reject();
    void read(const QString &epoch, quint64 after, ReadCallback);
    Status status() const;
    void close();
private:
    struct Entry { QString pointId; QByteArray payload; };
    class Storage;
    void flush();
    void arrangeFlush();
    void noteRejected(quint64);
    QThread m_thread;
    QObject *m_worker = nullptr;
    std::unique_ptr<Storage> m_storage;
    QTimer m_flush, m_expire;
    Status m_status;
    QQueue<Entry> m_pending;
    qint64 m_pendingBytes = 0;
    quint64 m_pendingRejected = 0, m_inFlightRejected = 0;
    bool m_busy = false, m_reading = false, m_closing = false, m_prune = false;
};
}
