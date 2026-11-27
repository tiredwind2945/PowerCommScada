#pragma once
#include "powercommscada/project/ForwardBackupInventory.h"
#include <QHash>

namespace powercommscada::project {
QSet<QString> auxiliaryConfigurationNodes(const ForwardBackupInventory &);
// Stable preview key for a source whose node exists only in its raw file.
QString forwardImportUnresolvedNodeKey(QStringView channelId);
// Server-created digest over the exact ZIP digest, original target versions,
// and node mapping; never accept a browser-supplied digest as proof of bytes.
QByteArray forwardImportRequestSha256(const EngineeringInputState &target,QByteArrayView zipSha256,
    const QHash<QString,QString> &nodeMap, bool auxiliary=false);
// Pure preparation only. The caller must authenticate the actor, validate the
// target nodes and atomically verify that the target draft is empty at commit.
bool prepareForwardConfigurationImport(const ForwardBackupInventory &source,
    const Project &targetProject, const ProjectRevision &targetRevision,
    quint64 targetSetupVersionAfterCommit, const QHash<QString,QString> &nodeMap,
    ForwardBackupInventory *out, QString *error = nullptr);
}
