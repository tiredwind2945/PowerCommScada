#pragma once
#include <QJsonObject>
#include <QString>
#include "powercommscada/app/DeploymentBusinessStore.h"
#include <memory>

namespace powercommscada::app {
// Deployment repository, independent of every SCADA business database.
// Connections are created, used and destroyed by each calling worker thread.
class InstanceConfigurationStore {
public:
    explicit InstanceConfigurationStore(QString directory);
    bool open(bool initialize, const QJsonObject &settings, QString *error) const;
    QJsonObject read(QString *error = nullptr) const;
    QJsonObject select(const QString &business, const QString &operationId, QString *error) const;
    DeploymentBusinessStore::Result reselect(const DeploymentBusinessStore::Operation &, const std::function<bool()> &) const;
    DeploymentBusinessStore::Result lookup(const QString &operationId) const;
    bool complete(const QString &version) const;
    bool rollback(const QString &version, const QString &code) const;
    bool phase(const QString &phase, const QString &code = {}, const QString &version = {}) const;
    // Shared locks cover a configuration request until its worker finishes.
    // Reselection holds the exclusive lock across the empty check and commit.
    std::shared_ptr<void> configurationLock(bool exclusive) const;
    bool runtimeMatches(const QString &instanceId, const QString &business, const QString &version) const;
private:
    QString m_directory;
};
}
