#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>

namespace powercommscada::project {

// Derived, node-scoped bytes. The revision remains the configuration authority.
struct NodeRuntimeArtifact
{
    QString projectId;
    QString revisionId;
    QString nodeId;
    quint64 sourceRowVersion = 0;
    QByteArray modelJson;
    QByteArray modelSha256;
    quint64 rowVersion = 1;
    QDateTime createdAtUtc;
    QDateTime updatedAtUtc;

    bool operator==(const NodeRuntimeArtifact &other) const;
    bool currentFor(quint64 revisionRowVersion) const;
};

bool validateNodeRuntimeArtifact(const NodeRuntimeArtifact &artifact,
                                 QString *error = nullptr);

} // namespace powercommscada::project
