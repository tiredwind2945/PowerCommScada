#pragma once
#include <QJsonObject>
#include <QString>
#include <memory>
#include <optional>

namespace powercommscada::app {
// Deployment repository, independent of every SCADA business database.
// Connections are created, used and destroyed by each calling worker thread.
class InstanceConfigurationStore {
public:
    explicit InstanceConfigurationStore(QString directory);
    bool open(bool initialize, const QJsonObject &settings, QString *error) const;
    QJsonObject read(QString *error = nullptr) const;
    QJsonObject select(const QString &business, const QString &operationId, QString *error) const;
    bool complete(const QString &version) const;
    bool phase(const QString &phase, const QString &code = {}, const QString &version = {}) const;
    // Shared locks cover a configuration request until its worker finishes.
    // Existing maintenance callers can reserve the same lock exclusively.
    std::shared_ptr<void> configurationLock(bool exclusive) const;
    bool runtimeMatches(const QString &instanceId, const QString &business, const QString &version) const;
    std::optional<QJsonObject> projectRebuild() const;
    bool queueProjectRebuild(const QJsonObject &operation) const;
    bool advanceProjectRebuild(const QString &operationId, const QString &from,
                               const QString &to, const QString &code = {}) const;
    static bool projectRebuildPending(const QJsonObject &operation);
private:
    QString m_directory;
};
}
