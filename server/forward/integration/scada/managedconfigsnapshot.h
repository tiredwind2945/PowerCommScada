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
};

class ManagedConfigSnapshotStore final
{
public:
    explicit ManagedConfigSnapshotStore(QString path) : m_path(std::move(path)) {}

    bool save(const PrepareConfig &request, QString *error = nullptr) const;
    bool load(ManagedConfigSnapshot *snapshot, QString *error = nullptr) const;
    bool confirmedAbsent() const;
    bool enabled() const noexcept { return !m_path.isEmpty(); }

private:
    QString m_path;
};

} // namespace PowerCommForwarder::Scada
