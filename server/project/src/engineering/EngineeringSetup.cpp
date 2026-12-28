#include "powercommscada/project/SclAcquisition.h"
#include "powercommscada/project/AuxiliarySite.h"
#include "powercommscada/project/EngineeringSetup.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QMutex>
#include <QMutexLocker>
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
    "equipmentName","category","propertyCode","stationCode","stationName","remoteAddress","port","commonAddress","nodeId","monitorIndex"};
bool file(const QJsonObject &o,bool drawing,QSet<QString> &ids,qsizetype &bytes,qsizetype &pdfBytes,qsizetype rawLimit,QString *error) {
    if (!fields(o,{"fileId","name","format","contentBase64","sha256","sheetName","headerRow","mapping","defaults"},{"ioaStart","dataEndRow","autoRecognize","sheetReviews"})
        || !identifier(o.value("fileId"))||ids.contains(o.value("fileId").toString())
        ||!text(o.value("name"),256,false)||!text(o.value("sheetName"),128)
        ||!number(o.value("headerRow"),1000,1)||!o.value("mapping").isObject()||!o.value("defaults").isObject()
        ||(o.contains("autoRecognize")&&(drawing||!o.value("autoRecognize").isBool()))
        ||(o.contains("ioaStart")&&(drawing||!number(o.value("ioaStart"),16777215,1)))
        ||(o.contains("dataEndRow")&&(drawing||!number(o.value("dataEndRow"),11000,o.value("headerRow").toInt()+1)))) return fail(QStringLiteral("文件元数据无效或文件 ID 重复"),error);
    ids.insert(o.value("fileId").toString());
    const auto format=o.value("format").toString();
    if (drawing ? !QSet<QString>{"dxf","dwg","pdf"}.contains(format) : !QSet<QString>{"csv","tsv","txt","xlsx","xls"}.contains(format))
        return fail(QStringLiteral("文件格式不受支持；点表支持 CSV/TSV/TXT/XLSX/XLS，图纸支持 DXF/DWG/PDF"),error);
    const auto limit=format=="pdf"?MaximumEngineeringPdfBytes:MaximumEngineeringFileBytes;
    if (!o.value("contentBase64").isString()||o.value("contentBase64").toString().size()>limit*4/3+8)
        return fail(QStringLiteral("文件超过格式允许的容量"),error);
    const auto encoded=o.value("contentBase64").toString().toLatin1();
    const auto raw=QByteArray::fromBase64(encoded,QByteArray::AbortOnBase64DecodingErrors);
    if (raw.isEmpty()||raw.size()>limit||raw.toBase64()!=encoded
        ||!o.value("sha256").isString()||QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex()!=o.value("sha256").toString().toLatin1())
        return fail(QStringLiteral("文件正文或 SHA-256 无法核验"),error);
    if(format=="pdf"){pdfBytes+=raw.size();if(pdfBytes>MaximumEngineeringPdfBytes||!raw.startsWith("%PDF-")||!raw.last(qMin<qsizetype>(4096,raw.size())).contains("%%EOF"))return fail(QStringLiteral("PDF头尾或总容量无效"),error);}
    else bytes+=raw.size(); if (bytes>rawLimit) return fail(QStringLiteral("原始文件总量超过 %1 MiB").arg(rawLimit / (1024 * 1024)),error);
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
    if(o.contains("sheetReviews")) {
        if(drawing||!o["sheetReviews"].isArray()||o["sheetReviews"].toArray().size()>32)return fail(QStringLiteral("工作表批量核对范围无效"),error);
        QSet<QString> sheets;
        for(const auto &value:o["sheetReviews"].toArray()) {
            const auto r=value.toObject();
            if(!value.isObject()||!fields(r,{"sheetName","ruleVersion","units"},{"address"})||!text(r["sheetName"],128)
                ||sheets.contains(r["sheetName"].toString())||!text(r["ruleVersion"],32,false)||!r["units"].isArray()||r["units"].toArray().size()>64)
                return fail(QStringLiteral("工作表批量核对内容无效或重复"),error);
            sheets.insert(r["sheetName"].toString());QSet<QString> signalIds;
            for(const auto &u:r["units"].toArray()) {
                const auto unit=u.toObject();
                if(!u.isObject()||!fields(unit,{"signalId","unit"})||!text(unit["signalId"],64,false)||(!text(unit["unit"],64,false)||unit["unit"].toString()!=unit["unit"].toString().trimmed())
                    ||signalIds.contains(unit["signalId"].toString()))return fail(QStringLiteral("单位核对项无效或重复"),error);
                signalIds.insert(unit["signalId"].toString());
            }
            if(r.contains("address")) {
                const auto a=r["address"].toObject();
                const bool valid=a["mode"]=="column"?fields(a,{"mode","column","offset"})&&number(a["column"],63)&&number(a["offset"],16777215,-16777215)
                    :a["mode"]=="sequence"&&fields(a,{"mode","start"})&&number(a["start"],16777215);
                if(!r["address"].isObject()||!valid)return fail(QStringLiteral("批量地址规则无效"),error);
            }
        }
    }
    return true;
}
}

