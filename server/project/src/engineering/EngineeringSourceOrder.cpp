#include "powercommscada/project/EngineeringSourceOrder.h"
#include "powercomm/pointtable/XlsxPointTable.h"
#include "powercomm/pointtable/XlsPointTable.h"
#include <QJsonArray>
#include <QHash>
#include <QSet>
#include <algorithm>
#include <limits>
#include <tuple>

namespace powercommscada::project {
std::optional<QStringList> engineeringSourceOrder(const QJsonObject &setup,
    const QJsonObject &origins, const QStringList &pointIds)
{
    struct File { int position; QString selected; QHash<QString, int> sheets; };
    QHash<QString, File> files;
    int filePosition = 0;
    for (const auto &sourceValue : setup.value("sources").toArray()) {
        for (const auto &fileValue : sourceValue.toObject().value("files").toArray()) {
            const auto object = fileValue.toObject();
            const auto id = object.value("fileId").toString();
            if (id.isEmpty() || files.contains(id)) return std::nullopt;
            File file{filePosition++, object.value("sheetName").toString(), {}};
            const auto format = object.value("format").toString();
            if (format == u"xlsx" || format == u"xls") {
                const auto bytes = QByteArray::fromBase64(object.value("contentBase64").toString().toLatin1());
                const auto result = format == u"xlsx"
                    ? powercomm::pointtable::XlsxPointTable::inspect(bytes)
                    : powercomm::pointtable::XlsPointTable::inspect(bytes);
                if (!result.valid) return std::nullopt;
                int index = 0;
                for (const auto &sheet : result.sheets) {
                    const auto name = sheet.toObject().value("name").toString();
                    if (name.isEmpty() || file.sheets.contains(name)) return std::nullopt;
                    file.sheets.insert(name, index++);
                }
            } else file.sheets.insert(QString{}, 0);
            files.insert(id, std::move(file));
        }
    }
    struct Row { QString id; int file; int sheet; int row; };
    constexpr int missing = std::numeric_limits<int>::max();
    QList<Row> rows; rows.reserve(pointIds.size());
    QSet<QString> seen;
    for (const auto &id : pointIds) {
        if (id.isEmpty() || seen.contains(id)) return std::nullopt;
        seen.insert(id);
        Row item{id, missing, missing, missing};
        const auto origin = origins.value(id).toObject();
        const auto file = files.constFind(origin.value("fileId").toString());
        const auto rowValue = origin.value("row");
        if (file != files.cend() && rowValue.isDouble() && rowValue.toDouble() >= 1
            && rowValue.toDouble() <= missing && rowValue.toDouble() == rowValue.toInt()) {
            auto sheet = origin.value("sourceSheet").toString();
            if (sheet.isEmpty()) sheet = file->selected;
            const auto position = file->sheets.constFind(sheet);
            if (position != file->sheets.cend()) {
                item.file = file->position; item.sheet = *position; item.row = rowValue.toInt();
            }
        }
        rows.append(std::move(item));
    }
    std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) {
        return std::tie(a.file, a.sheet, a.row, a.id) < std::tie(b.file, b.sheet, b.row, b.id);
    });
    QStringList result; result.reserve(rows.size());
    for (const auto &row : rows) result.append(row.id);
    return result;
}
}
