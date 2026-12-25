#pragma once

#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <QStringList>

namespace powercommscada::screens {

struct ElectricalPort
{
    QString peerScreenId;
    QString peerId;
    int voltageV = 0;
};

/// Compact projection of a decoded scene. Repeated children count as separate
/// render surfaces but reuse the same scene subscription and panel reads.
struct ScreenComposition
{
    QStringList children;
    qsizetype pointCount = 0;
    qsizetype histories = 0;
    qsizetype alarms = 0;
    bool collector = false;
    QMap<QString, ElectricalPort> ports;
    QSet<QString> sourcePointIds;
    bool hasModelReferences = false;

    bool acceptsSourceType(const QString &pointId, QStringView type) const
    {
        return !sourcePointIds.contains(pointId) || type == u"analog" || type == u"counter";
    }
};

using ScreenCompositionGraph = QMap<QString, ScreenComposition>;
ScreenComposition screenComposition(const QJsonObject &scene);

/// Check visible embeddings and reciprocal electrical links. All entries
/// must be from one revision, including any pending replacements.
bool validateScreenEmbeddings(const ScreenCompositionGraph &graph, QString *error = nullptr);

} // namespace powercommscada::screens
