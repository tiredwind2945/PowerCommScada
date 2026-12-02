#pragma once

#include "infrastructure/repositories/LocalForwardConfigStore.h"
#include <QJsonArray>

namespace powercommscada::app::forward_mcp {
struct File {
    QString id, name, sha256;
    QByteArray bytes;
};

struct Plan {
    QJsonObject configuration, summary;
    QJsonArray files, issues, mappings;
    QByteArray sha256;
    QString baseDraftId;
    QByteArray baseDraftSha256;
    qint64 generation = 0;
};

Plan prepare(PowerCommForwarder::LocalForwardConfigStore::Snapshot snapshot,
             const QList<File> &files, const QJsonObject &arguments);
}
