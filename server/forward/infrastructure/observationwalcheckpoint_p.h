#pragma once

#include <QJsonObject>
#include <QSemaphore>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QThread>
#include <QUuid>
#include <atomic>
#include <chrono>

namespace PowerCommForwarder {

// The writer still syncs its WAL at every commit. Move the optional copy
// back to the main DB off the writer. No connection or query crosses threads.
class ObservationWalCheckpoint final : private QThread {
public:
    bool open(const QString &file) {
        path = file;
        start();
        if (ready.tryAcquire(1, 2000)) return available;
        // The writer keeps SQLite's original fallback even if open finishes
        // after this deadline. Join the late worker at normal shutdown.
        stopping = true;
        ++failures;
        wake.release();
        return false;
    }
    ~ObservationWalCheckpoint() override { close(); }
    void close() {
        if (!stopping.exchange(true)) wake.release();
        wait();
        busy = false;
    }
    // Called only by the writer. The worker can be queued OR running once.
    // Coalesce churn during that time and retry on the next commit.
    void committed(qint64 bytes) {
        if (!available || stopping.load()) return;
        churn = qMin(WakeBytes, churn + bytes);
        if (commits < WakeCommits) ++commits;
        if ((churn < WakeBytes && commits < WakeCommits) || busy.exchange(true)) return;
        churn = 0;
        commits = 0;
        wake.release();
    }

    void addStatus(QJsonObject &status) const {
        status["walCheckpointActive"] = available && !stopping.load();
        status["walCheckpointBusy"] = busy.load();
        status["walCheckpointRuns"] = QString::number(runs.load());
        status["walCheckpointIncomplete"] = QString::number(incomplete.load());
        status["walCheckpointFailures"] = QString::number(failures.load());
        status["maximumWalCheckpointMicros"] = QString::number(maximumMicros.load());
    }

private:
    // Payload, not WAL file size. Header-only writes also get a deadline
    // in commits. SQLite's own checkpoint threshold remains the fallback.
    static constexpr qint64 WakeBytes = 2 * 1024 * 1024;
    static constexpr int WakeCommits = 64;
    qint64 churn = 0;
    int commits = 0;
    QString path;
    QSemaphore ready, wake;
    std::atomic_bool stopping{false}, busy{false}, available{false};
    std::atomic<quint64> runs{0}, incomplete{0}, failures{0}, maximumMicros{0};

    void run() override {
        const auto name = QStringLiteral("forward-observation-wal-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE", name);
            db.setDatabaseName(path);
            db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=0");
            if (db.open()) {
                QSqlQuery setup(db);
                available = setup.exec("PRAGMA main.journal_mode") && setup.next()
                    && setup.value(0).toString() == QStringLiteral("wal")
                    && setup.exec("PRAGMA synchronous=FULL");
            }
            if (!available) ++failures;
            ready.release();
            while (available) {
                wake.acquire();
                if (stopping.load()) break;
                const auto start = std::chrono::steady_clock::now();
                QSqlQuery query(db);
                if (!query.exec("PRAGMA main.wal_checkpoint(PASSIVE)") || !query.next()) {
                    ++failures;
                } else if (query.value(0).toInt()) {
                    ++incomplete;
                } else if (query.value(1).toLongLong() < 0) {
                    ++failures;
                } else if (query.value(2).toLongLong() < query.value(1).toLongLong()) {
                    // Active readers or another checkpointer. Never wait for
                    // their locks or force WAL truncation on the hot path.
                    ++incomplete;
                }
                query.finish();
                const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - start).count();
                maximumMicros = qMax(maximumMicros.load(), quint64(elapsed));
                ++runs;
                busy = false;
            }
            db.close();
        }
        QSqlDatabase::removeDatabase(name);
    }
};

} // namespace PowerCommForwarder
