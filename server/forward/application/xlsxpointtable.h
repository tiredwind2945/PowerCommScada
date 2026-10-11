#pragma once

#include "pointtableimport.h"

namespace PowerCommForwarder {

class XlsxPointTable final {
public:
    static constexpr int MaximumEntries = 256;
    static constexpr qsizetype MaximumPartBytes = 16 * 1024 * 1024;
    static constexpr qsizetype MaximumExpandedBytes = 32 * 1024 * 1024;
    static constexpr int MaximumSheets = 32;
    static constexpr int MaximumSharedStrings = 100000;
    struct Inspection {
        bool valid = false;
        bool cancelled = false;
        QString code;
        QString message;
        QJsonArray sheets;
        QString selectedSheet;
        int headerRow = 1;
        QJsonArray headers;
        QJsonArray sampleRows;
    };
    static Inspection inspect(const QByteArray &bytes, const QString &sheetName = {}, int headerRow = 1,
                              const PointTableImport::Cancel &cancelled = {});
    static PointTableImport::Result build(const PointTableImport::Request &request,
                                          const PointTableImport::Callbacks &callbacks = {});
};

} // namespace PowerCommForwarder
