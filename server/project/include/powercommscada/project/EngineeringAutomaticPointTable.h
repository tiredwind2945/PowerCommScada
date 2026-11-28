#pragma once
#include <QByteArray>
#include "powercomm/pointtable/XlsxPointTable.h"
#include <QJsonArray>
#include <QString>
#include <QStringList>
#include <QVector>
#include <optional>

namespace powercommscada::project {
// Common automatic worksheet and header rules. A nonempty explicit sheet is
// kept as-is; unknown sheets are never silently inferred as a known type.
int engineeringAutomaticSheetType(const QString &name);
QStringList engineeringAutomaticSheets(const QJsonArray &sheets,const QString &explicitSheet);
struct EngineeringAutomaticHeader {
    int row = 0;
    QString code;
    QString message;
};
EngineeringAutomaticHeader engineeringAutomaticHeader(const QByteArray &raw,const QString &format,const QString &sheet,
    powercomm::pointtable::XlsxPointTable::Session *xlsx = nullptr);

// Independent of address mapping and recognition mode. One per import range.
class EngineeringPointTableSequence {
public:
    struct Issue { QString code; QString message; };
    std::optional<Issue> readHeader(const QStringList &headers);
    std::optional<Issue> readRow(const QStringList &cells, int row, const QString &label);
    int ordinalColumn() const;
private:
    struct Column { int index; QString name; std::optional<quint32> previous; };
    QVector<Column> columns_;
};
}
