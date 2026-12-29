#pragma once

#include "powercomm/pointtable/PointTableImport.h"
#include <memory>

namespace powercomm::pointtable {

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
    // One immutable input, one bounded archive validation. Keep this session
    // local to a single import; it owns its bytes and never caches across requests.
    class Session final {
    public:
        explicit Session(QByteArray bytes, PointTableImport::Callbacks callbacks = {});
        ~Session();
        Inspection inspect(const QString &sheetName = {}, int headerRow = 1,
                           bool deviceChannelTemplate = false);
        PointTableImport::ReadError readRecords(const QString &sheetName, int headerRow,
            const std::function<bool(const PointTableImport::Record &)> &consume,
            bool deviceChannelTemplate = false, bool preserveExtraColumns = false);
    private:
        struct Impl;
        std::unique_ptr<Impl> d;
    };
    static Inspection inspect(const QByteArray &bytes, const QString &sheetName = {}, int headerRow = 1,
                              const PointTableImport::Cancel &cancelled = {}, bool deviceChannelTemplate = false);
    static PointTableImport::Result build(const PointTableImport::Request &request,
                                          const PointTableImport::Callbacks &callbacks = {});
    static PointTableImport::ReadError readRecords(const QByteArray &, const QString &, int,
        const std::function<bool(const PointTableImport::Record &)> &,
        const PointTableImport::Callbacks & = {}, bool deviceChannelTemplate = false);
};

} // namespace PowerCommForwarder