int engineeringSourceLimit(QStringView scheme) { return scheme==u"central"||scheme==u"forward"?100:16; }
int engineeringPointFileLimit(QStringView scheme) { return scheme==u"central"||scheme==u"forward"?200:32; }

bool validateStationInfo(const QJsonObject &info, QString *error) {
    if (!fields(info,{"name","voltageLevel","city"})
        ||!text(info.value("name"),128,false)||!text(info.value("city"),64,false)
        ||!QSet<QString>{"0.4","6","10","20","35","66","110","220","330","500","750","1000"}.contains(info.value("voltageLevel").toString()))
        return fail(QStringLiteral("请填写有效的变电站名称、电压等级和所在城市"),error);
    for(const auto &key:{"name","city"}) {
        const auto value=info.value(key).toString();
        if(value!=value.trimmed())return fail(QStringLiteral("站点信息不得含首尾空白"),error);
        for(const auto c:value)if(c.unicode()<32||c.unicode()==127)return fail(QStringLiteral("站点信息不得含控制字符"),error);
    }
    return true;
}

bool auxiliarySiteReferences(const QJsonObject &sites,const equipment::EquipmentDirectory &directory)
{
    if(sites.isEmpty())return true;
    QSet<QString> stations;
    QHash<QString,QString> assigned;
    for(const auto &station:directory.stations)stations.insert(station.stationId);
    for(const auto &device:directory.equipment)assigned.insert(device.equipmentId,device.stationId);
    for(const auto &entry:sites.value("models").toArray()){
        const auto model=entry.toObject();
        const auto station=model.value("stationId").toString();
        if(!stations.contains(station))return false;
        for(const auto &pin:model.value("anchors").toArray())
            if(assigned.value(pin.toObject().value("equipmentId").toString())!=station)return false;
    }
    return true;
}
QJsonObject emptyEngineeringSetup(QStringView projectId,QStringView scheme) {
    return {{"schemaVersion",1},{"projectId",projectId.toString()},{"scheme",scheme.toString()},
        {"sources",QJsonArray{}},{"drawings",QJsonArray{}},{"resolutions",QJsonObject{}},{"generated",QJsonObject{}}};
}
QByteArray engineeringDigest(const QJsonObject &value) {
    return QCryptographicHash::hash(QJsonDocument(value).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex();
}
QJsonObject engineeringEditableSetup(const QJsonObject &value) {auto result=value;result.remove("generated");result.remove("auxiliarySites");return result;}

bool decodeEngineeringSetup(QByteArrayView raw,QJsonObject *out,QString *error) {
    if (!out||raw.isEmpty()||raw.size()>MaximumEngineeringSetupBytes) return fail(QStringLiteral("工程输入为空或超出预算"),error);
    QJsonParseError parse;const auto doc=QJsonDocument::fromJson(raw.toByteArray(),&parse);
    if (parse.error!=QJsonParseError::NoError||!doc.isObject()) return fail(QStringLiteral("工程输入不是有效 JSON"),error);
    const auto o=doc.object();
    if (!fields(o,{"schemaVersion","projectId","scheme","sources","drawings","resolutions","generated"},{"auxiliaryDraft","stateDefaults","historyRecordingEnabled","stationInfo","historyRetentionDays","historyAutoCleanupEnabled","sclOriginals","auxiliarySites"})
        ||o.value("schemaVersion")!=QJsonValue(1)||!identifier(o.value("projectId"))
        ||!QSet<QString>{"forward","auxiliary","central"}.contains(o.value("scheme").toString())
        ||!o.value("sources").isArray()||o.value("sources").toArray().size()>engineeringSourceLimit(o.value("scheme").toString())
        ||!o.value("drawings").isArray()||o.value("drawings").toArray().size()>(o.value("scheme")=="auxiliary"?32:8)
        ||!o.value("resolutions").isObject()||o.value("resolutions").toObject().size()>2000
        ||!o.value("generated").isObject()
        ||(o.contains("historyRecordingEnabled")&&!o.value("historyRecordingEnabled").isBool())) return fail(QStringLiteral("工程输入字段、用途或数量无效"),error);
    if(o.contains("auxiliarySites")){
        if(o["scheme"]!="auxiliary"||!o["auxiliarySites"].isObject())
            return fail(QStringLiteral("仅辅控工程支持现场模型"),error);
        if(!validateAuxiliarySites(o["auxiliarySites"].toObject(),error))return false;
    }
    if(o.contains("stationInfo")&&(!o.value("stationInfo").isObject()||!validateStationInfo(o.value("stationInfo").toObject(),error)))return false;
    const auto automaticCleanup = o.value("historyAutoCleanupEnabled");
    if (!automaticCleanup.isUndefined() && (!automaticCleanup.isBool()
        || (automaticCleanup.toBool() && o.value("scheme") == QJsonValue("forward"))))
        return fail(QStringLiteral("当前工程的历史自动清理设置无效"), error);
    if(o.contains("historyRetentionDays")) {
        const auto days=o.value("historyRetentionDays");
        if(!days.isDouble()||days.toDouble()!=days.toInt()||days.toInt()<1||days.toInt()>36500)
            return fail(QStringLiteral("历史数据保存期限须为 1～36500 天"),error);
    }
    if(o.contains("stateDefaults")) {
        const auto value=o.value("stateDefaults");const auto defaults=value.toObject();
        if(!value.isObject()||!fields(defaults,{"schemaVersion","rules"})||defaults.value("schemaVersion")!=1
            ||!defaults.value("rules").isArray()||defaults.value("rules").toArray().size()>5)
            return fail(QStringLiteral("状态默认规则无效"),error);
        QSet<QString> categories;
        for(const auto &v:defaults.value("rules").toArray()) {
            const auto rule=v.toObject();const auto category=rule.value("category").toString();
            if(!v.isObject()||!fields(rule,{"category","enabled","falseText","trueText"})
                ||!QSet<QString>{"fault","alarm","disconnect","action","switch_position"}.contains(category)
                ||categories.contains(category)||!rule.value("enabled").isBool()
                ||!text(rule.value("falseText"),64,false)||!text(rule.value("trueText"),64,false))
                return fail(QStringLiteral("状态默认规则类别、开关或文字无效"),error);
            categories.insert(category);
        }
    }
    if(o.contains("auxiliaryDraft")) {
        const auto a=o.value("auxiliaryDraft").toObject();
        if(o.value("scheme")!="auxiliary"||!fields(a,{"schemaVersion","identitySeed","stationName","acquisitionMode","forwardingTargets"},{"runtime"})
            ||a.value("schemaVersion")!=1||!identifier(a.value("identitySeed"))||!text(a.value("stationName"),128,false)
            ||!QSet<QString>{"collect","collect_and_forward"}.contains(a.value("acquisitionMode").toString())
            ||!a.value("forwardingTargets").isArray()||a.value("forwardingTargets").toArray().size()>8)return fail(QStringLiteral("辅控建模选项无效"),error);
        QSet<QString> targets;
        for(const auto &v:a.value("forwardingTargets").toArray()) {
            const auto t=v.toObject();
            if(!fields(t,{"targetId","name","protocolId","nodeId","host","port","commonAddress","sendPolicy","periodSeconds","addressPolicy"})
                ||!identifier(t.value("targetId"))||targets.contains(t.value("targetId").toString())||!text(t.value("name"),128,false)
                ||!QSet<QString>{"","iec104-server","modbus-tcp-server","udp-sender"}.contains(t.value("protocolId").toString())
                ||!text(t.value("nodeId"),64)||(!t.value("nodeId").toString().isEmpty()&&!identifier(t.value("nodeId")))
                ||!text(t.value("host"),253)||!number(t.value("port"),65535)||!number(t.value("commonAddress"),65535)
                ||!QSet<QString>{"onChange","everyUpdate","periodic"}.contains(t.value("sendPolicy").toString())
                ||!number(t.value("periodSeconds"),86400,1)||!QSet<QString>{"after_recognition","preserve_if_unique"}.contains(t.value("addressPolicy").toString()))return fail(QStringLiteral("辅控上送草稿无效"),error);
            targets.insert(t.value("targetId").toString());
        }
        if(a.contains("runtime")) {
            const auto runtime=a.value("runtime").toObject();
            if(!fields(runtime,{"schemaVersion","purpose","confirmed","mappings"})||runtime.value("schemaVersion")!=1
                ||!QSet<QString>{"field","simulation"}.contains(runtime.value("purpose").toString())||!runtime.value("confirmed").isBool()
                ||!runtime.value("mappings").isArray()||runtime.value("mappings").toArray().isEmpty()||runtime.value("mappings").toArray().size()>MaximumEngineeringRows)
                return fail(QStringLiteral("采集映射的版本、用途或数量无效"),error);
            QSet<QString> mappedSlots,points,inputs,bindings;
            for(const auto &value:runtime.value("mappings").toArray()) {
                const auto m=value.toObject();
                if(!fields(m,{"equipmentId","slotId","pointId","inputBindingId","equipmentBindingId","channelId","fileId","sourceKey","sourceSheet","sourceRow","ioa","typeId","unit"}))return fail(QStringLiteral("采集映射字段无效"),error);
                for(const auto &key:{"equipmentId","slotId","pointId","inputBindingId","equipmentBindingId","channelId","fileId"})if(!identifier(m.value(key)))return fail(QStringLiteral("采集映射身份无效"),error);
                if(!text(m.value("sourceKey"),256,false)||!text(m.value("sourceSheet"),128)||!number(m.value("sourceRow"),11000,1)
                    ||!number(m.value("ioa"),0xffffff)||!number(m.value("typeId"),255,1)||!QSet<int>{1,3,13,15,30,31,36,37}.contains(m.value("typeId").toInt())||!text(m.value("unit"),64)
                    ||mappedSlots.contains(m.value("slotId").toString())||points.contains(m.value("pointId").toString())||inputs.contains(m.value("inputBindingId").toString())||bindings.contains(m.value("equipmentBindingId").toString()))return fail(QStringLiteral("采集映射地址、类型、证据或身份重复"),error);
                mappedSlots.insert(m.value("slotId").toString());points.insert(m.value("pointId").toString());inputs.insert(m.value("inputBindingId").toString());bindings.insert(m.value("equipmentBindingId").toString());
            }
        }
    }
    const auto originals=o["sclOriginals"].toObject();
    if(o.contains("sclOriginals")&&(!o["sclOriginals"].isObject()||originals.size()>100))return fail(QStringLiteral("SCL 原件目录无效"),error);
    qsizetype sclBytes=0;
    for(auto it=originals.begin();it!=originals.end();++it) {
        const auto r=it.value().toObject();
        if(!fields(r,{"sha256","packed","bytes","fileId","name"}) || r["sha256"]!=it.key() || !identifier(r["fileId"])
            ||!text(r["name"],256,false)||!number(r["bytes"],MaximumStationSclBytes,1))return fail(QStringLiteral("SCL 原件元数据无效"),error);
        sclBytes+=r["bytes"].toInteger();
        if(sclBytes>MaximumStationSclBytes||unpackStationScl(r,error).isEmpty())return fail(QStringLiteral("SCL 原件总量或摘要无效"),error);
    }
    QSet<QString> channelIds,fileIds;qsizetype totalBytes=0,pdfBytes=0;int fileCount=0;
    const auto rawLimit=o["scheme"]=="forward"?MaximumForwardEngineeringRawBytes:MaximumEngineeringRawBytes;
    for (const auto &v:o.value("sources").toArray()) {
        if (!v.isObject()) return fail(QStringLiteral("采集来源无效"),error);const auto s=v.toObject();
        if (!fields(s,{"channelId","name","vendor","protocolId","nodeId","remoteAddress","port","commonAddress",
                "stationTimeZone","equipmentCode","equipmentName","category","stationCode","stationName","files"},{"protocolOptions","importHints","mms"})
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
        if(s.contains("mms")) {
            const auto m=s["mms"].toObject();
            if(s["protocolId"]!="iec61850" || !s["files"].toArray().isEmpty() || !fields(m,{"sha256","ied","accessPoint","reports","points"},{"reportInstances"})
                ||!originals.contains(m["sha256"].toString())||!text(m["ied"],128,false)||!text(m["accessPoint"],128,false))
                return fail(QStringLiteral("MMS 装置、接入点或模型资源无效"),error);
            if(m.contains("reportInstances")){
                const auto instances=m["reportInstances"].toObject();
                if(!m["reportInstances"].isObject()||instances.size()>128)return fail(QStringLiteral("报告实例列表无效"),error);
                for(auto it=instances.begin();it!=instances.end();++it)
                    if(!m["reports"].toArray().contains(it.key())||!number(it.value(),99,1))return fail(QStringLiteral("报告实例无效"),error);
            }
            for(const auto &key:{"reports","points"}) {
                const auto values=m[key].toArray();QSet<QString> unique;
                if(!m[key].isArray()||values.isEmpty()||values.size()>(QString(key)=="reports"?128:10000))return fail(QStringLiteral("MMS 报告或测点选择超出范围"),error);
                for(const auto &value:values){if(!text(value,512,false)||unique.contains(value.toString()))return fail(QStringLiteral("MMS 引用为空或重复"),error);unique.insert(value.toString());}
            }
        }
        if(s.contains("importHints")){
            if(!s.value("importHints").isObject())return fail(QStringLiteral("资料补充说明无效"),error);
            const auto hints=s.value("importHints").toObject();for(auto it=hints.begin();it!=hints.end();++it)if(!QSet<QString>{"matchKey","addressingNote","encodingNote"}.contains(it.key())||!text(it.value(),2048))return fail(QStringLiteral("资料补充字段无效"),error);
        }
        if(s.contains("protocolOptions")){
            if(!s.value("protocolOptions").isObject())return fail(QStringLiteral("协议补充参数无效"),error);
            const auto options=s.value("protocolOptions").toObject();
            for(auto it=options.begin();it!=options.end();++it)if(!QSet<QString>{"unitId","byteOrder","iedName","protocolName","description"}.contains(it.key())||!text(it.value(),256))return fail(QStringLiteral("协议补充字段无效"),error);
        }
        channelIds.insert(s.value("channelId").toString());
        for (const auto &f:s.value("files").toArray()) {
            if (++fileCount>engineeringPointFileLimit(o.value("scheme").toString())) return fail(QStringLiteral("点表文件总数超过当前业务预算"),error);
            if (!f.isObject()||!file(f.toObject(),false,fileIds,totalBytes,pdfBytes,rawLimit,error)) return false;
        }
    }
    for (const auto &f:o.value("drawings").toArray()) if (!f.isObject()||!file(f.toObject(),true,fileIds,totalBytes,pdfBytes,rawLimit,error)) return false;
    const auto resolutions=o.value("resolutions").toObject();
    for (auto i=resolutions.begin();i!=resolutions.end();++i) if(i.key().isEmpty()||i.key().size()>256
        ||!QSet<QString>{"retain","keep_manual","use_source"}.contains(i.value().toString()))
        return fail(QStringLiteral("差异处理选择无效"),error);
    const auto generated=o.value("generated").toObject();
    if (!generated.isEmpty()) {
        if (!fields(generated,{"templateVersion","channels","points","equipment","screens","origins","screenKeys","inputSha256","revisionRowVersion"},{"structureInputSha256","pointStorage","locationInputSha256"})
            ||generated.value("templateVersion").toString()!=QLatin1String(EngineeringTemplateVersion))
            return fail(QStringLiteral("生成来源或模板版本无效"),error);
        for (const auto &key:{"channels","points","equipment","screens","origins","screenKeys"})
            if(!generated.value(key).isObject()||generated.value(key).toObject().size()>engineeringQuickRowLimit(o.value("scheme").toString()))
                return fail(QStringLiteral("生成来源对象无效或超出预算"),error);
        if(generated.contains("pointStorage")) {
            const auto storage=generated["pointStorage"].toObject();
            if((o["scheme"]!="central"&&o["scheme"]!="forward")||!fields(storage,{"schemaVersion","count"})||storage["schemaVersion"]!=1
                ||!number(storage["count"],100000)||!generated["points"].toObject().isEmpty()
                ||!generated["origins"].toObject().isEmpty())return fail(QStringLiteral("逐点来源基线声明无效"),error);
        }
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
        ||!QSet<QString>{"initialize","save","generate","historySelect","forwardImport"}.contains(r.action)||r.requestSha256.size()!=64
        ||QByteArray::fromHex(r.requestSha256).toHex()!=r.requestSha256||!r.setupRowVersion||!r.revisionRowVersion
        ||!r.createdAtUtc.isValid())return fail(QStringLiteral("工程操作凭证无效"),error);
    return true;
}
namespace {
QJsonObject setupSummary(QJsonObject data) {
    data.remove("auxiliarySites");
    auto sources=data.value("sources").toArray(),drawings=data.value("drawings").toArray();
    auto summarize=[](QJsonObject f){f.insert("size",QByteArray::fromBase64(f.value("contentBase64").toString().toLatin1()).size());f.remove("contentBase64");return f;};
    for(int index=0;index<sources.size();++index){auto source=sources[index].toObject();auto files=source.value("files").toArray();
        for(int i=0;i<files.size();++i)files[i]=summarize(files[i].toObject());source.insert("files",files);sources[index]=source;}
    for(int i=0;i<drawings.size();++i)drawings[i]=summarize(drawings[i].toObject());
    if(data.contains("sclOriginals")) {
        auto originals=data["sclOriginals"].toObject();
        for(auto it=originals.begin();it!=originals.end();++it){auto r=it.value().toObject();r.remove("packed");it.value()=r;}
        data["sclOriginals"]=originals;
    }
    const auto generated=data.take("generated").toObject();
    data.insert("sources",sources);data.insert("drawings",drawings);
    data.insert("generatedTemplateVersion",generated.isEmpty()?QJsonValue(QJsonValue::Null):generated.value("templateVersion"));
    return data;
}
struct SetupReadCache {
    struct Entry {EngineeringSetupReadProjection projection;quint64 charge=0;};
    QMutex mutex;
    QHash<QByteArray,Entry> entries;
    QList<QByteArray> order;
    EngineeringSetupReadCacheMetrics metrics;
    std::optional<EngineeringSetupReadProjection> find(const QByteArray &key) {
        QMutexLocker lock(&mutex);const auto found=entries.constFind(key);
        if(found==entries.cend()){++metrics.misses;return std::nullopt;}
        order.removeAll(key);order.append(key);++metrics.hits;return found->projection;
    }
    void insert(const QByteArray &key,const EngineeringSetupReadProjection &projection,qsizetype serializedBytes) {
        // Only the compact summary is retained, never source bytes or generated
        // point/origin baselines. Charge generously for Qt object/string overhead.
        const auto charge=quint64(serializedBytes)*4+4096;
        if(charge>MaximumEngineeringSetupReadCacheBytes)return;
        QMutexLocker lock(&mutex);if(entries.contains(key))return;
        while(!order.isEmpty()&&(entries.size()>=qsizetype(MaximumEngineeringSetupReadCacheEntries)
              ||metrics.chargedBytes+charge>MaximumEngineeringSetupReadCacheBytes)){
            const auto oldest=order.takeFirst();metrics.chargedBytes-=entries.value(oldest).charge;
            entries.remove(oldest);++metrics.evictions;
        }
        entries.insert(key,{projection,charge});order.append(key);
        metrics.chargedBytes+=charge;metrics.entries=entries.size();
    }
};
SetupReadCache &setupReadCache(){static SetupReadCache cache;return cache;}
}
QJsonObject engineeringSetupSummary(const EngineeringSetupRecord &r) {
    QJsonObject data;if(!decodeEngineeringSetup(r.setupJson,&data))return {};
    return setupSummary(std::move(data));
}
std::optional<EngineeringSetupReadProjection> engineeringSetupReadProjection(const EngineeringSetupRecord &r) {
    if(!equipment::isEquipmentIdentifier(r.projectId)||!equipment::isEquipmentIdentifier(r.revisionId)
        ||!r.rowVersion||r.setupJson.isEmpty()||r.setupJson.size()>MaximumEngineeringSetupBytes)return std::nullopt;
    // Identity/version alone cannot detect an in-place content change, including
    // changes observed through another repository connection.
    auto key=QCryptographicHash::hash(r.setupJson,QCryptographicHash::Sha256);
    key.append(QByteArray::number(r.setupJson.size()));
    if(auto cached=setupReadCache().find(key)){
        if(cached->summary.value("projectId").toString()!=r.projectId)return std::nullopt;
        return cached;
    }
    QJsonObject data;if(!decodeEngineeringSetup(r.setupJson,&data)||data.value("projectId").toString()!=r.projectId)return std::nullopt;
    const auto generated=data.value("generated").toObject();
    EngineeringSetupReadProjection result;
    if(!generated.isEmpty()){
        result.generationInputCurrent=generated.value("inputSha256").toString().toLatin1()==engineeringDigest(engineeringEditableSetup(data));
        result.generatedRevisionRowVersion=generated.value("revisionRowVersion").toString().toULongLong();
    }
    const auto bytes=QJsonDocument(setupSummary(std::move(data))).toJson(QJsonDocument::Compact);
    // Reparse the small result so no shared Qt container can keep the original
    // large JSON document, deleted base64 storage or generated baseline alive.
    result.summary=QJsonDocument::fromJson(bytes).object();
    setupReadCache().insert(key,result,bytes.size());return result;
}
EngineeringSetupReadCacheMetrics engineeringSetupReadCacheMetrics() {
    auto &cache=setupReadCache();QMutexLocker lock(&cache.mutex);return cache.metrics;
}
} // namespace powercommscada::project
