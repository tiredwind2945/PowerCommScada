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
int engineeringAutomaticHeaderRow(const QByteArray &raw,const QString &format,const QString &sheet,powercomm::pointtable::XlsxPointTable::Session *xlsx) {
    powercomm::pointtable::XlsxPointTable::Session owned(raw);
    if(!xlsx)xlsx=&owned;
    for(int row=1;row<=5;++row){const auto view=format=="xls"?powercomm::pointtable::XlsPointTable::inspect(raw,sheet,row,{},11000):xlsx->inspect(sheet,row,true);
        if(!view.valid)continue;bool name=false,ordinal=false;QStringList headers;for(const auto &v:view.headers){const auto h=v.toObject().value("name").toString().trimmed().toCaseFolded();headers.append(h);name|=engineering_fields::headerMatches(u"name",h);ordinal|=h==QStringLiteral("序号");}if((name||engineering_fields::isDeviceChannelPointTable(headers))&&ordinal)return row;}
    return 0;
}
}
