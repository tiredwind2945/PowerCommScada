#include "powercommscada/integration/forward/LocalForwardPointImport.h"
#include "infrastructure/repositories/LocalForwardConfigStore.h"
#include "powercomm/pointtable/PointTableImport.h"
#include "powercomm/pointtable/XlsPointTable.h"
#include "powercomm/pointtable/XlsxPointTable.h"
#include "powercommscada/project/EngineeringSetup.h"

#include <QJsonArray>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QSet>
#include <cmath>

namespace powercommscada::integration::forward_ {
namespace {
using Reader = powercomm::pointtable::PointTableImport;
LocalForwardPointImportResult failure(QString code,QString message,int row=0) {
    return {{},std::move(code),std::move(message),row,0};
}
QString pointType(int type) {
    switch (type) {
    case 1: case 30: return "single_point";
    case 3: case 31: return "double_point";
    case 9: case 11: case 13: case 34: case 35: case 36: return "analog";
    case 15: case 37: return "counter";
    default: return {};
    }
}
bool number(const QString &text,int maximum,int *out) {
    if (text.isEmpty()) return false;
    for (const auto c : text) if (c < u'0' || c > u'9') return false;
    bool ok=false; const auto n=text.toULongLong(&ok);
    if (!ok || n>quint64(maximum)) return false;
    *out=int(n); return true;
}
}
LocalForwardPointImportResult importLocalForwardPoints(const LocalForwardPointImportRequest &request) {
    if (request.content.isEmpty() || request.content.size()>Reader::MaximumBytes
        || request.headerRow<1 || request.headerRow>1000)
        return failure("IMPORT_LIMIT",QStringLiteral("点表文件或表头行超出限制"));
    const auto base=PowerCommForwarder::LocalForwardConfigStore::validate(request.configuration);
    if (!base.ok()) return failure("CONFIG_INVALID",QStringLiteral("当前配置无效"));
    bool channelFound=false;
    for (const auto &value : base.snapshot.configuration.value("channels").toArray()) {
        const auto channel=value.toObject();
        if (channel.value("id").toString()==request.channelId && channel.value("protocol")=="iec104") channelFound=true;
    }
    if (!channelFound) return failure("CHANNEL_INVALID",QStringLiteral("采集通道不存在或协议不支持"));
    if (request.autoRecognize) {
        // Reuse the original engineering parser only as a bounded in-memory
        // projection. Its synthetic envelope, input bytes, report and generated
        // baseline never become a saved local configuration or a legacy API.
        if (!request.columns.isEmpty() || request.generateIds || request.defaultTypeId
            || request.ioaStart<1 || request.ioaStart>16777215
            || (request.dataEndRow && (request.dataEndRow<=request.headerRow || request.dataEndRow>11000)))
            return failure("COLUMNS_INVALID",QStringLiteral("自动识别不能同时指定列、点位标识或固定类型"));
        if (request.format!="csv" && request.format!="tsv" && request.format!="txt"
            && request.format!="xls" && request.format!="xlsx")
            return failure("FORMAT_UNSUPPORTED",QStringLiteral("点表格式不支持"));
        using namespace powercommscada::project;
        const auto fileHash=QString::fromLatin1(QCryptographicHash::hash(request.content,QCryptographicHash::Sha256).toHex());
        QJsonObject file{{"fileId","local-upload"},{"name","point-table."+request.format},
            {"format",request.format},{"contentBase64",QString::fromLatin1(request.content.toBase64())},
            {"sha256",fileHash},{"sheetName",request.sheetName},{"headerRow",request.headerRow},
            {"mapping",QJsonObject{}},{"defaults",QJsonObject{}},{"autoRecognize",true},{"ioaStart",request.ioaStart}};
        if(request.dataEndRow)file.insert("dataEndRow",request.dataEndRow);
        const QJsonObject source{{"channelId",request.channelId},{"name","source"},{"vendor",""},
            {"protocolId","iec104"},{"nodeId","local-node"},{"remoteAddress","127.0.0.1"},
            {"port",2404},{"commonAddress",1},{"stationTimeZone","UTC"},{"equipmentCode",""},
            {"equipmentName",""},{"category","general"},{"stationCode","site"},{"stationName",""},
            {"files",QJsonArray{file}}};
        auto setup=emptyEngineeringSetup(u"local-project",u"forward");setup["sources"]=QJsonArray{source};
        EngineeringSnapshot snapshot;snapshot.project.projectId="local-project";snapshot.project.name="local";
        snapshot.revision.projectId="local-project";snapshot.revision.revisionId="local-input";
        snapshot.setup={"local-project","local-input",1,QJsonDocument(setup).toJson(QJsonDocument::Compact)};
        // The local importer needs point identity and source order, not the
        // full engineering review cards or preview sample enrichment.
        const auto plan=planEngineeringSetup(snapshot,{"local-node"},EngineeringPlanDetail::LocalPointImport);
        if (!plan.ready) {
            const auto issues=plan.report.value("issues").toArray();
            const auto issue=issues.isEmpty()?QJsonObject{}:issues.first().toObject();
            return failure(issue.value("code").toString("IMPORT_INVALID"),
                issue.value("message").toString(QStringLiteral("点表自动识别失败")),issue.value("row").toInt());
        }
        if (plan.projection.points.isEmpty() || plan.projection.points.size()>Reader::MaximumRows)
            return failure("ROW_LIMIT",QStringLiteral("点表没有数据或超过 10000 条记录"));
        auto config=base.snapshot.configuration;auto points=config.value("points").toArray();
        QSet<QString> ids,addresses;
        for(const auto &value:points){const auto point=value.toObject();ids.insert(point.value("id").toString());
            if(point.value("channelId").toString()==request.channelId)
                addresses.insert(QString::number(point.value("address").toInt(-1))+":"+QString::number(point.value("typeId").toInt(-1)));}
        QHash<QString,QJsonObject> sourceOrders;
        QHash<QString,int> sheetNumbers, sheetRows;
        for(const auto &value:plan.report.value("candidates").toArray()) {
            const auto candidate=value.toObject();const auto pointId=candidate.value("pointId").toString();
            const auto sheet=candidate.value("sourceSheet").toString();
            if(pointId.isEmpty()||sourceOrders.contains(pointId))return failure("ORDER_INVALID",QStringLiteral("点表顺序无法核验"));
            if(!sheetNumbers.contains(sheet))sheetNumbers.insert(sheet,sheetNumbers.size()+1);
            sourceOrders.insert(pointId,QJsonObject{{"sourceSheet",sheet},{"sourceSheetOrder",sheetNumbers.value(sheet)},{"sourceOrder",++sheetRows[sheet]}});
        }
        if(sourceOrders.size()!=plan.projection.points.size())return failure("ORDER_INVALID",QStringLiteral("点表顺序无法核验"));
        for(const auto &point:plan.projection.points) {
            if(!sourceOrders.contains(point.pointId))return failure("ORDER_INVALID",QStringLiteral("点表顺序无法核验"));
            if(point.iec104Inputs.size()!=1 || point.iec104Inputs.first().channelId!=request.channelId)
                return failure("POINT_UNSUPPORTED",QStringLiteral("点表含不支持的采集点绑定"));
            const auto input=point.iec104Inputs.first();const auto type=pointType(input.typeId);
            if(type.isEmpty())return failure("POINT_UNSUPPORTED",QStringLiteral("点表含不支持的 IEC 104 类型"));
            const auto hashInput=request.channelId.toUtf8()+'\0'+QByteArray::number(input.ioa)+'\0'+QByteArray::number(input.typeId);
            const auto id=QStringLiteral("point-")+QString::fromLatin1(QCryptographicHash::hash(hashInput,QCryptographicHash::Sha256).toHex().left(40));
            const auto address=QString::number(input.ioa)+":"+QString::number(input.typeId);
            if(ids.contains(id)||addresses.contains(address))return failure("ROW_INVALID",QStringLiteral("点位标识或地址重复"));
            ids.insert(id);addresses.insert(address);
            QJsonObject row{{"id",id},{"channelId",request.channelId},{"name",point.name},{"type",type},
                {"address",int(input.ioa)},{"typeId",int(input.typeId)},{"enabled",input.enabled}};
            const auto order=sourceOrders.value(point.pointId);for(auto it=order.begin();it!=order.end();++it)row.insert(it.key(),it.value());
            if(!point.unit.isEmpty())row.insert("unit",point.unit);points.append(row);
        }
        config.insert("points",points);
        const auto checked=PowerCommForwarder::LocalForwardConfigStore::validate(config);
        if(!checked.ok())return failure("CONFIG_INVALID",checked.error);
        return {checked.snapshot.configuration,{}, {},0,int(plan.projection.points.size())};
    }
    if(request.ioaStart!=1 || request.dataEndRow)
        return failure("COLUMNS_INVALID",QStringLiteral("列映射模式不支持顺序地址或结束行"));
    QSet<QString> required{"name","address"};
    if (!request.generateIds) required.insert("id");
    if (!request.defaultTypeId) required.insert("typeId");
    if ((request.generateIds && request.columns.contains("id"))
        || (request.defaultTypeId && (request.columns.contains("typeId") || pointType(request.defaultTypeId).isEmpty())))
        return failure("COLUMNS_INVALID",QStringLiteral("点位标识或类型设置冲突"));
    const QSet<QString> allowed{"id","name","address","typeId","unit"};
    QSet<int> indexes;
    for (auto i=request.columns.begin();i!=request.columns.end();++i) {
        const auto value=i.value();
        if (!allowed.contains(i.key()) || !value.isDouble() || value.toDouble()!=std::floor(value.toDouble())
            || value.toDouble()<0 || value.toDouble()>=Reader::MaximumColumns || indexes.contains(value.toInt()))
            return failure("COLUMNS_INVALID",QStringLiteral("点表列映射无效"));
        indexes.insert(value.toInt());
    }
    for (const auto &field : required) if (!request.columns.contains(field))
        return failure("COLUMNS_INVALID",QStringLiteral("点表必填列映射缺失"));
    auto configuration=base.snapshot.configuration; auto points=configuration.value("points").toArray();
    QSet<QString> ids, addresses;
    for (const auto &value : points) {
        const auto point=value.toObject(); ids.insert(point.value("id").toString());
        if (point.value("channelId").toString()==request.channelId)
            addresses.insert(QString::number(point.value("address").toInt(-1))+":"+QString::number(point.value("typeId").toInt(-1)));
    }
    LocalForwardPointImportResult result; bool sawHeader=false; int width=0;
    const auto consume=[&](const Reader::Record &record) {
        if (record.row<request.headerRow) return true;
        if (!record.errors.isEmpty()) { result=failure("CELL_INVALID",QStringLiteral("点表包含不支持的单元格"),record.row); return false; }
        if (!sawHeader) {
            sawHeader=true; width=record.cells.size();
            for (int index : indexes) if (index>=record.cells.size()) {
                result=failure("COLUMNS_INVALID",QStringLiteral("列映射超出表头范围"),record.row); return false;
            }
            return true;
        }
        if (record.cells.size()!=width) {
            result=failure("ROW_INVALID",QStringLiteral("数据记录列数与表头不一致"),record.row); return false;
        }
        if (++result.count>Reader::MaximumRows) { result=failure("ROW_LIMIT",QStringLiteral("点表超过 10000 条记录"),record.row); return false; }
        const auto cell=[&](const char *key) { return record.cells.value(request.columns.value(key).toInt(-1)); };
        const auto name=cell("name").trimmed(); int address=0,type=request.defaultTypeId;
        const bool validAddress=number(cell("address").trimmed(),16777215,&address);
        const bool validType=request.defaultTypeId || number(cell("typeId").trimmed(),255,&type);
        auto id=cell("id").trimmed();
        if (request.generateIds && validAddress && validType) {
            const auto source=request.channelId.toUtf8()+'\0'+QByteArray::number(address)+'\0'+QByteArray::number(type);
            id=QStringLiteral("point-")+QString::fromLatin1(QCryptographicHash::hash(source,QCryptographicHash::Sha256).toHex().left(40));
        }
        if (id.isEmpty() || name.isEmpty() || !validAddress || !validType || pointType(type).isEmpty()
            || ids.contains(id) || addresses.contains(QString::number(address)+":"+QString::number(type))) {
            result=failure("ROW_INVALID",QStringLiteral("点位标识、名称、地址或类型无效或重复"),record.row); return false;
        }
        ids.insert(id); addresses.insert(QString::number(address)+":"+QString::number(type));
        QJsonObject point{{"id",id},{"channelId",request.channelId},{"name",name},{"type",pointType(type)},
                          {"address",address},{"typeId",type},{"enabled",true},{"sourceOrder",result.count},{"sourceSheet",request.sheetName},{"sourceSheetOrder",1}};
        if (request.columns.contains("unit")) point.insert("unit",cell("unit"));
        points.append(point); return true;
    };
    Reader::ReadError error;
    if (request.format=="csv" || request.format=="tsv")
        error=Reader::readRecords(request.content,request.format=="csv" ? QChar(',') : QChar('\t'),consume,{},Reader::MaximumRows+request.headerRow);
    else if (request.format=="txt")
        error=Reader::readTextRecords(request.content,request.headerRow,consume,{},Reader::MaximumRows+request.headerRow);
    else if (request.format=="xlsx")
        error=powercomm::pointtable::XlsxPointTable::readRecords(request.content,request.sheetName,request.headerRow,consume);
    else if (request.format=="xls")
        error=powercomm::pointtable::XlsPointTable::readRecords(request.content,request.sheetName,request.headerRow,consume,{},Reader::MaximumRows+request.headerRow);
    else return failure("FORMAT_UNSUPPORTED",QStringLiteral("点表格式不支持"));
    if (!error.code.isEmpty()) return failure(error.code,error.message,error.row);
    if (!result.code.isEmpty()) return result;
    if (!sawHeader || !result.count) return failure("NO_DATA_ROWS",QStringLiteral("点表没有数据"));
    configuration.insert("points",points);
    // Import is an editing operation: the complete model is validated when the
    // user saves it, after any destinations and mappings have been configured.
    const auto checked=PowerCommForwarder::LocalForwardConfigStore::validate(configuration);
    if (!checked.ok()) return failure("CONFIG_INVALID",checked.error);
    result.configuration=checked.snapshot.configuration;
    return result;
}
}
