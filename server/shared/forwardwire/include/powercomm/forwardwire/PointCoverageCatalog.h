#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

namespace PowerComm::ForwardWire {

struct PointCoverageBinding {
    QString pointId;
    QString bindingId;
    QString channelId;
    QString sourceProtocol;
    QString valueKind;
    quint8 typeId = 0;
};

// A digest of the entire published input directory, never an observed subset.
// An empty result means invalid input. Identity is part of the digest.
QByteArray pointCoverageCatalogDigest(QStringView projectId, QStringView revisionId,
    QStringView nodeId, QVector<PointCoverageBinding> bindings);

} // namespace PowerComm::ForwardWire
