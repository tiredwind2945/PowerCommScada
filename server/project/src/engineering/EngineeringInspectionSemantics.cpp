#include "EngineeringInspectionSemantics.h"
#include "EngineeringPointFields.h"
#include "powercommscada/project/EngineeringAutomaticPointTable.h"
#include "powercomm/pointtable/PointTableImport.h"
#include "powercomm/pointtable/XlsxPointTable.h"
#include "powercomm/pointtable/XlsPointTable.h"
#include <QCryptographicHash>
#include <QHash>
#include <QHostAddress>
#include <QJsonDocument>
#include <QTimeZone>

namespace powercommscada::project {
namespace {
using Import=powercomm::pointtable::PointTableImport;
using namespace engineering_fields;
struct Location {QString fileId;int row=0;};
QByteArray key(const QJsonArray &parts) {
    return QCryptographicHash::hash(QJsonDocument(parts).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256);
}
QString canonicalAddress(const QHostAddress &address) {
    bool ipv4=false;const auto value=address.toIPv4Address(&ipv4);
    return ipv4?QHostAddress(value).toString():address.toString();
}
}
bool inspectEngineeringInputSemantics(EngineeringInspectionTask &task,const QJsonObject &input,const std::function<bool()> &cancelled,const std::function<void(QJsonObject)> &rowSink,int onlyFile) {
    // At most 100,000 entries per index. Keys are fixed 32-byte digests; values
    // retain only first-occurrence locations. No parsed-row model is retained.
    QHash<QByteArray,Location> sourceKeys,addresses;
    QHash<QString,QByteArray> channelSettings;
    QHash<QByteArray,QString> endpointChannels;
    int fileIndex=0,totalRows=0;
    Import::Callbacks callbacks;callbacks.cancelled=cancelled;
    for(const auto &s:input["sources"].toArray()) {
        const auto source=s.toObject();const auto channelId=source["channelId"].toString();
        for(const auto &v:source["files"].toArray()) {
            if(cancelled&&cancelled())return false;
            if(fileIndex>=task.reports.size())return false;
            if(onlyFile>=0&&fileIndex!=onlyFile){++fileIndex;continue;}
            const auto file=v.toObject();auto report=task.reports[fileIndex].toObject();
            if(report["fileId"]!=file["fileId"]||report["channelId"]!=channelId)return false;
            // Incomplete structural scans already carry blocking diagnostics.
            // Do not present a partial re-read as a complete semantic check.
            if(!report["complete"].toBool()){++fileIndex;continue;}
            auto issues=report["issues"].toArray();int errors=report["errorCount"].toInt();
            auto issue=[&](QString code,QString message,int row) {
                ++errors;if(issues.size()<20)issues.append(QJsonObject{{"code",code.left(64)},{"message",message.left(512)},{"row",qBound(0,row,11001)}});
            };
            if(source["protocolId"]!="iec104") {
                issue("PROTOCOL_UNSUPPORTED",QStringLiteral("本检查仅支持104输入，未转换协议"),0);
                report["errorCount"]=errors;report["issues"]=issues;task.reports[fileIndex++]=report;continue;
            }
            const auto raw=QByteArray::fromBase64(file["contentBase64"].toString().toLatin1());
            const auto format=file["format"].toString(),fileId=file["fileId"].toString();
            const int headerRow=file["headerRow"].toInt();
            QJsonObject mapping;QStringList headers;int rows=0;bool headerSeen=false,consistent=true;
            powercomm::pointtable::PointTableSequence sourceSequence;
            auto consume=[&](const Import::Record &record) {
                if(record.row>11000){consistent=false;return false;}
                if(record.row<headerRow)return true;
                if(!headerSeen) {
                    headerSeen=true;headers=record.cells;
                    if(const auto error=sourceSequence.readHeader(headers))issue(error->code,error->message,record.row);
                    bool blank=true;for(const auto &h:headers)blank&=h.trimmed().isEmpty();
                    if(blank)issue("HEADER_EMPTY",QStringLiteral("表头为空，不能确定字段"),record.row);
                    mapping=resolveColumns(headers,file["mapping"].toObject(),[&](QString code,QString message,QString){
                        if(code!="MAPPING_OUTSIDE")issue(code,message,record.row); // already counted structurally
                    });
                    return true;
                }
                bool blank=true;for(const auto &cell:record.cells)blank&=cell.trimmed().isEmpty();
                if(blank&&record.errors.isEmpty())return true;
                if(file.contains("dataEndRow")&&record.row>file["dataEndRow"].toInt())return true;
                ++rows;if(++totalRows>100000){consistent=false;return false;}
                if(record.cells.size()!=headers.size()||!record.errors.isEmpty())return true;
                if(const auto error=sourceSequence.readRow(record.cells,record.row,report["sheetName"].toString().isEmpty()?file["name"].toString():report["sheetName"].toString())) {
                    issue(error->code,error->message,record.row);return true;
                }
                auto cell=[&](const QString &field) {
                    const int column=mapping.value(field).toInt(-1);
                    if(column>=0&&column<record.cells.size()&&!record.cells[column].trimmed().isEmpty())return record.cells[column].trimmed();
                    return file["defaults"].toObject()[field].toString().trimmed();
                };
                auto bad=[&](QString code,QString message,QString){issue(code,message,record.row);};
                const int beforeErrors=errors;
                quint32 ioa=0,typeId=0;
                const bool sequential=cell("ioa").isEmpty()&&file.contains("ioaStart");
                const quint64 numbered=quint64(file["ioaStart"].toInt())+quint64(rows)-1;
                const bool ioaValid=sequential?(numbered<=0xffffff&&(ioa=quint32(numbered),true)):decimal(cell("ioa"),0xffffff,&ioa);
                const bool typeValid=decimal(cell("typeId"),255,&typeId)&&typeId>0;
                if(!ioaValid)issue("IOA_INVALID",QStringLiteral("信息体地址须为0至16777215的整数"),record.row);
                if(!typeValid)issue("TYPE_ID_REQUIRED",QStringLiteral("须明确提供有效104类型标识"),record.row);
                const auto type=pointType(cell("type"),typeId,typeValid,bad);
                const auto name=cell("name");if(name.isEmpty()||name.size()>200)issue("POINT_NAME_REQUIRED",QStringLiteral("点名称为空或超过200字符"),record.row);
                const auto equipment=cell("equipmentCode").isEmpty()?source["equipmentCode"].toString():cell("equipmentCode");
                const auto identity=!cell("sourcePointId").isEmpty()?cell("sourcePointId"):!cell("pointId").isEmpty()?cell("pointId"):
                    !equipment.isEmpty()&&!cell("propertyCode").isEmpty()?equipment+"/"+cell("propertyCode"):QString{};
                if(identity.isEmpty()||identity.size()>256)issue("SOURCE_KEY_REQUIRED",QStringLiteral("稳定源点编码缺失或超过256字符"),record.row);
                else {
                    const auto identityKey=key({channelId,identity});const auto prior=sourceKeys.constFind(identityKey);
                    if(prior!=sourceKeys.cend())issue("SOURCE_DUPLICATE",QStringLiteral("源点编码重复，首处 %1:%2").arg(prior->fileId).arg(prior->row),record.row);
                    else sourceKeys.insert(identityKey,{fileId,record.row});
                }
                if(ioaValid&&typeValid&&type&&!name.isEmpty()&&name.size()<=200) {
                    LogicalPoint point;point.projectId=task.projectId;point.revisionId=task.revisionId;point.pointId="inspection-point";
                    point.type=*type;point.name=name;point.unit=cell("unit");point.iec104Inputs.append({"inspection-binding",channelId,ioa,quint8(typeId),true});
                    QString error;if(!validateLogicalPoint(point,&error))issue("POINT_INVALID",error,record.row);
                }
                const auto nodeId=source["nodeId"].toString().isEmpty()?cell("nodeId"):source["nodeId"].toString();
                const auto remote=source["remoteAddress"].toString().isEmpty()?cell("remoteAddress"):source["remoteAddress"].toString();
                quint32 port=quint32(source["port"].toInt()),common=quint32(source["commonAddress"].toInt());
                const bool portValid=port>0||(decimal(cell("port"),65535,&port)&&port>0);
                const bool commonValid=common>0||(decimal(cell("commonAddress"),65535,&common)&&common>0);
                QHostAddress address;const bool addressValid=address.setAddress(remote);
                const bool nodeValid=equipment::isEquipmentIdentifier(nodeId);
                if(!nodeValid)issue("NODE_REQUIRED",QStringLiteral("须明确填写有效采集节点ID"),record.row);
                if(!addressValid)issue("REMOTE_ADDRESS_REQUIRED",QStringLiteral("装置地址须为有效IPv4或IPv6"),record.row);
                if(!portValid)issue("PORT_INVALID",QStringLiteral("端口须为1至65535的整数"),record.row);
                if(!commonValid)issue("COMMON_ADDRESS_INVALID",QStringLiteral("公共地址须为1至65535的整数"),record.row);
                const auto zone=source["stationTimeZone"].toString();
                if(!zone.isEmpty()&&!QTimeZone(zone.toUtf8()).isValid())issue("TIMEZONE_INVALID",QStringLiteral("装置时区无效"),record.row);
                if(zone.isEmpty()&&(typeId==30||typeId==31||typeId==34||typeId==35||typeId==36||typeId==37))
                    issue("TIMEZONE_REQUIRED",QStringLiteral("带CP56时标的输入须明确装置时区"),record.row);
                if(addressValid&&portValid&&commonValid) {
                    const auto endpoint=key({canonicalAddress(address),int(port),int(common)});
                    const auto settings=key({nodeId,QString::fromLatin1(endpoint.toHex()),zone});
                    if(channelSettings.contains(channelId)&&channelSettings[channelId]!=settings)issue("CHANNEL_CONFLICT",QStringLiteral("同一通道的采集参数不一致"),record.row);
                    else channelSettings.insert(channelId,settings);
                    const auto owner=endpointChannels.constFind(endpoint);
                    if(owner!=endpointChannels.cend()&&*owner!=channelId)issue("ENDPOINT_DUPLICATE",QStringLiteral("采集端点已属于通道 %1").arg(*owner),record.row);
                    else endpointChannels.insert(endpoint,channelId);
                    if(ioaValid&&typeValid) {
                        const auto addressKey=key({QString::fromLatin1(endpoint.toHex()),int(ioa),int(typeId)});const auto prior=addresses.constFind(addressKey);
                        if(prior!=addresses.cend())issue("INPUT_DUPLICATE",QStringLiteral("104输入重复，首处 %1:%2").arg(prior->fileId).arg(prior->row),record.row);
                        else addresses.insert(addressKey,{fileId,record.row});
                    }
                }
                if(rowSink&&errors==beforeErrors&&type)rowSink(QJsonObject{{"channelId",channelId},{"sourceKey",identity},{"fileId",fileId},{"sheetName",report["sheetName"]},{"sourceRow",record.row},
                    {"name",name},{"type",logicalPointTypeName(*type)},{"unit",cell("unit")},{"ioa",int(ioa)},{"typeId",int(typeId)},
                    {"nodeId",nodeId},{"remoteAddress",canonicalAddress(address)},{"port",int(port)},{"commonAddress",int(common)},{"stationTimeZone",zone},
                    {"equipmentCode",equipment},{"equipmentName",cell("equipmentName").isEmpty()?source["equipmentName"].toString():cell("equipmentName")},
                    {"stationCode",cell("stationCode").isEmpty()?source["stationCode"].toString():cell("stationCode")},
                    {"stationName",cell("stationName").isEmpty()?source["stationName"].toString():cell("stationName")},
                    {"category",cell("category").isEmpty()?source["category"].toString():cell("category")}});
                return true;
            };
            Import::ReadError error;
            if(format=="xls")error=powercomm::pointtable::XlsPointTable::readRecords(raw,report["sheetName"].toString(),headerRow,consume,callbacks);
            else if(format=="xlsx")error=powercomm::pointtable::XlsxPointTable::readRecords(raw,report["sheetName"].toString(),headerRow,consume,callbacks);
            else if(format=="txt")error=Import::readTextRecords(raw,headerRow,consume,callbacks);
            else error=Import::readRecords(raw,format=="tsv"?QChar('\t'):QChar(','),consume,callbacks);
            if(error.cancelled||(cancelled&&cancelled())||!consistent||!error.code.isEmpty()||!headerSeen||rows!=report["rows"].toInt())return false;
            report["errorCount"]=errors;report["issues"]=issues;task.reports[fileIndex++]=report;
        }
    }
    return fileIndex==task.totalFiles;
}
}
