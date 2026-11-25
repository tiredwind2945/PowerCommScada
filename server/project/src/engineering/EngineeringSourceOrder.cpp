#include "powercommscada/project/EngineeringSourceOrder.h"
#include "powercommscada/project/EngineeringSetup.h"
#include "powercomm/pointtable/XlsxPointTable.h"
#include "powercomm/pointtable/XlsPointTable.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QHash>
#include <QSet>
#include <algorithm>
#include <limits>
#include <tuple>

namespace powercommscada::project {
std::optional<QJsonArray> engineeringOriginalOrder(const QJsonObject &setup,
    const QJsonObject &origins, QStringView channelId)
{
    if (setup.value("generated").toObject().value("inputSha256").toString().toLatin1()
        != engineeringDigest(engineeringEditableSetup(setup))) return QJsonArray{};
    QJsonObject source;
    for (const auto &value : setup.value("sources").toArray())
        if (value.toObject().value("channelId").toString() == channelId) {
            if (!source.isEmpty()) return std::nullopt;
            source = value.toObject();
        }
    if (source.isEmpty() || source.value("protocolId").toString() != u"iec104") return QJsonArray{};
    // Reuse all row exclusion, workbook, mapping and type checks from import.
    auto input = emptyEngineeringSetup(u"source-order", u"forward");
    input.insert("sources", QJsonArray{source});
    EngineeringSnapshot snapshot;
    snapshot.project.projectId = "source-order"; snapshot.project.name = "source-order";
    snapshot.revision.projectId = "source-order"; snapshot.revision.revisionId = "source-order";
    snapshot.setup = {"source-order", "source-order", 1, QJsonDocument(input).toJson(QJsonDocument::Compact)};
    const auto plan = planEngineeringSetup(snapshot, {source.value("nodeId").toString()}, EngineeringPlanDetail::LocalPointImport);
    if (!plan.ready) return std::nullopt;
    using Position = QPair<QString, QPair<QString, int>>;
    QMap<Position, QJsonObject> positions;
    QHash<QString, QString> fileNames, selectedSheets, fileHashes;
    for (const auto &value : source.value("files").toArray()) {
        const auto file=value.toObject(); const auto id=file.value("fileId").toString();
        fileNames.insert(id,file.value("name").toString());
        selectedSheets.insert(id,file.value("sheetName").toString());
        fileHashes.insert(id,file.value("sha256").toString());
    }
    QMap<QPair<QString,QString>, int> sheets;
    QMap<QPair<QString,QString>, int> counts;
    for (const auto &value : plan.report.value("candidates").toArray()) {
        const auto row=value.toObject();const auto fileId=row.value("fileId").toString();
        const auto sheet=row.value("sourceSheet").toString();const int originalRow=row.value("row").toInt();
        const auto group=qMakePair(fileId,sheet);const auto position=qMakePair(fileId,qMakePair(sheet,originalRow));
        if (positions.contains(position)||!fileNames.contains(fileId)||originalRow<1||originalRow>11000) return std::nullopt;
        if (!sheets.contains(group)) sheets.insert(group,sheets.size()+1);
        positions.insert(position,{{"fileId",fileId},{"fileName",fileNames.value(fileId)},
            {"sourceSheet",sheet},{"sourceSheetOrder",sheets.value(group)},
            {"sourceOrder",++counts[group]},{"sourceRow",originalRow}});
    }
    QMap<QPair<QString,int>,QString> rowSheets;QSet<QPair<QString,int>> ambiguousRows;
    for(auto it=positions.begin();it!=positions.end();++it){const auto key=qMakePair(it.key().first,it.key().second.second);if(rowSheets.contains(key))ambiguousRows.insert(key);else rowSheets.insert(key,it.key().second.first);}
    QMap<Position, QString> owners;QSet<Position> ambiguous;
    for (auto it=origins.begin();it!=origins.end();++it) {
        const auto origin=it.value().toObject();if(origin.value("channelId").toString()!=channelId)continue;
        const auto fileId=origin.value("fileId").toString();
        auto sheet=origin.value("sourceSheet").toString();if(sheet.isEmpty())sheet=selectedSheets.value(fileId);
        if(sheet.isEmpty()&&!positions.contains(qMakePair(fileId,qMakePair(sheet,origin.value("row").toInt())))) {
            const auto key=qMakePair(fileId,origin.value("row").toInt());
            if(!rowSheets.contains(key)||ambiguousRows.contains(key))continue;sheet=rowSheets.value(key);
        }
        const auto position=qMakePair(fileId,qMakePair(sheet,origin.value("row").toInt()));
        if(!positions.contains(position)||(origin.contains("autoSourceSha256")&&origin.value("autoSourceSha256").toString()!=fileHashes.value(fileId)))continue;
        if(owners.contains(position))ambiguous.insert(position);else owners.insert(position,it.key());
    }
    QJsonArray result;
    for(auto it=owners.begin();it!=owners.end();++it)if(!ambiguous.contains(it.key())) {
        auto item=positions.value(it.key());item.insert("pointId",it.value());result.append(item);
        if(result.size()>200000)return std::nullopt;
    }
    return result;
}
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
