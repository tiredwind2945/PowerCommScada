#pragma once

#include <QHash>
#include <QList>
#include <QStringList>

namespace powercommscada::business::auxiliary {

struct LocationDrawingTitle {
    QString screenId;
    QString stationId;
    QString sourceName;
    QStringList pageTitles;
    QString savedName;
};

// Recognize names from the full set of outlines before filtering selected pages.
QHash<QString, QString> locationDrawingNames(const QList<LocationDrawingTitle> &drawings);
QString locationFloorHint(const QString &name);

// The earlier PDF planner used the original file stem, with an optional page suffix.
bool isOriginalFileLocationName(const QString &name, const QString &sourceName);

} // namespace powercommscada::business::auxiliary
