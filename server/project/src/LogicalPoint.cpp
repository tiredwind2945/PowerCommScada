#include "powercommscada/project/LogicalPoint.h"

#include <QRegularExpression>

namespace powercommscada::project {

bool LogicalPoint::operator==(const LogicalPoint &other) const
{
    return projectId == other.projectId && revisionId == other.revisionId
        && pointId == other.pointId && type == other.type && name == other.name
        && unit == other.unit && rowVersion == other.rowVersion
        && createdAtUtc == other.createdAtUtc && updatedAtUtc == other.updatedAtUtc;
}

QString logicalPointTypeName(LogicalPointType type)
{
    switch (type) {
    case LogicalPointType::SinglePoint: return QStringLiteral("single_point");
    case LogicalPointType::DoublePoint: return QStringLiteral("double_point");
    case LogicalPointType::Analog: return QStringLiteral("analog");
    case LogicalPointType::Counter: return QStringLiteral("counter");
    case LogicalPointType::Enumeration: return QStringLiteral("enumeration");
    case LogicalPointType::Text: return QStringLiteral("text");
    }
    return {};
}

bool parseLogicalPointType(QStringView text, LogicalPointType *type)
{
    if (!type) return false;
    for (const auto candidate : {LogicalPointType::SinglePoint,
                                 LogicalPointType::DoublePoint,
                                 LogicalPointType::Analog,
                                 LogicalPointType::Counter,
                                 LogicalPointType::Enumeration,
                                 LogicalPointType::Text}) {
        if (text == logicalPointTypeName(candidate)) {
            *type = candidate;
            return true;
        }
    }
    return false;
}

bool validateLogicalPoint(const LogicalPoint &point, QString *error)
{
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(point.projectId).hasMatch()
        || !idPattern.match(point.revisionId).hasMatch()
        || !idPattern.match(point.pointId).hasMatch()
        || logicalPointTypeName(point.type).isEmpty()
        || point.name.trimmed().isEmpty() || point.name.size() > 200
        || point.unit.size() > 32 || point.rowVersion == 0
        || (point.createdAtUtc.isValid() != point.updatedAtUtc.isValid())
        || (point.createdAtUtc.isValid()
            && (point.createdAtUtc.timeSpec() != Qt::UTC
                || point.updatedAtUtc.timeSpec() != Qt::UTC
                || point.updatedAtUtc < point.createdAtUtc))) {
        if (error) *error = QStringLiteral("逻辑点身份、类型、名称、单位、版本或时间无效");
        return false;
    }
    return true;
}

}  // namespace powercommscada::project
