#include "powercommscada/project/EngineeringAutomaticPointTable.h"
#include "EngineeringPointFields.h"
#include "powercomm/pointtable/XlsxPointTable.h"
#include "powercomm/pointtable/XlsPointTable.h"
#include <QJsonObject>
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
}
