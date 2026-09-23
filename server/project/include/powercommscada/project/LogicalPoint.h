#pragma once

#include <QDateTime>
#include <QString>
#include <QStringView>

namespace powercommscada::project {

enum class LogicalPointType { SinglePoint, DoublePoint, Analog, Counter, Enumeration, Text };

struct LogicalPoint
{
    QString projectId;
    QString revisionId;
    QString pointId;
    LogicalPointType type = LogicalPointType::SinglePoint;
    QString name;
    QString unit;
    quint64 rowVersion = 1;
    QDateTime createdAtUtc;
    QDateTime updatedAtUtc;

    bool operator==(const LogicalPoint &other) const;
};

QString logicalPointTypeName(LogicalPointType type);
bool parseLogicalPointType(QStringView text, LogicalPointType *type);
bool validateLogicalPoint(const LogicalPoint &point, QString *error = nullptr);

}  // namespace powercommscada::project
