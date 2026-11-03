#pragma once

#include "configpublication.h"

#include <utility>

namespace PowerCommForwarder::Scada {

// Local runtime subset only. Session epochs and machine credentials are never
// restored from this file; a new authenticated session must be established.
struct ManagedConfigSnapshot
{
    QString projectId;
    QString nodeId;
    QString publicationId;
    QString configRevision;
    QByteArray projectModelJson;
    bool partitioned = false;
    QByteArray manifestSha256;
    quint64 bundleGeneration = 0;
};

class ManagedConfigSnapshotStore final
{
public:
    explicit ManagedConfigSnapshotStore(QString path) : m_path(std::move(path)) {}

    bool save(const PrepareConfig &request, QString *error = nullptr) const;
    bool saveBundle(const ConfigContext &, quint64 generation, QString *error = nullptr) const;
    QString bundleDirectory() const { return m_path.isEmpty() ? QString{} : m_path + QStringLiteral(".bundles"); }
    bool load(ManagedConfigSnapshot *snapshot, QString *error = nullptr) const;
    bool confirmedAbsent() const;
    bool enabled() const noexcept { return !m_path.isEmpty(); }

private:
    QString m_path;
};

} // namespace PowerCommForwarder::Scada
