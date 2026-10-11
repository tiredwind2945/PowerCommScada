#pragma once

#include <QJsonArray>
#include <QString>

namespace PowerCommForwarder {

struct ConfigAuthority {
    int generation = 0;
    QString mode;
    QString ownerId;
    QString nodeId;
    QString snapshotPath;
    QString eventDatabase;
    bool resetLocalConfig = false;
};

// The caller must own forwarder.lock for the entire read/change/runtime lifetime.
// State and its bounded audit history are committed together by QSaveFile.
class ConfigAuthorityStore final {
public:
    explicit ConfigAuthorityStore(QString directory);
    bool load(ConfigAuthority *authority, QString *error) const;
    bool authorizeStartup(const QString &mode, const QString &ownerId, const QString &nodeId,
                          const QString &snapshotPath, ConfigAuthority *authority, QString *error);
    bool transition(const QString &action, int expectedGeneration, const QString &ownerId,
                    const QString &nodeId, const QString &snapshotPath, const QString &actor,
                    const QString &reason, ConfigAuthority *authority, QString *error);

private:
    bool read(ConfigAuthority *authority, QJsonArray *history, QString *error) const;
    bool append(const ConfigAuthority &authority, QJsonArray history, const QString &action,
                const QString &actor, const QString &reason, QString *error) const;
    bool managedIdentity(const QString &ownerId, const QString &nodeId,
                         const QString &snapshotPath, QString *normalized, QString *error) const;
    bool hasLegacyData() const;
    QString m_directory;
};

} // namespace PowerCommForwarder
