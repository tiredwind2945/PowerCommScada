#pragma once

#include <QByteArray>
#include <QChar>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>
#include <functional>
#include <optional>

namespace powercomm::pointtable {

class PointTableImport final {
public:
    static constexpr qsizetype MaximumBytes = 2 * 1024 * 1024;
    static constexpr int MaximumRows = 10000;
    static constexpr int MaximumColumns = 64;
    static constexpr int MaximumFieldUnits = 2048;
    static constexpr int MaximumErrors = 1000;

    using Cancel = std::function<bool()>;
    struct Callbacks {
        std::function<void(qint64 bytesRead, int rowsRead)> progress;
        Cancel cancelled;
        std::function<void(const QString &phase)> phase;
    };
    struct Request {
        QByteArray content;
        QChar delimiter = QChar(',');
        QByteArray baseProject;
        QJsonObject mapping;
        QString inputChannelId;
        QString outputChannelId;
        QString sheetName;
        int headerRow = 1;
    };
    struct Inspection {
        bool valid = false;
        bool cancelled = false;
        QString code;
        QString message;
        QJsonArray headers;
        QJsonArray sampleRows;
    };
    struct Result {
        bool valid = false;
        bool cancelled = false;
        QString code;
        QString message;
        QJsonObject project;
        int rowCount = 0;
        int validRows = 0;
        int invalidRows = 0;
        int errorCount = 0;
        bool errorsTruncated = false;
        QJsonArray errors;
        QJsonArray previewRows;
    };

    // Inspection validates only the bounded header/sample portion of the CSV structure.
    static Inspection inspect(const QByteArray &bytes, QChar delimiter = QChar(','),
                              const Cancel &cancelled = {});
    // A candidate project is returned only when all imported records are valid.
    static Result build(const Request &request, const Callbacks &callbacks = {});
    struct Record {
        int row = 0;
        QStringList cells;
        QJsonArray errors;
    };
    struct ReadError {
        QString code;
        QString message;
        int row = 0;
        int column = -1;
        bool cancelled = false;
    };
    using Reader = std::function<ReadError(const std::function<bool(const Record &)> &)>;
    static bool parseDecimal(QStringView text, quint32 maximum, quint32 *number);
    // Bounded format reader shared by the two hosts. No runtime model is built.
    static ReadError readRecords(const QByteArray &, QChar,
        const std::function<bool(const Record &)> &, const Callbacks & = {}, int maximumRecords = MaximumRows + 1);
    // TXT is a UTF-8 delimited table, not an arbitrary text or protocol file.
    // Only an unambiguous comma/tab in the declared logical header record is accepted.
    static ReadError readTextRecords(const QByteArray &, int headerRow,
        const std::function<bool(const Record &)> &, const Callbacks & = {}, int maximumRecords = MaximumRows + 1);
    // Reader supplies the header first and preserves the source's record coordinates.
    static Result buildRecords(const Request &request, const Reader &reader,
                               const Callbacks &callbacks = {});
};

// Independent of address mapping and recognition mode. One per import range.
class PointTableSequence {
public:
    struct Issue { QString code; QString message; };
    std::optional<Issue> readHeader(const QStringList &headers);
    std::optional<Issue> readRow(const QStringList &cells, int row, const QString &label);
    int ordinalColumn() const;
private:
    struct Column { int index; QString name; std::optional<quint32> previous; };
    QVector<Column> columns_;
};

} // namespace powercomm::pointtable
