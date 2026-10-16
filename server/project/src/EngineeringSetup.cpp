#include "powercommscada/project/EngineeringSetup.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QSet>

namespace powercommscada::project {
namespace {
bool fail(QString message, QString *error) { if (error) *error=std::move(message); return false; }
bool fields(const QJsonObject &o, const QSet<QString> &required, const QSet<QString> &optional={}) {
    for (const auto &key:required) if (!o.contains(key)) return false;
    for (auto i=o.begin();i!=o.end();++i) if (!required.contains(i.key())&&!optional.contains(i.key())) return false;
    return true;
}
bool text(const QJsonValue &v,int limit,bool empty=true) {
    if (!v.isString()||v.toString().size()>limit||(!empty&&v.toString().trimmed().isEmpty())) return false;
    for (const auto c:v.toString()) if (c.isNull() || (c.unicode()<32 && c!=QChar('\t')&&c!=QChar('\n')&&c!=QChar('\r'))) return false;
    return true;
}
bool number(const QJsonValue &v,int maximum,int minimum=0) {
    return v.isDouble()&&v.toDouble()==double(v.toInt(-1))&&v.toInt()>=minimum&&v.toInt()<=maximum;
}
bool identifier(const QJsonValue &v) {return v.isString()&&equipment::isEquipmentIdentifier(v.toString());}
const QSet<QString> columns={"sourcePointId","pointId","name","type","ioa","typeId","unit","equipmentCode",
    "equipmentName","category","propertyCode","stationCode","stationName","remoteAddress","port","commonAddress","nodeId"};
bool file(const QJsonObject &o,bool drawing,QSet<QString> &ids,qsizetype &bytes,QString *error) {
    if (!fields(o,{"fileId","name","format","contentBase64","sha256","sheetName","headerRow","mapping","defaults"})
        || !identifier(o.value("fileId"))||ids.contains(o.value("fileId").toString())
        ||!text(o.value("name"),256,false)||!text(o.value("sheetName"),128)
        ||!number(o.value("headerRow"),1000,1)||!o.value("mapping").isObject()||!o.value("defaults").isObject()) return fail(QStringLiteral("文件元数据无效或文件 ID 重复"),error);
    ids.insert(o.value("fileId").toString());
    const auto format=o.value("format").toString();
    if (drawing ? !QSet<QString>{"dxf","dwg"}.contains(format) : !QSet<QString>{"csv","tsv","xlsx"}.contains(format))
        return fail(QStringLiteral("文件格式不受支持；点表支持 CSV/TSV/XLSX，CAD 附件支持 DXF/DWG"),error);
    if (!o.value("contentBase64").isString()||o.value("contentBase64").toString().size()>MaximumEngineeringFileBytes*4/3+8)
        return fail(QStringLiteral("文件超过 2 MiB"),error);
    const auto encoded=o.value("contentBase64").toString().toLatin1();
    const auto raw=QByteArray::fromBase64(encoded,QByteArray::AbortOnBase64DecodingErrors);
    if (raw.isEmpty()||raw.size()>MaximumEngineeringFileBytes||raw.toBase64()!=encoded
        ||!o.value("sha256").isString()||QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex()!=o.value("sha256").toString().toLatin1())
        return fail(QStringLiteral("文件正文或 SHA-256 无法核验"),error);
    bytes+=raw.size(); if (bytes>MaximumEngineeringRawBytes) return fail(QStringLiteral("原始文件总量超过 8 MiB"),error);
    if (drawing && format=="dxf" && (raw.contains('\0') || !raw.contains("SECTION") || !raw.contains("EOF")))
        return fail(QStringLiteral("CAD 附件不是受支持的 ASCII DXF"),error);
    if (drawing && format=="dwg" && (raw.size()<128||!QSet<QByteArray>{"AC1015","AC1018","AC1021","AC1024","AC1027","AC1032"}.contains(raw.first(6))))
        return fail(QStringLiteral("DWG 原件须为受支持的 2000～2018 格式；文件头识别不代替转换检查"),error);
    const auto mapping=o.value("mapping").toObject();
    for (auto i=mapping.begin();i!=mapping.end();++i) if (!columns.contains(i.key())||!number(i.value(),63,-1))
        return fail(QStringLiteral("字段映射只接受已声明字段与 0～63 列号"),error);
    const auto defaults=o.value("defaults").toObject();
    for (auto i=defaults.begin();i!=defaults.end();++i) if (!columns.contains(i.key())||!text(i.value(),256))
        return fail(QStringLiteral("字段缺省值无效"),error);
    return true;
}
}

QJsonObject emptyEngineeringSetup(QStringView projectId,QStringView scheme) {
    return {{"schemaVersion",1},{"projectId",projectId.toString()},{"scheme",scheme.toString()},
        {"sources",QJsonArray{}},{"drawings",QJsonArray{}},{"resolutions",QJsonObject{}},{"generated",QJsonObject{}}};
}
QByteArray engineeringDigest(const QJsonObject &value) {
    return QCryptographicHash::hash(QJsonDocument(value).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex();
}
QJsonObject engineeringEditableSetup(const QJsonObject &value) {auto result=value;result.remove("generated");return result;}

bool decodeEngineeringSetup(QByteArrayView raw,QJsonObject *out,QString *error) {
    if (!out||raw.isEmpty()||raw.size()>MaximumEngineeringSetupBytes) return fail(QStringLiteral("工程输入为空或超出预算"),error);
    QJsonParseError parse;const auto doc=QJsonDocument::fromJson(raw.toByteArray(),&parse);
    if (parse.error!=QJsonParseError::NoError||!doc.isObject()) return fail(QStringLiteral("工程输入不是有效 JSON"),error);
    const auto o=doc.object();
    if (!fields(o,{"schemaVersion","projectId","scheme","sources","drawings","resolutions","generated"})
        ||o.value("schemaVersion")!=QJsonValue(1)||!identifier(o.value("projectId"))
        ||!QSet<QString>{"forward","auxiliary","central"}.contains(o.value("scheme").toString())
        ||!o.value("sources").isArray()||o.value("sources").toArray().size()>16
        ||!o.value("drawings").isArray()||o.value("drawings").toArray().size()>8
        ||!o.value("resolutions").isObject()||o.value("resolutions").toObject().size()>2000
        ||!o.value("generated").isObject()) return fail(QStringLiteral("工程输入字段、用途或数量无效"),error);
    QSet<QString> channelIds,fileIds;qsizetype totalBytes=0;int fileCount=0;
    for (const auto &v:o.value("sources").toArray()) {
        if (!v.isObject()) return fail(QStringLiteral("采集来源无效"),error);const auto s=v.toObject();
        if (!fields(s,{"channelId","name","vendor","protocolId","nodeId","remoteAddress","port","commonAddress",
                "stationTimeZone","equipmentCode","equipmentName","category","stationCode","stationName","files"})
            ||!identifier(s.value("channelId"))||channelIds.contains(s.value("channelId").toString())
            ||!text(s.value("name"),128,false)||!text(s.value("vendor"),128)
            ||!QSet<QString>{"iec104","iec61850","modbus-tcp","other"}.contains(s.value("protocolId").toString())
            ||(!s.value("nodeId").toString().isEmpty()&&!identifier(s.value("nodeId")))
            ||!text(s.value("remoteAddress"),253)||!text(s.value("nodeId"),64)
            ||!number(s.value("port"),65535)||!number(s.value("commonAddress"),65535)
            ||!text(s.value("stationTimeZone"),128)||!text(s.value("equipmentCode"),128)
            ||!text(s.value("equipmentName"),128)||!text(s.value("category"),64)
            ||!text(s.value("stationCode"),128)||!text(s.value("stationName"),128)
            ||!s.value("files").isArray()||s.value("files").toArray().size()>32)
            return fail(QStringLiteral("来源字段、通道 ID 或参数无效"),error);
        channelIds.insert(s.value("channelId").toString());
        for (const auto &f:s.value("files").toArray()) {
            if (++fileCount>32||!f.isObject()||!file(f.toObject(),false,fileIds,totalBytes,error)) return false;
        }
    }
    for (const auto &f:o.value("drawings").toArray()) if (!f.isObject()||!file(f.toObject(),true,fileIds,totalBytes,error)) return false;
    const auto resolutions=o.value("resolutions").toObject();
    for (auto i=resolutions.begin();i!=resolutions.end();++i) if(i.key().isEmpty()||i.key().size()>256
        ||!QSet<QString>{"retain","keep_manual","use_source"}.contains(i.value().toString()))
        return fail(QStringLiteral("差异处理选择无效"),error);
    const auto generated=o.value("generated").toObject();
    if (!generated.isEmpty()) {
        if (!fields(generated,{"templateVersion","channels","points","equipment","screens","origins","screenKeys","inputSha256","revisionRowVersion"})
            ||generated.value("templateVersion").toString()!=QLatin1String(EngineeringTemplateVersion))
            return fail(QStringLiteral("生成来源或模板版本无效"),error);
        for (const auto &key:{"channels","points","equipment","screens","origins","screenKeys"})
            if(!generated.value(key).isObject()||generated.value(key).toObject().size()>MaximumEngineeringRows)
                return fail(QStringLiteral("生成来源对象无效或超出预算"),error);
        if(!validateEngineeringGenerated(o.value("projectId").toString(),o.value("scheme").toString(),generated,error))return false;
    }
    *out=o;return true;
}
bool validateEngineeringSetupRecord(const EngineeringSetupRecord &r,QString *error) {
    QJsonObject value;
    return (equipment::isEquipmentIdentifier(r.projectId)&&equipment::isEquipmentIdentifier(r.revisionId)
        &&r.rowVersion>0&&decodeEngineeringSetup(r.setupJson,&value,error)&&value.value("projectId").toString()==r.projectId)
        ||fail(QStringLiteral("工程输入记录无效"),error);
}
bool validateEngineeringOperationRecord(const EngineeringOperationRecord &r,QString *error) {
    if(!equipment::isEquipmentIdentifier(r.projectId)||!equipment::isEquipmentIdentifier(r.revisionId)
        ||!equipment::isEquipmentIdentifier(r.operationId)||!equipment::isEquipmentIdentifier(r.actorUserId)
        ||!QSet<QString>{"initialize","save","generate"}.contains(r.action)||r.requestSha256.size()!=64
        ||QByteArray::fromHex(r.requestSha256).toHex()!=r.requestSha256||!r.setupRowVersion||!r.revisionRowVersion
        ||!r.createdAtUtc.isValid())return fail(QStringLiteral("工程操作凭证无效"),error);
    return true;
}
QJsonObject engineeringSetupSummary(const EngineeringSetupRecord &r) {
    QJsonObject data;if(!decodeEngineeringSetup(r.setupJson,&data))return {};
    auto sources=data.value("sources").toArray(),drawings=data.value("drawings").toArray();
    auto summarize=[](QJsonObject f){f.insert("size",QByteArray::fromBase64(f.value("contentBase64").toString().toLatin1()).size());f.remove("contentBase64");return f;};
    for(int index=0;index<sources.size();++index){auto source=sources[index].toObject();auto files=source.value("files").toArray();
        for(int i=0;i<files.size();++i)files[i]=summarize(files[i].toObject());source.insert("files",files);sources[index]=source;}
    for(int i=0;i<drawings.size();++i)drawings[i]=summarize(drawings[i].toObject());
    const auto generated=data.take("generated").toObject();
    data.insert("sources",sources);data.insert("drawings",drawings);
    data.insert("generatedTemplateVersion",generated.isEmpty()?QJsonValue(QJsonValue::Null):generated.value("templateVersion"));
    return data;
}
} // namespace powercommscada::project
