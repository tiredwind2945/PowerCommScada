#pragma once
#include <QByteArray>
#include "powercomm/pointtable/XlsxPointTable.h"
#include <QJsonArray>
#include <QString>
#include <QStringList>

namespace powercommscada::project {
// Common automatic worksheet and header rules. A nonempty explicit sheet is
// kept as-is; unknown sheets are never silently inferred as a known type.
int engineeringAutomaticSheetType(const QString &name);
QStringList engineeringAutomaticSheets(const QJsonArray &sheets,const QString &explicitSheet);
int engineeringAutomaticHeaderRow(const QByteArray &raw,const QString &format,const QString &sheet,
    powercomm::pointtable::XlsxPointTable::Session *xlsx = nullptr);
}
