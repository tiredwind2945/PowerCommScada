#pragma once
#include "powercommscada/project/EngineeringSetup.h"
#include <QMap>

namespace powercommscada::project::auxiliary_matching {
struct Output {
    QString channel, sheet, number, name, note, ioa, type;
    bool adjustment = false;
};

struct SheetReader {
    QStringList headers;
    bool append(const QString &channel, const QString &sheet, const QStringList &cells, int row,
                QVector<Output> &outputs);
};

void completeGroup(QJsonObject &structure, const QString &name);
void associate(EngineeringProjection &projection, const QSet<QString> &newDevices,
               const QMap<QString, LogicalPoint> &points, const QMap<QString, Channel> &channels,
               const QHash<QString, QString> &notes, const QVector<Output> &outputs, QJsonArray &warnings);
}
