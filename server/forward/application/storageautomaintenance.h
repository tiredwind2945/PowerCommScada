#pragma once

#include "../infrastructure/storagepolicy.h"
#include <QElapsedTimer>
#include <QObject>
#include <QTimer>
#include <functional>

namespace PowerCommForwarder {
class StorageAutoMaintenance final : public QObject {
public:
    struct Hooks {
        std::function<StoragePolicy::Result()> configuration;
        std::function<bool()> busy;
        std::function<StoragePolicy::Result(const QString &draft, const QString &policy,
                                           const QString &trace, const QDateTime &at)> execute;
        std::function<void(const StoragePolicy::Result &)> completed;
        std::function<QDateTime()> utcNow;
        std::function<qint64()> monotonicMs;
    };
    explicit StorageAutoMaintenance(Hooks hooks, QObject *parent = nullptr);
    void start();
    void stop();
    void tick();
    QJsonObject status() const;
private:
    Hooks m_hooks;
    QTimer m_timer;
    QElapsedTimer m_clock;
    qint64 m_due = -1;
    QString m_policyRevision;
    QJsonObject m_status;
};
} // namespace PowerCommForwarder
