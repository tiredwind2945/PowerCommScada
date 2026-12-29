#pragma once
#include "powercomm/pointtable/XlsxPointTable.h"
namespace powercomm::pointtable {
// Bounded BIFF8/OLE subset. Unsupported encodings, formulas and structures fail closed.
class XlsPointTable final {
public:
    using Inspection = XlsxPointTable::Inspection;
    static Inspection inspect(const QByteArray &, const QString & = {}, int = 1, const PointTableImport::Cancel & = {}, int maximumRecords = PointTableImport::MaximumRows + 1);
    static PointTableImport::ReadError readRecords(const QByteArray &, const QString &, int,
        const std::function<bool(const PointTableImport::Record &)> &, const PointTableImport::Callbacks & = {}, int maximumRecords = PointTableImport::MaximumRows + 1, bool preserveExtraColumns = false);
};
}
