#include "powercommscada/project/EngineeringAutomaticPointTable.h"
#include "EngineeringPointFields.h"
#include "powercomm/pointtable/XlsxPointTable.h"
#include "powercomm/pointtable/XlsPointTable.h"
#include <QJsonObject>
#include <QRegularExpression>
namespace powercommscada::project {
int engineeringAutomaticSheetType(const QString &name) {
    const auto s=name.trimmed();
    if(s==QStringLiteral("遥信表")||s==QStringLiteral("遥信")||s==QStringLiteral("单点遥信"))return 1;
    if(s==QStringLiteral("遥测表")||s==QStringLiteral("遥测"))return 13;
    return 0;
}
QStringList engineeringAutomaticSheets(const QJsonArray &sheets,const QString &explicitSheet) {
    if(!explicitSheet.isEmpty())return {explicitSheet};
    QStringList selected;for(const auto &v:sheets){const auto name=v.toObject().value("name").toString();if(engineeringAutomaticSheetType(name))selected.append(name);}return selected;
}
EngineeringAutomaticHeader engineeringAutomaticHeader(const QByteArray &raw,const QString &format,const QString &sheet,powercomm::pointtable::XlsxPointTable::Session *xlsx) {
    using powercomm::pointtable::PointTableImport;
    powercomm::pointtable::XlsxPointTable::Session owned(raw);
    if (!xlsx) xlsx = &owned;
    EngineeringAutomaticHeader failure;
    for (int row = 1; row <= 5; ++row) {
        bool found = false;
        const auto examine = [&](const PointTableImport::Record &record) {
            if (!record.errors.isEmpty()) {
                const auto error = record.errors.first().toObject();
                if (failure.code.isEmpty())
                    failure = {0,error.value("code").toString(),error.value("message").toString()};
                return false;
            }
            for (const auto &cell : record.cells) {
                if (engineering_fields::headerMatches(u"name",cell)) {
                    found = true;
                    return false;
                }
            }
            found = engineering_fields::isDeviceChannelPointTable(record.cells);
            return false;
        };
        // Read just the candidate heading. Data row errors belong to the row
        // validation pass, where the user can see their actual location.
        const auto error = format == "xls" ? powercomm::pointtable::XlsPointTable::readRecords(raw,sheet,row,examine,{},11000)
                                          : xlsx->readRecords(sheet,row,examine,true);
        if (found && error.code.isEmpty()) return {row,{},{}};
        if (!error.code.isEmpty() && failure.code.isEmpty()) failure = {0,error.code,error.message};
        if (format == "xls" && error.code == "XLS_INVALID") break;
    }
    if (failure.code.isEmpty())
        return {0,"AUTO_HEADER_REQUIRED",QStringLiteral("未在工作表 %1 的前 5 行找到点名列，请选择表头行和点名列").arg(sheet)};
    failure.message = QStringLiteral("工作表 %1：%2").arg(sheet,failure.message);
    return failure;
}

std::optional<EngineeringPointTableSequence::Issue> EngineeringPointTableSequence::readHeader(const QStringList &headers) {
    columns_.clear();
    for (int index = 0; index < headers.size(); ++index) {
        const auto name = QString(headers[index]).remove(QRegularExpression(QStringLiteral("\\s+")));
        if (name != QStringLiteral("序号") && name != QStringLiteral("点号")) continue;
        for (const auto &column : columns_)
            if (column.name == name)
                return Issue{"HEADER_AMBIGUOUS",QStringLiteral("%1列不唯一，请核对点表后重新导入").arg(name)};
        columns_.append({index,name,std::nullopt});
    }
    return std::nullopt;
}

int EngineeringPointTableSequence::ordinalColumn() const {
    for (const auto &column : columns_)
        if (column.name == QStringLiteral("序号")) return column.index;
    return -1;
}

std::optional<EngineeringPointTableSequence::Issue> EngineeringPointTableSequence::readRow(
    const QStringList &cells, int row, const QString &label) {
    std::optional<Issue> result;
    for (auto &column : columns_) {
        const bool ordinal = column.name == QStringLiteral("序号");
        quint32 value = 0;
        if (!engineering_fields::decimal(cells.value(column.index).trimmed(),ordinal ? 1000000 : 16777215,&value)) {
            if (!result) result = Issue{ordinal ? "AUTO_ORDINAL_INVALID" : "POINT_NUMBER_INVALID",
                QStringLiteral("%1 第 %2 行的%3为空或不是有效非负整数，请补全顺序后重新导入。")
                    .arg(label).arg(row).arg(column.name)};
            continue;
        }
        if (column.previous && value != *column.previous + 1 && !result) {
            const quint32 expected = *column.previous + 1;
            const auto missing = value > expected
                ? QStringLiteral("，缺少 %1").arg(value == expected + 1 ? QString::number(expected)
                    : QStringLiteral("%1～%2").arg(expected).arg(value - 1))
                : QStringLiteral("，下一条应为 %1").arg(expected);
            result = Issue{"POINT_NUMBER_SEQUENCE_GAP",
                QStringLiteral("%1 第 %2 行的%3不连续：上一条为 %4，本条为 %5%6。请补全顺序后重新导入。")
                    .arg(label).arg(row).arg(column.name).arg(*column.previous).arg(value).arg(missing)};
        }
        column.previous = value;
    }
    return result;
}
}
