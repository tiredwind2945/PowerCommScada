#include "AuxiliaryPointMatching.h"
#include "powercommscada/project/SclAcquisition.h"
#include "powercommscada/project/EngineeringSetup.h"
#include "powercommscada/project/EngineeringAutomaticPointTable.h"
#include "EngineeringPointFields.h"
#include "powercommscada/project/PointNameRecognition.h"
#include "powercomm/pointtable/PointTableImport.h"
#include "powercomm/pointtable/XlsxPointTable.h"
#include "powercomm/pointtable/XlsPointTable.h"
#include <powercomm/app/semantic/matcher.h>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QMap>
#include <QSet>
#include <QHostAddress>
#include <QTimeZone>
#include <algorithm>
#include <limits>

namespace powercommscada::project {
namespace {
using Import=powercomm::pointtable::PointTableImport;
using namespace engineering_fields;
constexpr quint64 DefaultAnalogIoaStart=0x4001;
constexpr quint64 DefaultCounterIoaStart=0x6401;
QString stable(QStringView prefix,const QStringList &parts) {
    QJsonArray values;for(const auto &part:parts)values.append(part);
    return prefix.toString()+QString::fromLatin1(engineeringDigest({{"keys",values}}).left(40));
}
QJsonObject object(QByteArrayView bytes) {return QJsonDocument::fromJson(bytes.toByteArray()).object();}
QJsonObject channelJson(const Channel &c) {return {{"nodeId",c.nodeId},{"protocolId",c.protocolId},{"enabled",c.enabled},
    {"iec104Client",c.iec104Client?QJsonValue(object(encodeIec104ClientSettings(*c.iec104Client))):QJsonValue(QJsonValue::Null)}};}
bool resolveSourceTypeId(const QString &explicitId, const QString &declaredType, int sheetTypeId, quint32 *typeId) {
    if (!explicitId.isEmpty()) return decimal(explicitId,255,typeId);
    if (sheetTypeId <= 0) return false;
    if (!declaredType.isEmpty()) {
        const auto ignore = [](QString,QString,QString){};
        const auto declared = pointType(declaredType,sheetTypeId,true,ignore);
        if (!declared || declared != pointType({},sheetTypeId,true,ignore)) return false;
    }
    *typeId = quint32(sheetTypeId);
    return true;
}
QJsonObject bindingIdentity(QJsonObject binding) {
    binding.remove("reportedName");
    return binding;
}

bool refreshReportedNames(const QJsonArray &previous, const QJsonArray &proposed, QJsonArray *current) {
    if (previous.size() != proposed.size()) return false;
    QHash<QString,QJsonObject> byId;
    for (qsizetype i = 0; i < previous.size(); ++i) {
        const auto binding = proposed.at(i).toObject();
        if (bindingIdentity(previous.at(i).toObject()) != bindingIdentity(binding)) return false;
        byId.insert(binding.value("bindingId").toString(), binding);
    }
    for (qsizetype i = 0; i < current->size(); ++i) {
        auto binding = current->at(i).toObject();
        const auto source = byId.value(binding.value("bindingId").toString());
        if (bindingIdentity(binding) != bindingIdentity(source)) continue;
        if (source.contains("reportedName")) binding.insert("reportedName",source.value("reportedName"));
        else binding.remove("reportedName");
        (*current)[i] = binding;
    }
    return true;
}
QJsonArray unitCandidates(const QString &name, LogicalPointType type) {
    if(type!=LogicalPointType::Analog&&type!=LogicalPointType::Counter)return {};
    if(name.contains(QStringLiteral("告警"))||name.contains(QStringLiteral("动作"))||name.contains(QStringLiteral("开关"))||name.contains(QStringLiteral("功率因数")))return {};
    if(name.contains(QStringLiteral("电压")))return {"V","kV"};
    if(name.contains(QStringLiteral("电流")))return {"A","mA","kA"};
    if(name.contains(QStringLiteral("无功")))return {"var","kvar","Mvar"};
    if(name.contains(QStringLiteral("有功"))||name.contains(QStringLiteral("功率")))return {"W","kW","MW"};
    if(name.contains(QStringLiteral("电能"))||name.contains(QStringLiteral("电量")))return {"Wh","kWh","MWh"};
    if(name.contains(QStringLiteral("温度")))return {QStringLiteral("℃")};
    if(name.contains(QStringLiteral("湿度")))return {"%"};
    if(name.contains(QStringLiteral("频率")))return {"Hz"};
    return {};
}
QJsonObject semanticMatch(const QString &pointId, const QString &sourceId, const QString &name) {
    namespace Semantic = PowerComm::App::Semantic;
    // The input deliberately does not assert position, polarity or state codes.
    // A name match is evidence for review, never an operating configuration.
    static const auto matcher = Semantic::defaultMatcher();
    Semantic::PointContext context;
    context.pointId=pointId; context.sourceId=sourceId; context.name=name;
    const auto result=matcher.parse(context);
    QJsonArray fields;
    for (auto it=result.fields.cbegin();it!=result.fields.cend();++it) {
        const auto &field=it.value();
        QJsonArray evidence;
        constexpr qsizetype maxEvidence=16;
        for (qsizetype i=0;i<qMin(maxEvidence,field.evidence.size());++i) {
            const auto &e=field.evidence[i];
            evidence.append(QJsonObject{{"source",e.source},{"scope",e.scope},{"version",e.version},{"value",e.value}});
        }
        const auto status=field.confirmation==Semantic::Confirmation::Confirmed ? QStringLiteral("confirmed")
            : field.confirmation==Semantic::Confirmation::Conflict ? QStringLiteral("conflict") : QStringLiteral("pending");
        fields.append(QJsonObject{{"field",Semantic::fieldName(it.key())},{"value",field.value},{"confirmation",status},
            {"evidence",evidence},{"evidenceTruncated",field.evidence.size()>maxEvidence}});
    }
    return {{"fields",fields}};
}
const QVector<QPair<QString,QStringList>> &stateDefaultTerms() {
    static const QVector<QPair<QString,QStringList>> terms{
        {"fault",{QStringLiteral("故障")}}, {"alarm",{QStringLiteral("告警")}},
        {"disconnect",{QStringLiteral("断线")}}, {"action",{QStringLiteral("动作")}},
        {"switch_position",{QStringLiteral("开关位置"),QStringLiteral("断路器位置"),QStringLiteral("刀闸位置")}}};
    return terms;
}
std::optional<SinglePointStateSemantics> stateDefaultCandidate(const QString &name, LogicalPointType type,
                                                               const QJsonObject &setup) {
    if(type!=LogicalPointType::SinglePoint)return std::nullopt;
    // Negated, recovery, spare and compound states must not be collapsed into
    // one positive meaning. Uncertain cases retain the raw value.
    for(const auto &term:{QStringLiteral("备用"),QStringLiteral("预留"),QStringLiteral("未"),QStringLiteral("不"),QStringLiteral("无"),QStringLiteral("非"),QStringLiteral("正常"),QStringLiteral("恢复"),QStringLiteral("复归"),QStringLiteral("解除"),QStringLiteral("消失"),QStringLiteral("闭锁"),QStringLiteral("禁止"),QStringLiteral("退出"),QStringLiteral("异常")})
        if(name.contains(term))return std::nullopt;
    namespace Semantic=PowerComm::App::Semantic;
    static const auto matcher=[] {
        Semantic::Matcher m;
        for(const auto &entry:stateDefaultTerms())
            m.addConcept({entry.first,entry.second.first(),entry.second.mid(1),Semantic::Field::Attribute,{}, {},QStringLiteral("1")});
        return m;
    }();
    Semantic::PointContext context;context.name=name;
    const auto parsed=matcher.parse(context);const auto field=parsed.fields.constFind(Semantic::Field::Attribute);
    if(field==parsed.fields.cend()||field->confirmation==Semantic::Confirmation::Conflict)return std::nullopt;
    // A category word in an equipment name does not necessarily describe the
    // point's state (for example, "故障录波器运行"). Accept exactly one hit
    // only when that hit ends the name; all other cases require review.
    if(field->evidence.size()!=1)return std::nullopt;
    const auto evidence=field->evidence.first().source;
    if(!evidence.startsWith(QStringLiteral("name:")))return std::nullopt;
    const auto matched=evidence.mid(5);
    if(matched.isEmpty()||!name.trimmed().endsWith(matched))return std::nullopt;
    const auto category=field->value;
    const QMap<QString,QPair<QString,QString>> defaults{
        {"fault",{QStringLiteral("正常"),QStringLiteral("故障")}},
        {"alarm",{QStringLiteral("正常"),QStringLiteral("告警")}},
        {"disconnect",{QStringLiteral("未断线"),QStringLiteral("断线")}},
        {"action",{QStringLiteral("未动作"),QStringLiteral("动作")}},
        {"switch_position",{QStringLiteral("分"),QStringLiteral("合")}}};
    auto texts=defaults.value(category);if(texts.first.isEmpty())return std::nullopt;
    for(const auto &v:setup.value("stateDefaults").toObject().value("rules").toArray()) {
        const auto rule=v.toObject();if(rule.value("category").toString()!=category)continue;
        if(!rule.value("enabled").toBool())return std::nullopt;
        texts={rule.value("falseText").toString(),rule.value("trueText").toString()};break;
    }
    const auto fingerprint=engineeringDigest({{"implementationVersion",2},{"category",category},
        {"enabled",true},{"falseText",texts.first},{"trueText",texts.second}});
    return SinglePointStateSemantics{texts.first,texts.second,QStringLiteral("default"),
        QStringLiteral("2-")+QString::fromLatin1(fingerprint.left(62)),category};
}
QJsonValue stateDefaultJson(const std::optional<SinglePointStateSemantics> &value, const QString &name) {
    if(!value)return QJsonValue(QJsonValue::Null);
    QStringList hits;for(const auto &entry:stateDefaultTerms())if(entry.first==value->category)
        for(const auto &term:entry.second)if(name.contains(term))hits.append(term);
    return QJsonObject{{"category",value->category},{"falseText",value->falseText},{"trueText",value->trueText},
        {"origin",value->origin},{"ruleVersion",value->ruleVersion},{"evidence",QJsonArray::fromStringList(hits)}};
}
QJsonObject pointJson(const LogicalPoint &p) {return {{"type",logicalPointTypeName(p.type)},{"name",p.name},{"unit",p.unit},
    {"inputs",QJsonDocument::fromJson(encodeIec104InputBindings(p.iec104Inputs)).array()},
    {"historyPolicy",p.historyPolicy?QJsonValue(object(encodeHistoryRecordPolicy(*p.historyPolicy))):QJsonValue(QJsonValue::Null)}};}
QString category(const QString &value) {
    static const QMap<QString,QString> names={{"general","general"},{"通用","general"},{"通用设备","general"},
        {"fire","fire"},{"消防","fire"},{"security","security"},{"安防","security"},
        {"monitoring","monitoring"},{"在线监测","monitoring"},
        {"environment","environment"},{"动环","environment"},{"环境","environment"},
        {"power","power"},{"电源","power"},{"water","water"},{"给排水","water"},
        {"lighting","lighting"},{"照明","lighting"}};
    return names.value(value.trimmed().toCaseFolded());
}

void enrichFileSamples(QJsonArray &files,const QJsonArray &rows,const QMap<QString,LogicalPoint> &existingPoints) {
    // Each file has only a few preview samples. Index the rows once rather
    // than rescanning the full 100k-point result for every sample.
    QHash<QPair<QPair<QString,QString>,QPair<QString,int>>,QString> rowPoints;
    for(const auto &v:rows){const auto row=v.toObject();rowPoints.insert(qMakePair(qMakePair(row["channelId"].toString(),row["fileId"].toString()),qMakePair(row["sourceSheet"].toString(),row["row"].toInt())),row["pointId"].toString());}
    for(int fileIndex=0;fileIndex<files.size();++fileIndex) {
        auto file=files[fileIndex].toObject();auto samples=file.value("sampleRows").toArray();
        for(int sampleIndex=0;sampleIndex<samples.size();++sampleIndex){auto sample=samples[sampleIndex].toObject();
            const auto key=qMakePair(qMakePair(file["channelId"].toString(),file["fileId"].toString()),qMakePair(file["sheetName"].toString(),sample["row"].toInt()));
            const auto pointId=rowPoints.constFind(key);
            if(pointId!=rowPoints.cend()){const auto point=existingPoints.value(*pointId);for(const auto &binding:point.iec104Inputs)
                if(binding.enabled&&binding.channelId==file.value("channelId")){sample.insert("resultIoa",int(binding.ioa));break;}}
            samples[sampleIndex]=sample;}
        file.insert("sampleRows",samples);files[fileIndex]=file;
    }
}
struct Planner {
    const EngineeringSnapshot &snapshot;
    QStringList nodes;
    EngineeringPlanDetail detail;
    QJsonObject data,old,resolutions;
    QJsonArray issues,warnings,files,rows;
    QJsonArray identityReviews;
    QMap<QString,Channel> channels;
    QMap<QString,LogicalPoint> points;
    QJsonObject baselineChannels,baselinePoints,baselineEquipment,baselineScreens,origins,screenKeys;
    QMap<QString,QJsonObject> devices;
    QHash<QString,QString> pointNotes;
    QVector<auxiliary_matching::Output> outputs;
    bool importingOutputs() const {
        return data["scheme"] == "auxiliary" && old.isEmpty()
            && snapshot.project.activeRevisionId.isEmpty() && snapshot.project.status == ProjectStatus::PendingActivation;
    }
    QMap<QPair<QString,QString>, QPair<QString,QJsonObject>> previousOriginBySource;
    QMap<QString,QString> previousStationByCode;
    QMap<QPair<QString,QPair<QString,QString>>,QString> previousDeviceBySource;
    QHash<QString, const LogicalPoint *> existingPointById;
    QMap<QString,equipment::Station> stations;
    QMap<QString,QString> pointCategories,pointEquipment,automaticEquipment;
    // Reuse deterministic IDs within one plan, with a fixed bound for inputs
    // that assign a different device to every point.
    QHash<QString,QString> generatedStationIds;
    QHash<QPair<QString,QPair<QString,QString>>,QString> generatedDeviceIds;
    QHash<QString,bool> addressValidity,timeZoneValidity;
    QHash<QString,Channel> validatedChannels;
    QSet<QString> importedPoints,missingNodeChannels;
    QMap<QString,QPair<QString,QString>> changedAutomaticFiles;
    // A file can have multiple historical hashes; retain whether they differ
    // so that any mismatch still triggers the same review as the full scan.
    QHash<QString,QPair<QJsonValue,bool>> automaticSourceHashes;
    QSet<quint32> monitorIndexes;
    QHash<QPair<QString,QString>,int> fileCheckSamples;
    int rowCount=0,issueCount=0,unassignedCount=0;
    bool inputReadIncomplete=false,sourceIdentityIncomplete=false;

    void issue(QString code,QString message,QString target="sources",QString channelId={},QString fileId={},int row=0,QString field={},QString key={}) {
        ++issueCount;if(issues.size()>=1000){if(code=="ROW_LIMIT"||code=="ROW_LIMIT_EXCEEDED"||code=="FILE_ROW_LIMIT")issues[999]=QJsonObject{{"code",code},{"message",message},{"target",target},{"channelId",channelId},{"fileId",fileId},{"row",row},{"field",field},{"resolutionKey",key}};return;}
        issues.append(QJsonObject{{"code",code},{"message",message},{"target",target},{"channelId",channelId},
            {"fileId",fileId},{"row",row},{"field",field},{"resolutionKey",key}});
    }
    QJsonObject merge(const QString &kind,const QString &id,const QJsonObject &previous,
        const QJsonObject &current,const QJsonObject &proposed) {
        if(previous.isEmpty()) {
            if(current.isEmpty())return proposed;
            const auto key=kind+"."+id,choice=resolutions.value(key).toString();
            if(choice=="use_source")return proposed;
            if(choice!="keep_manual")issue("UNOWNED_COLLISION",QStringLiteral("生成对象与已有人工对象冲突：%1").arg(id),"conflicts",{}, {},0,{},key);
            return current;
        }
        if(current.isEmpty()) {
            const auto key=kind+"."+id+".missing";
            const auto choice=resolutions.value(key).toString();
            if(choice=="use_source")return proposed;
            if(choice!="keep_manual")issue("MANUAL_REMOVAL",QStringLiteral("对象曾被人工移除，请确认是否重新生成：%1").arg(id),"conflicts",{}, {},0,{},key);
            return {};
        }
        auto result=current;
        QSet<QString> keys;for(auto i=previous.begin();i!=previous.end();++i)keys.insert(i.key());for(auto i=proposed.begin();i!=proposed.end();++i)keys.insert(i.key());
        for(const auto &field:keys) {
            const auto before=previous.value(field),now=current.value(field),next=proposed.value(field);
            if(kind=="point"&&field=="unit"&&now!=before) continue;
            if (kind=="equipment" && field=="pointBindings" && next!=before && now!=before
                && before.isArray() && now.isArray() && next.isArray()) {
                auto bindings=now.toArray();
                // A label refresh can follow the same binding through a
                // regeneration without touching bindings the user replaced.
                if (refreshReportedNames(before.toArray(),next.toArray(),&bindings)) {
                    result.insert(field,bindings);
                    continue;
                }
            }
            if(now==before) {if(next.isUndefined())result.remove(field);else result.insert(field,next);}
            else if(next!=before&&next!=now) {
                const auto key=kind+"."+id+"."+field,choice=resolutions.value(key).toString();
                if(choice=="use_source") {if(next.isUndefined())result.remove(field);else result.insert(field,next);}
                else if(choice!="keep_manual")issue("MANUAL_CONFLICT",QStringLiteral("来源与人工修改同时改变了 %1 的 %2，请选择保留人工值或采用来源").arg(id,field),"conflicts",{}, {},0,field,key);
            }
        }
        return result;
    }
    void readMms(const QJsonObject &source) {
        const auto channelId=source["channelId"].toString();
        const auto m=source["mms"].toObject();
        const auto original=data["sclOriginals"].toObject().value(m["sha256"].toString()).toObject();
        const auto fileId=original["fileId"].toString();
        auto reject=[&](QString code,QString message){inputReadIncomplete=true;issue(code,message,"sources",channelId,fileId);};
        Channel c;c.projectId=snapshot.project.projectId;c.revisionId=snapshot.revision.revisionId;c.channelId=channelId;c.enabled=true;c.protocolId="iec61850";
        c.nodeId=source["nodeId"].toString();if(c.nodeId.isEmpty()&&nodes.size()==1)c.nodeId=nodes.first();
        if(!nodes.contains(c.nodeId)){reject("NODE_REQUIRED",QStringLiteral("请选择已登记的采集节点"));return;}
        const QHostAddress remote(source["remoteAddress"].toString());
        if(remote.isNull()||remote==QHostAddress::Any||remote==QHostAddress::AnyIPv4||remote==QHostAddress::AnyIPv6||remote.isMulticast()||!source["port"].toInt()){reject("MMS_ENDPOINT_INVALID",QStringLiteral("请核对 MMS 装置 IP 和端口"));return;}
        const auto selection=selectSclPoints(source,data["sclOriginals"].toObject());
        if(!selection.error.isEmpty()){reject("MMS_SELECTION_INVALID",selection.error);return;}
        channels.insert(channelId,c);
        const auto stationCode=source["stationCode"].toString().isEmpty()?QString("site"):source["stationCode"].toString();
        const auto stationId=previousStationByCode.value(stationCode,stable(u"s-",{c.projectId,stationCode}));
        const auto stationName=source["stationName"].toString().isEmpty()?snapshot.project.name:source["stationName"].toString();
        stations.insert(stationId,{stationId,stationName,stationCode,{}});
        int index=0;
        for(const auto &v:selection.points) {
            const auto item=v.toObject();++index;
            const auto sourceKey=m["ied"].toString()+"/"+m["accessPoint"].toString()+"/"+item["key"].toString();
            const auto previous=previousOriginBySource.constFind({channelId,sourceKey});
            const auto id=previous==previousOriginBySource.cend()?item["id"].toString():previous->first;
            LogicalPoint p;p.projectId=c.projectId;p.revisionId=c.revisionId;p.pointId=id;
            p.name=item["name"].toString().trimmed();if(p.name.isEmpty())p.name=item["key"].toString();
            p.name=p.name.left(200);const auto type=item["type"].toString();
            p.type=type=="single_point"?LogicalPointType::SinglePoint:type=="double_point"?LogicalPointType::DoublePoint:LogicalPointType::Analog;
            if(const auto *prior=existingPointById.value(id,nullptr)){p.unit=prior->unit;p.historyPolicy=prior->historyPolicy;p.stateSemantics=prior->stateSemantics;}
            if(importedPoints.contains(id)){reject("MMS_POINT_DUPLICATE",QStringLiteral("MMS 来源身份重复"));return;}
            if(++rowCount>engineeringQuickRowLimit(data["scheme"].toString())){reject("ROW_LIMIT",QStringLiteral("采集点超过工程容量"));return;}
            importedPoints.insert(id);points.insert(id,p);
            const auto priorOrigin=old["origins"].toObject().value(id).toObject();
            const auto oldType=old["points"].toObject().value(id).toObject()["type"];
            const auto review="point."+id+".mms-change";
            if(!priorOrigin.isEmpty() && (oldType!=logicalPointTypeName(p.type)||priorOrigin["mmsType"]!=type) && resolutions.value(review)!="use_source")
                issue("MMS_TYPE_CHANGED",QStringLiteral("MMS 测点类型已变化，请复核设备、告警和转发引用"),"conflicts",channelId,fileId,index,{},review);
            origins.insert(id,QJsonObject{{"channelId",channelId},{"fileId",fileId},{"row",index},{"sourcePointKey",sourceKey},{"mmsType",type},
                {"equipmentId",""},{"equipmentCode",""},{"stationCode",stationCode},{"stationId",stationId},{"unassigned",true}});
            rows.append(QJsonObject{{"pointId",id},{"fileId",fileId},{"channelId",channelId},{"row",index},{"sourcePointKey",sourceKey},{"name",p.name},{"type",logicalPointTypeName(p.type)}});
        }
    }
    bool identitySourceChanged(const QJsonObject &source,const QJsonObject &file) {
        const auto channelId=source.value("channelId").toString(),fileId=file.value("fileId").toString();
        const auto found=automaticSourceHashes.constFind(fileId);
        if(found!=automaticSourceHashes.cend()&&(found->second||found->first!=file.value("sha256"))) {
            changedAutomaticFiles.insert(fileId,qMakePair(channelId,file.value("sha256").toString()));return true;
        }
        return false;
    }
    void verifyChangedAutomaticFiles() {
        if(changedAutomaticFiles.isEmpty())return;
        const auto previousOrigins=old.value("origins").toObject(),previousPoints=old.value("points").toObject();
        QMap<QString,QSet<QString>> previousByFile,candidatesByFile;
        for(auto it=previousOrigins.begin();it!=previousOrigins.end();++it){const auto origin=it.value().toObject();
            const auto fileId=origin.value("fileId").toString();
            if(changedAutomaticFiles.contains(fileId)&&origin.contains("autoSourceSha256"))previousByFile[fileId].insert(it.key());}
        for(const auto &value:rows){const auto row=value.toObject();const auto fileId=row.value("fileId").toString();
            if(changedAutomaticFiles.contains(fileId))candidatesByFile[fileId].insert(row.value("pointId").toString());}
        for(auto it=changedAutomaticFiles.begin();it!=changedAutomaticFiles.end();++it){
            const auto fileId=it.key();const auto previous=previousByFile.value(fileId),candidates=candidatesByFile.value(fileId);
            bool comparable=!previous.isEmpty()&&previous==candidates;
            QJsonObject evidencePoints;QJsonArray changes;
            auto ids=previous.values();std::sort(ids.begin(),ids.end());
            for(const auto &id:ids){
                const auto origin=origins.value(id).toObject(),before=previousPoints.value(id).toObject();
                if(!points.contains(id)||origin.value("fileId")!=fileId||origin.value("autoSourceSha256")!=it.value().second){comparable=false;break;}
                const auto after=pointJson(points.value(id));
                for(const auto &field:{"type","inputs"})if(before.value(field)!=after.value(field)){comparable=false;break;}
                if(!comparable)break;
                const auto *current=existingPointById.value(id,nullptr);
                if(!current){comparable=false;break;}
                auto currentEvidence=pointJson(*current);currentEvidence.insert("stateSemantics",current->stateSemantics
                    ? QJsonValue(object(encodeSinglePointStateSemantics(*current->stateSemantics))) : QJsonValue(QJsonValue::Null));
                evidencePoints.insert(id,QJsonObject{{"before",before},{"after",after},{"current",currentEvidence}});
                if(before.value("name")!=after.value("name")||before.value("unit")!=after.value("unit"))changes.append(QJsonObject{{"pointId",id},{"sheetName",origin.value("sourceSheet")},
                    {"row",origin.value("row")},{"oldName",before.value("name")},{"currentName",current->name},{"newName",after.value("name")},
                    {"oldUnit",before.value("unit")},{"currentUnit",current->unit},{"newUnit",after.value("unit")},
                    {"type",after.value("type")},{"ioa",after.value("inputs").toArray().first().toObject().value("ioa")}});
            }
            if(comparable&&!changes.isEmpty()){
                const auto key=QStringLiteral("auto-identity.")+QString::fromLatin1(engineeringDigest({{"fileId",fileId},{"channelId",it.value().first},
                    {"fileSha256",it.value().second},{"points",evidencePoints}}));
                if(resolutions.value(key)!="use_source"){
                    identityReviews.append(QJsonObject{{"fileId",fileId},{"channelId",it.value().first},{"resolutionKey",key},
                        {"pointCount",previous.size()},{"changes",changes}});
                    inputReadIncomplete=true;sourceIdentityIncomplete=true;
                    issue("AUTO_IDENTITY_REVIEW",QStringLiteral("新点表中 %1 个点的名称或单位发生变化。请逐项核对是否仍是同一个现场点，再决定是否保留原有点位关联。").arg(changes.size()),"mapping",it.value().first,fileId,0,{},key);
                }
            } else if(!comparable){inputReadIncomplete=true;sourceIdentityIncomplete=true;
                issue("AUTO_IDENTITY_SOURCE_CHANGED",QStringLiteral("点表中的点数、顺序、类型或地址有变化，当前无法安全确认原点对应关系；已保留原有配置，请核对点表和现场资料。"),"mapping",it.value().first,fileId);}
        }
    }
    void readFile(const QJsonObject &source,const QJsonObject &file,QMap<int,quint64> *typedSequences=nullptr,int *sharedFileRows=nullptr,int *sharedScanRows=nullptr,const QJsonArray *knownSheets=nullptr,powercomm::pointtable::XlsxPointTable::Session *xlsx=nullptr) {
        int localFileRows=0,localScanRows=0;int &fileRows=sharedFileRows?*sharedFileRows:localFileRows;int &scanRows=sharedScanRows?*sharedScanRows:localScanRows;
        const auto channelId=source.value("channelId").toString(),fileId=file.value("fileId").toString();
        identitySourceChanged(source,file);
        const auto raw=QByteArray::fromBase64(file.value("contentBase64").toString().toLatin1());
        powercomm::pointtable::XlsxPointTable::Session ownedXlsx(raw);
        if(!xlsx)xlsx=&ownedXlsx;
        QStringList headers;QJsonObject mapping=file.value("mapping").toObject();QJsonArray sheetNames,samples;
        QString sheet=file.value("sheetName").toString();const int headerRow=file.value("headerRow").toInt();
        if(file.value("format")=="xlsx"||file.value("format")=="xls") {
            if(knownSheets)sheetNames=*knownSheets;
            else {
                const auto inspected=file.value("format")=="xls"?powercomm::pointtable::XlsPointTable::inspect(raw):xlsx->inspect();
                if(!inspected.valid){inputReadIncomplete=true;issue(inspected.code,inspected.message,"mapping",channelId,fileId);return;}
                sheetNames=inspected.sheets;
            }
            if(sheet.isEmpty()&&sheetNames.size()==1)sheet=sheetNames.first().toObject().value("name").toString();
            if(sheet.isEmpty()) {
                files.append(QJsonObject{{"fileId",fileId},{"channelId",channelId},{"sheets",sheetNames},{"headers",QJsonArray{}},{"mapping",mapping},{"sampleRows",QJsonArray{}}});
                inputReadIncomplete=true;issue("SHEET_REQUIRED",QStringLiteral("请选择工作表"),"mapping",channelId,fileId);return;
            }
        }
        auto resolvedFile=file;resolvedFile["sheetName"]=sheet;
        QJsonObject sheetReview;QMap<QString,QJsonObject> unitGroups;
        for(const auto &v:file["sheetReviews"].toArray())if(v.toObject()["sheetName"].toString()==sheet)sheetReview=v.toObject();
        if(!sheetReview.isEmpty()&&!pointUnitReviewVersionCompatible(sheetReview.value("ruleVersion").toString())) {
            inputReadIncomplete=true;issue("POINT_REVIEW_STALE",QStringLiteral("点表识别规则已更新，请重新核对单位和地址"),"mapping",channelId,fileId);return;
        }
        resolvedFile["sheetReview"]=sheetReview;
        const auto addressReview=sheetReview.value("address").toObject();
        bool headerSeen=false,pointNumberWarned=false,requiredSourceIoa=false;
        quint64 sequenceIndex=0;int excludedRows=0,ordinalColumn=-1,pointNumberColumn=-1,reportedNameColumn=-1;
        powercomm::pointtable::PointTableSequence sourceSequence;
        auto consume=[&](const Import::Record &record) {
            if(++scanRows>11000){inputReadIncomplete=true;issue("FILE_ROW_LIMIT",QStringLiteral("单份点表超过 11000 记录扫描预算"),"mapping",channelId,fileId,record.row);return false;}
            if(record.row<headerRow)return true;
            if(!headerSeen) {
                headerSeen=true;headers=record.cells;
                if(headers.isEmpty()){inputReadIncomplete=true;issue("HEADER_EMPTY",QStringLiteral("表头为空"),"mapping",channelId,fileId,record.row);return false;}
                if (const auto error=sourceSequence.readHeader(headers)) {
                    inputReadIncomplete=true;issue(error->code,error->message,"mapping",channelId,fileId,record.row);return false;
                }
                ordinalColumn=sourceSequence.ordinalColumn();
                if(file.value("autoRecognize").toBool()&&file.value("format")=="xlsx"&&headerRow==1
                   &&(sheet==QStringLiteral("遥信")||sheet==QStringLiteral("遥测"))&&engineering_fields::isDeviceChannelPointTable(headers)) {
                    bool conventionalName=false;for(const auto &header:headers)conventionalName|=engineering_fields::headerMatches(u"name",header);
                    if(!mapping.contains("name")&&!conventionalName)for(int i=0;i<headers.size();++i)if(headers[i].trimmed().compare(QStringLiteral("装置ID"),Qt::CaseInsensitive)==0){mapping.insert("name",i);break;}
                    warnings.append(QJsonObject{{"code","DEVICE_CHANNEL_NOTES_SKIPPED"},{"message",QStringLiteral("%1 的表头外说明列未生成点位，请核对点名及现场地址。" ).arg(sheet)}});
                }
                mapping=resolveColumns(headers,mapping,[&](QString code,QString message,QString field){issue(code,message,"mapping",channelId,fileId,record.row,field);});
                const int nameColumn = mapping.value("name").toInt(-1);
                const int deviceColumn = mapping.value("equipmentName").toInt(-1);
                const auto explicitMapping = file.value("mapping").toObject();
                const bool monitoringTable = isMonitoringPointTable(headers)
                    && headers.value(nameColumn).simplified().remove(' ') == QStringLiteral("监控量名称");
                if (monitoringTable) reportedNameColumn = monitoringReportedNameColumn(headers);
                if (file.value("autoRecognize").toBool() && monitoringTable
                    && headers.value(deviceColumn).simplified().remove(' ') == QStringLiteral("设备名称")
                    && !mapping.contains("equipmentCode") && !explicitMapping.contains("equipmentName")
                    && source.value("equipmentCode").toString().isEmpty()
                    && file.value("defaults").toObject().value("equipmentCode").toString().isEmpty()) {
                    mapping.insert("equipmentCode",deviceColumn);
                    resolvedFile["inferredSourceDevice"] = true;
                }
                if(addressReview["mode"]=="column"&&addressReview["column"].toInt()>=headers.size()) {
                    inputReadIncomplete=true;issue("MAPPING_OUTSIDE",QStringLiteral("地址核对列超过表头宽度"),"mapping",channelId,fileId,record.row,"ioa");return false;
                }
                requiredSourceIoa = isProtocolAddressHeader(headers.value(mapping.value("ioa").toInt(-1)));
                for(int i=0;i<headers.size();++i)if(headers[i].trimmed()==QStringLiteral("点号")){pointNumberColumn=i;break;}
                if(addressReview.isEmpty()&&!mapping.contains("ioa")
                    && headers.contains(QStringLiteral("转发点号"))) {
                    warnings.append(QJsonObject{{"code","FORWARD_POINT_NUMBER_REVIEW"},{"message",
                        QStringLiteral("%1 的转发点号未用作 IEC104 采集地址。当前使用顺序编号，请按现场资料核对采集地址。").arg(sheet.isEmpty()?file.value("name").toString():sheet)}});
                }
                if(addressReview.isEmpty()&&!mapping.contains("ioa"))for(const auto &header:headers)if(header.trimmed().compare(QStringLiteral("RTU地址"),Qt::CaseInsensitive)==0) {
                    warnings.append(QJsonObject{{"code","RTU_ADDRESS_REVIEW"},{"message",QStringLiteral("%1 的 RTU地址 列尚未用作采集地址。请在单位与地址批量核对中确认原列为绝对地址还是偏移量；当前使用原有默认规则。").arg(sheet)}});break;
                }
                return true;
            }
            bool blank=true;for(const auto &cell:record.cells)blank&=cell.trimmed().isEmpty();if(blank&&record.errors.isEmpty())return true;
            if(file.contains("dataEndRow")&&record.row>file.value("dataEndRow").toInt()){++excludedRows;return true;}
            const auto ordinal=ordinalColumn>=0&&ordinalColumn<record.cells.size()?record.cells[ordinalColumn].trimmed():QString{};
            if(file.value("autoRecognize").toBool()&&ordinalColumn>=0&&record.errors.isEmpty()
                &&(ordinal==QStringLiteral("编制")||ordinal==QStringLiteral("审核"))){++excludedRows;return true;}
            if(++fileRows>MaximumEngineeringFileRows){inputReadIncomplete=true;issue("ROW_LIMIT_EXCEEDED",QStringLiteral("单份点表超过 %1 行").arg(MaximumEngineeringFileRows),"mapping",channelId,fileId,record.row);return false;}
            ++sequenceIndex;
            if(++rowCount>engineeringQuickRowLimit(data["scheme"].toString())){inputReadIncomplete=true;issue("ROW_LIMIT",QStringLiteral("本次全部点表超过 %1 行").arg(engineeringQuickRowLimit(data["scheme"].toString())),"sources",channelId,fileId,record.row);return false;}
            if(samples.size()<5)samples.append(QJsonObject{{"row",record.row},{"cells",QJsonArray::fromStringList(record.cells)}});
            if(record.cells.size()!=headers.size()) {sourceIdentityIncomplete=true;issue("ROW_WIDTH",QStringLiteral("数据列数与表头不一致"),"mapping",channelId,fileId,record.row);return true;}
            if(!record.errors.isEmpty()) {sourceIdentityIncomplete=true;for(const auto &v:record.errors){const auto e=v.toObject();issue(e.value("code").toString(),e.value("message").toString(),"mapping",channelId,fileId,record.row);}return true;}
            if (const auto error=sourceSequence.readRow(record.cells,record.row,sheet.isEmpty()?file.value("name").toString():sheet)) {
                inputReadIncomplete=true;sourceIdentityIncomplete=true;
                issue(error->code,error->message,"mapping",channelId,fileId,record.row);return true;
            }
            auto sourceCell=[&](const QString &field) {
                if(mapping.contains(field)){const int index=mapping.value(field).toInt();if(index>=0&&index<record.cells.size()&&!record.cells[index].trimmed().isEmpty())return record.cells[index].trimmed();}
                return file.value("defaults").toObject().value(field).toString().trimmed();
            };
            auto cell=[&](const QString &field) {
                if(field=="ioa"&&!addressReview.isEmpty()) {
                    qint64 address=-1;quint32 rawAddress=0;
                    if(addressReview["mode"]=="sequence")address=qint64(addressReview["start"].toInt())+sequenceIndex-1;
                    else if(decimal(record.cells.value(addressReview["column"].toInt()).trimmed(),16777215,&rawAddress))address=qint64(rawAddress)+addressReview["offset"].toInt();
                    return address>=0&&address<=16777215?QString::number(address):QStringLiteral("invalid-reviewed-address");
                }
                const auto value = sourceCell(field);
                if (field == "ioa" && requiredSourceIoa && value.isEmpty())
                    return QStringLiteral("missing-source-address");
                return value;
            };
            quint32 reviewTypeId=0;
            const bool reviewTypeValid=resolveSourceTypeId(cell("typeId"),cell("type"),file.value("autoDefaultTypeId").toInt(),&reviewTypeId);
            const auto reviewType=pointType(cell("type"),reviewTypeId,reviewTypeValid,[](QString,QString,QString){});
            const auto signal=recognizePointName(cell("name"),sheet)["signal"].toObject();
            if(reviewType&&*reviewType==LogicalPointType::Analog&&signal["status"]=="matched"&&signal["typeHint"]=="analog") {
                const auto id=signal["id"].toString();auto group=unitGroups.value(id,QJsonObject{{"signalId",id},{"label",signal["label"]},{"count",0},{"missing",0},{"examples",QJsonArray{}}});
                group["count"]=group["count"].toInt()+1;
                if(cell("unit").isEmpty()&&explicitNameUnit(cell("name"),*reviewType).isEmpty()) {
                    group["missing"]=group["missing"].toInt()+1;auto examples=group["examples"].toArray();
                    if(examples.size()<3)examples.append(QJsonObject{{"row",record.row},{"name",cell("name")}});group["examples"]=examples;
                }
                unitGroups[id]=group;
            }
            quint64 numbered=file.contains("ioaStart")?quint64(file.value("ioaStart").toInt())+sequenceIndex-1:0;
            if(typedSequences&&file.contains("ioaStart")) {
                int group=-1;quint64 base=0;
                if(reviewType==LogicalPointType::SinglePoint||reviewType==LogicalPointType::DoublePoint){group=0;base=quint64(file.value("ioaStart").toInt());}
                else if(reviewType==LogicalPointType::Analog){group=1;base=DefaultAnalogIoaStart;}
                else if(reviewType==LogicalPointType::Counter){group=2;base=DefaultCounterIoaStart;}
                if(group>=0)numbered=base+(*typedSequences)[group]++;
                else numbered=quint64(16777216);
            }
            quint32 sourceNumber=0;
            if(!pointNumberWarned&&pointNumberColumn>=0&&cell("ioa").isEmpty()&&file.contains("ioaStart")
                &&decimal(record.cells.value(pointNumberColumn).trimmed(),16777215,&sourceNumber)
                &&sourceNumber!=sequenceIndex&&sourceNumber+1!=sequenceIndex&&numbered<=16777215) {
                pointNumberWarned=true;
                warnings.append(QJsonObject{{"code","POINT_NUMBER_SEQUENCE_DIFFERENCE"},{"message",
                    QStringLiteral("%1 第 %2 行的点号为 %3，按当前数据行顺序生成的 IOA 为 %4。点号列未作为协议地址；请核对地址规则，如点号就是 IOA，请显式映射信息体地址列。")
                        .arg(sheet.isEmpty()?file.value("name").toString():sheet).arg(record.row).arg(sourceNumber).arg(numbered)}});
            }
            if(!samples.isEmpty()&&samples.last().toObject().value("row").toInt()==record.row) {
                const auto value=cell("ioa");quint32 candidate=0;const bool sequential=value.isEmpty()&&file.contains("ioaStart");
                if(sequential?(numbered<=16777215&&(candidate=quint32(numbered),true)):decimal(value,16777215,&candidate)) {
                    auto sample=samples.last().toObject();sample.insert("plannedIoa",int(candidate));sample.insert("ioaSource",addressReview.isEmpty()?(sequential?"sequence":"explicit"):addressReview["mode"]=="column"?"column_offset":"sequence_review");samples[samples.size()-1]=sample;
                }
            }
            readRow(source,resolvedFile,record.row,cell,numbered,reviewTypeId,reviewTypeValid,
                record.cells.value(reportedNameColumn).trimmed(),record.cells.value(headers.indexOf("备注")).left(512));
            return true;
        };
        Import::ReadError error;
        if(file.value("format")=="xlsx")error=xlsx->readRecords(sheet,headerRow,consume,file.value("autoRecognize").toBool());
        else if(file.value("format")=="xls")error=powercomm::pointtable::XlsPointTable::readRecords(raw,sheet,headerRow,consume,{},11000);
        else if(file.value("format")=="txt")error=Import::readTextRecords(raw,headerRow,consume,{},11000);
        else error=Import::readRecords(raw,file.value("format")=="tsv"?QChar('\t'):QChar(','),consume,{},11000);
        if(!error.code.isEmpty()){inputReadIncomplete=true;issue(error.code,error.message,"mapping",channelId,fileId,error.row);}
        if(!headerSeen&&error.code.isEmpty()){inputReadIncomplete=true;issue("HEADER_MISSING",QStringLiteral("未找到指定表头行"),"mapping",channelId,fileId);}
        QJsonArray headings;for(int i=0;i<headers.size();++i)headings.append(QJsonObject{{"index",i},{"name",headers[i]}});
        QJsonArray unitReviewGroups;for(const auto &group:unitGroups)unitReviewGroups.append(group);
        for(const auto &u:sheetReview.value("units").toArray())if(!unitGroups.contains(u.toObject()["signalId"].toString()))
            issue("UNIT_REVIEW_UNUSED",QStringLiteral("单位核对项没有对应的模拟量测点，请重新检查工作表"),"mapping",channelId,fileId,0,"unit");
        files.append(QJsonObject{{"fileId",fileId},{"channelId",channelId},{"sheetName",sheet},{"sheets",sheetNames},{"headers",headings},{"mapping",mapping},{"sampleRows",samples},{"excludedRows",excludedRows},
            {"review",QJsonObject{{"ruleVersion",pointNameRuleVersion()},{"units",unitReviewGroups},{"rowCount",int(sequenceIndex)},{"settings",sheetReview}}}});
    }
    void readAutomaticFile(const QJsonObject &source,const QJsonObject &file) {
        identitySourceChanged(source,file);
        const auto format=file.value("format").toString();
        QMap<int,quint64> typedSequences;int fileRows=0,scanRows=0;
        if(format!="xlsx"&&format!="xls"){readFile(source,file,&typedSequences,&fileRows,&scanRows);return;}
        const auto raw=QByteArray::fromBase64(file.value("contentBase64").toString().toLatin1());
        powercomm::pointtable::XlsxPointTable::Session session(raw);auto *xlsx=&session;
        const auto inspected=format=="xls"?powercomm::pointtable::XlsPointTable::inspect(raw):xlsx->inspect();
        if(!inspected.valid){inputReadIncomplete=true;issue(inspected.code,inspected.message,"mapping",source.value("channelId").toString(),file.value("fileId").toString());return;}
        const auto explicitSheet=file.value("sheetName").toString();
        const auto selected=engineeringAutomaticSheets(inspected.sheets,explicitSheet);
        if(selected.isEmpty()){readFile(source,file,&typedSequences,&fileRows,&scanRows,&inspected.sheets,xlsx);return;}
        for(const auto &sheet:selected){
            auto part=file;part["sheetName"]=sheet;
            if(explicitSheet.isEmpty()){
                const auto header=engineeringAutomaticHeader(raw,format,sheet,xlsx);
                if(!header.row){
                    inputReadIncomplete=true;
                    const auto channelId=source.value("channelId").toString(),fileId=file.value("fileId").toString();
                    issue(header.code,header.message,"mapping",channelId,fileId);
                    files.append(QJsonObject{{"fileId",fileId},{"channelId",channelId},{"sheetName",sheet},
                        {"sheets",inspected.sheets},{"headers",QJsonArray{}},{"mapping",file.value("mapping")},{"sampleRows",QJsonArray{}}});
                    continue;
                }
                part["headerRow"]=header.row;
            }
            if(!part.contains("ioaStart"))part["ioaStart"]=1;
            // Reuse the validated archive and sheet directory within this file.
            // Each selected sheet still validates every actual input row.
            part["autoDefaultTypeId"]=engineeringAutomaticSheetType(sheet);readFile(source,part,&typedSequences,&fileRows,&scanRows,&inspected.sheets,xlsx);
            if(fileRows>MaximumEngineeringFileRows||scanRows>11000||rowCount>engineeringQuickRowLimit(data["scheme"].toString()))break;
        }
        for(const auto &v:inspected.sheets){const auto originalName=v.toObject().value("name").toString();const auto name=originalName.trimmed();
            if(!explicitSheet.isEmpty()||selected.contains(originalName))continue;
            if(name==QStringLiteral("遥控表")||name==QStringLiteral("遥控")||name==QStringLiteral("遥调表")||name==QStringLiteral("遥调"))
            {
                if (importingOutputs()) {
                    auxiliary_matching::SheetReader reader;
                    const auto before = outputs.size();
                    bool valid = true, trailingNotes = false;
                    const auto consume = [&](const Import::Record &r) {
                        // Only named columns participate. The Excel reader has already discarded
                        // trailing cells, which can hold free-form operating notes on an output sheet.
                        const bool extra = format=="xlsx" && !reader.headers.isEmpty() && r.errors.size()==1
                            && r.errors.first().toObject()["code"]=="ROW_COLUMN_COUNT"
                            && r.errors.first().toObject()["column"].toInt(-1)==reader.headers.size();
                        trailingNotes |= extra;
                        valid = ++scanRows <= 11000 && (r.errors.isEmpty() || extra)
                            && reader.append(source["channelId"].toString(),originalName,r.cells,r.row,outputs);
                        return valid;
                    };
                    const auto error = format=="xls"
                        ? powercomm::pointtable::XlsPointTable::readRecords(raw,originalName,1,consume,{},11000)
                        : xlsx->readRecords(originalName,1,consume,true);
                    if (trailingNotes) warnings.append(QJsonObject{{"code","CONTROL_NOTES_REVIEW"},{"message",
                        QStringLiteral("%1 有表头以外的补充说明，未用作命令参数。请按原表核对主从关系和联动限制。").arg(name)}});
                    if (!valid || reader.headers.isEmpty() || !error.code.isEmpty()) {
                        outputs.resize(before);
                        warnings.append(QJsonObject{{"code","CONTROL_SHEET_REVIEW"},{"message",
                            QStringLiteral("%1 表头、数据或行数异常，未自动关联，请核对原表。").arg(name)}});
                    }
                } else if (detail==EngineeringPlanDetail::PointFileCheck)
                    warnings.append(QJsonObject{{"code","CONTROL_SHEET_SKIPPED"},{"message",
                        QStringLiteral("%1 不作为采集点导入，辅控首次建站时单独关联。").arg(name)}});
                else if (data["scheme"]!="auxiliary")
                    warnings.append(QJsonObject{{"code","CONTROL_SHEET_SKIPPED"},{"message",
                        QStringLiteral("%1 未自动生成控制点；控制配置需另行核对。").arg(name)}});
            }
            else if(name==QStringLiteral("电度表")||name==QStringLiteral("电度")||name==QStringLiteral("累计量表")||name==QStringLiteral("累计量"))
                warnings.append(QJsonObject{{"code","COUNTER_SHEET_SKIPPED"},{"message",QStringLiteral("%1 未自动生成；电度类型需明确核对。").arg(name)}});
            else warnings.append(QJsonObject{{"code","SHEET_SKIPPED"},{"message",QStringLiteral("工作表 %1 未自动识别，未导入；请核对是否需要单独选择。").arg(name)}});
        }
    }
    void readRow(const QJsonObject &source,const QJsonObject &file,int row,const std::function<QString(const QString &)> &cell,
        quint64 numbered,quint32 typeId,bool typeIdValid,const QString &reportedName,const QString &note) {
        const auto channelId=source.value("channelId").toString(),fileId=file.value("fileId").toString();
        const int before=issueCount;
        auto bad=[&](QString code,QString message,QString field){issue(code,message,"mapping",channelId,fileId,row,field);};
        quint32 ioa=0,monitorIndex=0;
        const auto monitorText=cell("monitorIndex");
        if(!monitorText.isEmpty()) {
            if(!decimal(monitorText,65535,&monitorIndex))bad("MONITOR_INDEX_INVALID",QStringLiteral("接收端监控索引须为 0–65535 的整数"),"monitorIndex");
            else if(monitorIndexes.contains(monitorIndex))bad("MONITOR_INDEX_DUPLICATE",QStringLiteral("接收端监控索引重复，请核对点表"),"monitorIndex");
            else monitorIndexes.insert(monitorIndex);
        }
        const auto explicitIoa=cell("ioa");const bool sequential=explicitIoa.isEmpty()&&file.contains("ioaStart");
        const bool ioaValid=sequential?(numbered<=16777215&&(ioa=quint32(numbered),true)):decimal(explicitIoa,16777215,&ioa);
        if(!ioaValid)bad("IOA_INVALID",QStringLiteral("须提供有效 IEC104 信息体地址"),"ioa");
        if(!typeIdValid)bad("TYPE_ID_REQUIRED",QStringLiteral("须明确提供 IEC104 类型标识，不能按名称猜测"),"typeId");
        const auto resolvedType=pointType(cell("type"),typeId,typeIdValid,bad);
        const auto type=resolvedType.value_or(LogicalPointType::Text);const bool typeKnown=resolvedType.has_value();
        auto equipmentCode=cell("equipmentCode").isEmpty()?source.value("equipmentCode").toString():cell("equipmentCode");
        bool explicitEquipment=!equipmentCode.isEmpty();
        const bool inferredSourceDevice=file.value("inferredSourceDevice").toBool();
        auto equipmentName=cell("equipmentName").isEmpty()?source.value("equipmentName").toString():cell("equipmentName");
        const auto name=cell("name");if(name.isEmpty()||name.size()>200)bad("POINT_NAME_REQUIRED",QStringLiteral("点名称为空或超过 200 字符"),"name");
        const auto recognition=recognizePointName(name,file["sheetName"].toString(),equipmentName);auto structure=pointNameStructure(recognition,equipmentName);
        if(data["scheme"]=="auxiliary" && !explicitEquipment) auxiliary_matching::completeGroup(structure,name);
        auto sourceKey=!cell("sourcePointId").isEmpty()?cell("sourcePointId"):!cell("pointId").isEmpty()?cell("pointId"):
            explicitEquipment&&!inferredSourceDevice&&!cell("propertyCode").isEmpty()?equipmentCode+"/"+cell("propertyCode"):QString{};
        const bool automaticIdentity=sourceKey.isEmpty()&&file.value("autoRecognize").toBool();
        if(automaticIdentity)sourceKey=stable(u"auto-src-",{fileId,file.value("sheetName").toString(),QString::number(row)});
        const auto prior=previousOriginBySource.constFind(qMakePair(channelId,sourceKey));
        const QJsonObject priorOrigin=prior==previousOriginBySource.cend()?QJsonObject{}:prior->second;
        if (inferredSourceDevice && !priorOrigin.isEmpty()) explicitEquipment=false;
        // A generic point name does not establish a physical device. Keep it
        // unassigned instead of fabricating a device (and an authorization
        // scope) for every row. Preserve the choice on subsequent imports.
        const bool unassigned=data.value("scheme")!="forward" && !explicitEquipment
            && (priorOrigin.value("unassigned").toBool()
                || (priorOrigin.isEmpty() && file.value("autoRecognize").toBool() && !structure["automatic"].toBool()));
        auto categoryText=cell("category").isEmpty()?source.value("category").toString():cell("category");
        if(!explicitEquipment&&!sourceKey.isEmpty()){
            const auto key=channelId+":"+source["stationCode"].toString()+":"+(structure["automatic"].toBool()?structure["deviceId"].toString()+":"+structure["groupName"].toString():sourceKey);
            if(!priorOrigin.isEmpty())equipmentCode=priorOrigin["equipmentCode"].toString();
            else {
                const auto existing=automaticEquipment.constFind(key);
                equipmentCode=existing==automaticEquipment.cend()?stable(u"auto-",{channelId,sourceKey}):existing.value();
            }
            automaticEquipment[key]=equipmentCode;
            if(equipmentName.isEmpty())equipmentName=structure["groupName"].toString().left(128);
            if(categoryText.isEmpty()||(cell("category").isEmpty()&&categoryText=="general"))categoryText=structure["module"].toString();
            if(!priorOrigin.isEmpty()){
                const auto device=old["equipment"].toObject()[priorOrigin["equipmentId"].toString()].toObject();
                if(!device.isEmpty()){equipmentName=device["name"].toString();categoryText=device["category"].toString();}
            }
        }
        if(!unassigned&&equipmentCode.isEmpty()&&!sourceKey.isEmpty())bad("EQUIPMENT_CODE_REQUIRED",QStringLiteral("自动分组需要稳定源点编码，也可明确提供设备编码"),"equipmentCode");
        const auto categoryId=category(categoryText);if(categoryId.isEmpty())bad("CATEGORY_REQUIRED",QStringLiteral("请选择明确的设备类别，或选择通用设备"),"category");
        structure["application"]=unassigned?"unassigned":explicitEquipment||!priorOrigin.isEmpty()?"preserved":structure["automatic"].toBool()?"generated":"separate";
        if(sourceKey.isEmpty()){sourceIdentityIncomplete=true;bad("SOURCE_KEY_REQUIRED",QStringLiteral("请映射稳定的源点编码，或同时提供设备编码与属性编码；信息体地址不能作为业务点身份"),"sourcePointId");}
        auto pointId=stable(u"p-",{snapshot.project.projectId,channelId,sourceKey});
        if(prior!=previousOriginBySource.cend())pointId=prior->first;
        if(!sourceKey.isEmpty()) {
            if(importedPoints.contains(pointId)){sourceIdentityIncomplete=true;bad("SOURCE_DUPLICATE",QStringLiteral("同一来源点编码在多份文件或多行中重复"),"sourcePointId");}
            importedPoints.insert(pointId);
        }
        Channel c;c.projectId=snapshot.project.projectId;c.revisionId=snapshot.revision.revisionId;c.channelId=channelId;
        c.nodeId=source.value("nodeId").toString().isEmpty()?cell("nodeId"):source.value("nodeId").toString();if(c.nodeId.isEmpty()&&nodes.size()==1)c.nodeId=nodes.first();
        c.protocolId=source.value("protocolId").toString();c.enabled=true;
        Iec104ClientSettings settings;settings.remoteAddress=source.value("remoteAddress").toString().isEmpty()?cell("remoteAddress"):source.value("remoteAddress").toString();
        quint32 port=quint32(source.value("port").toInt()),common=quint32(source.value("commonAddress").toInt());
        if(!port&&!cell("port").isEmpty()&&!decimal(cell("port"),65535,&port))bad("PORT_INVALID",QStringLiteral("装置端口无效"),"port");
        if(!common&&!cell("commonAddress").isEmpty()&&!decimal(cell("commonAddress"),65535,&common))bad("COMMON_ADDRESS_INVALID",QStringLiteral("公共地址无效"),"commonAddress");
        settings.port=quint16(port);settings.commonAddress=quint16(common);settings.stationTimeZone=source.value("stationTimeZone").toString();c.iec104Client=settings;
        if(c.nodeId.isEmpty()||!nodes.contains(c.nodeId)) {
            inputReadIncomplete=true;
            if(!missingNodeChannels.contains(channelId)) {
                missingNodeChannels.insert(channelId);
                issue("NODE_REQUIRED",QStringLiteral("请选择部署中登记的采集节点"),"sources",channelId,{},0,"nodeId");
            }
            return;
        }
        QString validation;
        const auto validAddress=[&] {
            const auto found=addressValidity.constFind(settings.remoteAddress);
            if(found!=addressValidity.cend())return found.value();
            QHostAddress endpoint;const bool valid=endpoint.setAddress(settings.remoteAddress);
            if(addressValidity.size()<4096)addressValidity.insert(settings.remoteAddress,valid);
            return valid;
        };
        const auto validTimeZone=[&] {
            if(settings.stationTimeZone.isEmpty())return true;
            const auto found=timeZoneValidity.constFind(settings.stationTimeZone);
            if(found!=timeZoneValidity.cend())return found.value();
            const bool valid=QTimeZone(settings.stationTimeZone.toUtf8()).isValid();
            if(timeZoneValidity.size()<4096)timeZoneValidity.insert(settings.stationTimeZone,valid);
            return valid;
        };
        if(!validAddress())bad("REMOTE_ADDRESS_REQUIRED",QStringLiteral("请填写有效的装置 IPv4 或 IPv6 地址"),"remoteAddress");
        if(!settings.port)bad("PORT_REQUIRED",QStringLiteral("请填写装置端口（1～65535）"),"port");
        if(!settings.commonAddress)bad("COMMON_ADDRESS_REQUIRED",QStringLiteral("请填写 IEC104 公共地址（1～65535）"),"commonAddress");
        if(!validTimeZone())bad("TIMEZONE_INVALID",QStringLiteral("装置时区无效，例如 Asia/Shanghai 或 UTC"),"stationTimeZone");
        if(before==issueCount) {
            const auto priorChannel=validatedChannels.constFind(channelId);
            if(priorChannel==validatedChannels.cend()||!(priorChannel.value()==c)) {
                if(!validateChannel(c,&validation))bad("CONNECTION_INVALID",validation,"remoteAddress");
                else if(validatedChannels.size()<4096||validatedChannels.contains(channelId))validatedChannels.insert(channelId,c);
            }
        }
        const auto priorChannel=channels.constFind(channelId);
        if(priorChannel!=channels.cend()&&!(priorChannel.value()==c)
            &&channelJson(priorChannel.value())!=channelJson(c))
            bad("CHANNEL_CONFLICT",QStringLiteral("同一通道的节点、地址或公共地址不一致，请分为不同通道"),"remoteAddress");
        LogicalPoint p;p.projectId=c.projectId;p.revisionId=c.revisionId;p.pointId=pointId;p.name=name;p.unit=cell("unit");p.type=type;
        // Defaults apply only to new logical points. Explicitly disabled and
        // custom policies on existing points survive re-import and regeneration.
        const auto *existing = existingPointById.value(pointId, nullptr);
        const auto stateCandidate=stateDefaultCandidate(name,type,data);
        QString unitRecognition=p.unit.isEmpty()?QStringLiteral("none"):QStringLiteral("source");
        if(p.unit.isEmpty()) {p.unit=explicitNameUnit(name,type);if(!p.unit.isEmpty())unitRecognition="name_explicit";}
        if(p.unit.isEmpty()&&type==LogicalPointType::Analog&&recognition["signal"].toObject()["status"]=="matched"
            &&recognition["signal"].toObject()["typeHint"]=="analog") {
            for(const auto &v:file["sheetReview"].toObject()["units"].toArray())if(v.toObject()["signalId"]==recognition["signal"].toObject()["id"]) {
                p.unit=v.toObject()["unit"].toString().trimmed();unitRecognition="reviewed_missing";break;
            }
        }
        const auto previousUnit=old.value("points").toObject().value(pointId).toObject();
        if(existing&&(previousUnit.isEmpty()||existing->unit!=previousUnit.value("unit").toString())) {
            p.unit=existing->unit;unitRecognition="manual";
        }
        if (existing) {
            p.historyPolicy = existing->historyPolicy;
            // Explicit state mappings are owned by the user, not generated by
            // name recognition. Preserve both mappings and manual clearing.
            p.stateSemantics = existing->stateSemantics;
        }
        else {
            p.stateSemantics=stateCandidate;
            if (data.value("scheme").toString()==u"forward") {
                history::HistoryRecordPolicy policy;
                if (type==LogicalPointType::Analog || type==LogicalPointType::Counter) {
                    policy.onValueChange=false;policy.periodicMillis=60000;
                }
                p.historyPolicy=policy;
            }

        }
        auto bindingId=stable(u"b-",{c.projectId,channelId,sourceKey});
        for(const auto &v:old.value("points").toObject().value(pointId).toObject().value("inputs").toArray())
            if(v.toObject().value("channelId")==channelId){bindingId=v.toObject().value("bindingId").toString();break;}
        const bool sequenceGuard=file.contains("ioaStart")||!file["sheetReview"].toObject()["address"].toObject().isEmpty()||priorOrigin.value("ioaSequenceUsed").toBool();
        if(sequenceGuard&&ioaValid&&!sourceKey.isEmpty())for(const auto &v:old.value("points").toObject().value(pointId).toObject().value("inputs").toArray()) {
            const auto previous=v.toObject();if(previous.value("channelId")!=channelId||!previous.value("ioa").isDouble())continue;
            const auto previousIoa=previous.value("ioa").toInt(-1);if(previousIoa<0||quint32(previousIoa)==ioa)continue;
            const auto evidence=QJsonObject{{"fileSha256",file.value("sha256")},{"sheetName",file.value("sheetName")},
                {"headerRow",file.value("headerRow")},{"dataEndRow",file.value("dataEndRow")},{"ioaStart",file.value("ioaStart")},{"sheetReview",file["sheetReview"]},
                {"pointId",pointId},{"oldIoa",previousIoa},{"newIoa",int(ioa)}};
            const auto key=QStringLiteral("ioa.")+QString::fromLatin1(engineeringDigest(evidence));const auto choice=resolutions.value(key).toString();
            if(choice=="keep_manual")ioa=quint32(previousIoa);
            else if(choice!="use_source")issue("IOA_SEQUENCE_CHANGED",QStringLiteral("点 %1 的 IOA 由 %2 变为 %3；此点已启用或曾使用顺序编号，请核对后选择保留原地址或采用新地址").arg(name).arg(previousIoa).arg(ioa),"conflicts",channelId,fileId,row,"ioa",key);
            break;
        }
        p.iec104Inputs.append({bindingId,channelId,ioa,quint8(typeId),true});
        if(existing && existing->stateSemantics
            && (existing->name!=name || existing->iec104Inputs!=p.iec104Inputs)) {
            const QJsonObject review{{"pointId",pointId},{"oldName",existing->name},{"newName",name},
                {"oldInputs",QJsonDocument::fromJson(encodeIec104InputBindings(existing->iec104Inputs)).array()},
                {"newInputs",QJsonDocument::fromJson(encodeIec104InputBindings(p.iec104Inputs)).array()},
                {"mapping",object(encodeSinglePointStateSemantics(*existing->stateSemantics))}};
            const auto key=QStringLiteral("state-semantics.")+QString::fromLatin1(engineeringDigest(review));
            const auto describe=[](const auto &inputs){QStringList result;for(const auto &v:inputs)
                result.append(QStringLiteral("%1 / IOA %2 / 类型 %3").arg(v.channelId).arg(v.ioa).arg(v.typeId));return result.join(QStringLiteral("；"));};
            if(resolutions.value(key)!=QStringLiteral("keep_manual"))
                issue("STATE_SEMANTICS_REVIEW",QStringLiteral("状态含义待复核：名称 %1 → %2；采集绑定 %3 → %4；当前 0 = %5、1 = %6。核对后可选择保留当前状态含义。").arg(existing->name,name,describe(existing->iec104Inputs),describe(p.iec104Inputs),existing->stateSemantics->falseText,existing->stateSemantics->trueText),"conflicts",channelId,fileId,row,"stateSemantics",key);
        }
        if(ioaValid&&typeIdValid&&typeKnown&&!sourceKey.isEmpty()&&!name.isEmpty()&&name.size()<=200
            &&!validateLogicalPoint(p,&validation))bad("POINT_INVALID",validation,"typeId");
        if(before!=issueCount)return;
        channels.insert(channelId,c);points.insert(pointId,p);
        if(data["scheme"]=="auxiliary" && !note.isEmpty())pointNotes.insert(pointId,note);
        auto stationCode=cell("stationCode").isEmpty()?source.value("stationCode").toString():cell("stationCode");if(stationCode.isEmpty())stationCode="site";
        auto stationName=cell("stationName").isEmpty()?source.value("stationName").toString():cell("stationName");if(stationName.isEmpty())stationName=snapshot.project.name;
        const auto previousStation=previousStationByCode.constFind(stationCode);
        QString stationId;
        if(previousStation!=previousStationByCode.cend())stationId=previousStation.value();
        else if(const auto cached=generatedStationIds.constFind(stationCode);cached!=generatedStationIds.cend())stationId=cached.value();
        else {stationId=stable(u"s-",{c.projectId,stationCode});if(generatedStationIds.size()<4096)generatedStationIds.insert(stationCode,stationId);}
        const auto deviceKey=qMakePair(stationCode,qMakePair(channelId,equipmentCode));
        const auto previousDevice=previousDeviceBySource.constFind(deviceKey);
        QString deviceId;
        if(previousDevice!=previousDeviceBySource.cend())deviceId=previousDevice.value();
        else if(const auto cached=generatedDeviceIds.constFind(deviceKey);cached!=generatedDeviceIds.cend())deviceId=cached.value();
        else {deviceId=stable(u"e-",{c.projectId,stationCode,channelId,equipmentCode});if(generatedDeviceIds.size()<4096)generatedDeviceIds.insert(deviceKey,deviceId);}
        if(stations.contains(stationId)&&stations.value(stationId).name!=stationName)bad("STATION_CONFLICT",QStringLiteral("相同站点编码对应不同名称"),"stationCode");
        stations.insert(stationId,{stationId,stationName,stationCode,{}});
        const auto displayName=equipmentName.isEmpty()?equipmentCode:equipmentName;
        if(devices.contains(deviceId)&&(devices.value(deviceId).value("name")!=displayName||devices.value(deviceId).value("category")!=categoryId))
            bad("EQUIPMENT_CONFLICT",QStringLiteral("相同设备编码对应不同名称或类别"),"equipmentCode");
        if(!unassigned) {
        if(detail==EngineeringPlanDetail::PointFileCheck) {
            // Only these fields participate in the common device-conflict check.
            if(!devices.contains(deviceId))devices.insert(deviceId,{{"name",displayName},{"category",categoryId}});
        } else if(!devices.contains(deviceId))devices.insert(deviceId,{{"equipmentId",deviceId},{"stationId",stationId},{"areaId",QString{}},
            {"name",displayName},{"category",categoryId},{"code",channelId+":"+equipmentCode},
            {"description",QStringLiteral("来源：%1；设备编码：%2").arg(source.value("name").toString(),equipmentCode)},{"configurationStatus","ready"},
            {"attributeDefinitions",QJsonArray{}},{"attributeValues",QJsonArray{}},{"slots",QJsonArray{}},{"pointBindings",QJsonArray{}}});
        // Forward keeps source/device provenance, but publishes no equipment
        // directory. Do not repeatedly detach growing slot/binding arrays that
        // will be discarded after reading the source rows.
        if(data.value("scheme")!="forward") {
        auto device=devices.value(deviceId);auto slotValues=device.value("slots").toArray(),bindings=device.value("pointBindings").toArray();
        auto slotId=stable(u"slot-",{pointId}),equipmentBindingId=stable(u"eb-",{deviceId,pointId});
        for(const auto &v:old.value("equipment").toObject().value(deviceId).toObject().value("pointBindings").toArray()){
            const auto existing=v.toObject();if(existing.value("pointId")==pointId){slotId=existing.value("slotId").toString();equipmentBindingId=existing.value("bindingId").toString();break;}}
        slotValues.append(QJsonObject{{"slotId",slotId},{"name",name},{"allowedPointTypes",QJsonArray{logicalPointTypeName(type)}},{"unit",p.unit},{"required",true}});
        QJsonObject binding{{"bindingId",equipmentBindingId},{"slotId",slotId},{"pointId",pointId}};
        if (type==LogicalPointType::Analog && !reportedName.isEmpty() && reportedName.size()<=128
            && !std::any_of(reportedName.begin(),reportedName.end(),[](QChar c){return c.category()==QChar::Other_Control;}))
            binding.insert("reportedName",reportedName);
        bindings.append(binding);
        device.insert("slots",slotValues);device.insert("pointBindings",bindings);devices.insert(deviceId,device);
        }
        if(detail!=EngineeringPlanDetail::PointFileCheck) {
            pointCategories.insert(pointId,categoryId);pointEquipment.insert(pointId,displayName);
        }
        } else ++unassignedCount;
        if(detail!=EngineeringPlanDetail::PointFileCheck) {
        auto origin=QJsonObject{{"channelId",channelId},{"sourcePointKey",sourceKey},{"fileId",fileId},{"row",row},
            {"equipmentId",deviceId},{"equipmentCode",equipmentCode},{"stationId",stationId},{"stationCode",stationCode},{"ioaSequenceUsed",sequenceGuard}};
        if(automaticIdentity){origin["sourceSheet"]=file.value("sheetName");origin["autoSourceSha256"]=file.value("sha256");}
        if(unassigned){origin["unassigned"]=true;origin["equipmentId"]=QString{};origin["equipmentCode"]=QString{};}
        origins.insert(pointId,origin);
        }
        // Identity review uses only these two fields for each accepted row.
        // Generation must still collect them for every file, including files
        // encountered before another entry marks the same file ID as changed.
        if(detail==EngineeringPlanDetail::Generation) {
            rows.append(QJsonObject{{"pointId",pointId},{"fileId",fileId}});
        } else if(detail==EngineeringPlanDetail::PointFileCheck) {
            // readFile exposes at most five samples per sheet. Every row still
            // reached all validation above; only unused preview evidence is cut.
            auto &count=fileCheckSamples[qMakePair(fileId,file["sheetName"].toString())];
            if(count<5) {
                ++count;rows.append(QJsonObject{{"pointId",pointId},{"fileId",fileId},{"channelId",channelId},{"sourceSheet",file["sheetName"]},{"row",row}});
            }
        } else if(detail==EngineeringPlanDetail::Automatic || detail==EngineeringPlanDetail::LocalPointImport) {
            rows.append(QJsonObject{{"pointId",pointId},{"fileId",fileId},{"channelId",channelId},{"sourceSheet",file.value("sheetName")},{"row",row}});
        } else {
        rows.append(QJsonObject{{"pointId",pointId},{"name",name},{"type",logicalPointTypeName(type)},{"channelId",channelId},{"fileId",fileId},{"sourceSheet",file.value("sheetName")},
            {"row",row},{"sourcePointKey",sourceKey},{"equipmentId",unassigned?QString{}:deviceId},{"equipmentName",unassigned?QStringLiteral("未分配设备"):displayName},{"category",categoryId},{"unit",p.unit},{"unitRecognition",unitRecognition},{"unitCandidates",p.unit.isEmpty()&&unitRecognition!="manual"?unitCandidates(name,type):QJsonArray{}},{"stateDefaultCandidate",stateDefaultJson(stateCandidate,name)},{"semanticMatch",semanticMatch(pointId,sourceKey,name)},{"recognition",recognition},{"structure",structure}});
        if(!monitorText.isEmpty()){auto candidate=rows.last().toObject();candidate.insert("monitorIndex",int(monitorIndex));rows[rows.size()-1]=candidate;}
        }
    }
};
} // namespace

std::optional<SinglePointStateSemantics> engineeringStateDefault(const QString &name, LogicalPointType type, const QJsonObject &setup) {
    return stateDefaultCandidate(name,type,setup);
}
QJsonValue engineeringStateDefaultCandidate(const LogicalPoint &point, const QJsonObject &setup) {
    return stateDefaultJson(stateDefaultCandidate(point.name,point.type,setup),point.name);
}

EngineeringPlan planEngineeringSetup(const EngineeringSnapshot &snapshot,const QStringList &defaultNodeIds,EngineeringPlanDetail detail) {
    EngineeringPlan plan;Planner p{snapshot,defaultNodeIds,detail};QString validation;
    if(!equipment::isEquipmentIdentifier(snapshot.setup.projectId)||!equipment::isEquipmentIdentifier(snapshot.setup.revisionId)||!snapshot.setup.rowVersion
        ||!decodeEngineeringSetup(snapshot.setup.setupJson,&p.data,&validation)||p.data.value("projectId").toString()!=snapshot.setup.projectId||snapshot.setup.projectId!=snapshot.project.projectId
        ||snapshot.setup.revisionId!=snapshot.revision.revisionId||snapshot.revision.rowVersion==std::numeric_limits<quint64>::max()||snapshot.revision.status!=ProjectRevisionStatus::Draft
        ||snapshot.revision.basedOnRevisionId!=snapshot.project.activeRevisionId) {
        p.issue("SETUP_INVALID",validation.isEmpty()?QStringLiteral("输入与当前草稿基线不一致"):validation);return {{ {"ready",false},{"issues",p.issues}}, {}, {}, false};
    }
    if(detail==EngineeringPlanDetail::PointFileCheck) {
        const auto sources=p.data["sources"].toArray();
        const bool isolated=p.data["scheme"]=="forward" && sources.size()==1
            && sources.first().toObject()["files"].toArray().size()==1
            && p.data["generated"].toObject().isEmpty() && p.data["resolutions"].toObject().isEmpty()
            && p.data["drawings"].toArray().isEmpty() && !p.data.contains("auxiliaryDraft")
            && snapshot.channels.isEmpty() && snapshot.points.isEmpty() && snapshot.screens.isEmpty()
            && snapshot.directory.directoryJson.isEmpty();
        if(!isolated)detail=EngineeringPlanDetail::Automatic;
        p.detail=detail;
    }
    p.old=p.data.value("generated").toObject();p.resolutions=p.data.value("resolutions").toObject();
    if(p.old.contains("pointStorage")){p.issue("EXTERNAL_BASELINE_REQUIRES_STAGING",QStringLiteral("逐点来源基线须使用候选审阅流程"));return {{{"ready",false},{"issues",p.issues}}, {}, {}, false};}
    p.baselineChannels=p.old.value("channels").toObject();p.baselinePoints=p.old.value("points").toObject();
    p.baselineEquipment=p.old.value("equipment").toObject();p.baselineScreens=p.old.value("screens").toObject();p.origins=p.old.value("origins").toObject();
    for(auto it=p.origins.constBegin();it!=p.origins.constEnd();++it){
        const auto origin=it.value().toObject();const auto channel=origin.value("channelId"),source=origin.value("sourcePointKey");
        if(origin.value("fileId").isString()&&origin.contains("autoSourceSha256")) {
            const auto fileId=origin.value("fileId").toString();const auto hash=origin.value("autoSourceSha256");
            auto found=p.automaticSourceHashes.find(fileId);
            if(found==p.automaticSourceHashes.end())p.automaticSourceHashes.insert(fileId,qMakePair(hash,false));
            else if(found->first!=hash)found->second=true;
        }
        if(channel.isString()&&source.isString()){
            const auto key=qMakePair(channel.toString(),source.toString());
            if(!p.previousOriginBySource.contains(key))p.previousOriginBySource.insert(key,qMakePair(it.key(),origin));
        }
        const auto station=origin.value("stationCode"),equipment=origin.value("equipmentCode");
        if(station.isString()&&!origin.value("stationId").toString().isEmpty())p.previousStationByCode.insert(station.toString(),origin.value("stationId").toString());
        if(!origin.value("unassigned").toBool()&&station.isString()&&channel.isString()&&equipment.isString())p.previousDeviceBySource.insert(qMakePair(station.toString(),qMakePair(channel.toString(),equipment.toString())),origin.value("equipmentId").toString());
    }
    for(const auto &point:snapshot.points)if(!p.existingPointById.contains(point.pointId))p.existingPointById.insert(point.pointId,&point);
    p.screenKeys=p.old.value("screenKeys").toObject();
    const auto sources=p.data.value("sources").toArray();
    if(sources.isEmpty()){p.inputReadIncomplete=true;p.issue("SOURCE_REQUIRED",QStringLiteral("请添加至少一条采集来源和点表"));}
    for(const auto &v:sources){const auto source=v.toObject();const auto channelId=source.value("channelId").toString();
        const auto reviewKey=QStringLiteral("channel.%1.imported").arg(channelId);
        if(p.resolutions.value(reviewKey)=="keep_manual")p.issue("IMPORT_SOURCE_REVIEW",QStringLiteral("导入工程需复核此通道的节点与装置连接参数"),"conflicts",channelId,{},0,{},reviewKey);
        if(source["protocolId"]=="iec61850" && source.contains("mms")){p.readMms(source);continue;}
        if(source.value("protocolId")!="iec104"){p.inputReadIncomplete=true;p.issue("PROTOCOL_UNSUPPORTED",QStringLiteral("当前自动运行模型仅支持 IEC104 输入，未转换为其他协议"),"sources",channelId);continue;}
        if(source.value("files").toArray().isEmpty()){p.inputReadIncomplete=true;p.issue("FILE_REQUIRED",QStringLiteral("此通道尚未选择点表"),"sources",channelId);}
        for(const auto &f:source.value("files").toArray()){const auto file=f.toObject();if(file.value("autoRecognize").toBool())p.readAutomaticFile(source,file);else p.readFile(source,file);if(p.rowCount>engineeringQuickRowLimit(p.data["scheme"].toString()))break;}
        if(p.rowCount>engineeringQuickRowLimit(p.data["scheme"].toString()))break;
    }
    p.verifyChangedAutomaticFiles();
    QMap<QString,Channel> existingChannels;for(const auto &c:snapshot.channels)existingChannels.insert(c.channelId,c);
    QMap<QString,LogicalPoint> existingPoints;for(const auto &point:snapshot.points)existingPoints.insert(point.pointId,point);
    const auto oldChannels=p.old.value("channels").toObject(),oldPoints=p.old.value("points").toObject();
    for(auto i=p.channels.begin();i!=p.channels.end();++i){const auto proposed=channelJson(i.value());const auto current=existingChannels.contains(i.key())?channelJson(existingChannels.value(i.key())):QJsonObject{};
        const auto merged=p.merge("channel",i.key(),oldChannels.value(i.key()).toObject(),current,proposed);p.baselineChannels.insert(i.key(),proposed);
        if(merged.isEmpty()){existingChannels.remove(i.key());continue;}auto c=i.value();c.nodeId=merged.value("nodeId").toString();c.protocolId=merged.value("protocolId").toString();c.enabled=merged.value("enabled").toBool();
        if(c.protocolId=="iec61850"&&merged["iec104Client"].isNull()){existingChannels.insert(i.key(),c);continue;}
        Iec104ClientSettings settings;if(!decodeIec104ClientSettings(QJsonDocument(merged.value("iec104Client").toObject()).toJson(QJsonDocument::Compact),&settings))p.issue("CHANNEL_MERGE_INVALID",QStringLiteral("人工通道参数与来源不兼容"),"conflicts",i.key());
        else c.iec104Client=settings;existingChannels.insert(i.key(),c);}
    // Local import and stateless file checks plan isolated sources with no previous
    // points. There are no manual edits or previous baselines to merge in this
    // case, and the adapter consumes only the validated points and source
    // order. Keep the common validation below, but avoid a JSON round trip and
    // a generated baseline that this adapter never uses for every point.
    const bool standaloneLocalImport=(detail==EngineeringPlanDetail::LocalPointImport || detail==EngineeringPlanDetail::PointFileCheck)
        &&existingPoints.isEmpty()&&oldPoints.isEmpty();
    if(standaloneLocalImport)existingPoints=p.points;
    else for(auto i=p.points.begin();i!=p.points.end();++i){const auto proposed=pointJson(i.value());const auto current=existingPoints.contains(i.key())?pointJson(existingPoints.value(i.key())):QJsonObject{};
        const auto merged=p.merge("point",i.key(),oldPoints.value(i.key()).toObject(),current,proposed);auto baseline=proposed;const auto oldBaseline=oldPoints.value(i.key()).toObject();if(!oldBaseline.isEmpty()&&current.value("unit")!=oldBaseline.value("unit"))baseline.insert("unit",oldBaseline.value("unit"));p.baselinePoints.insert(i.key(),baseline);
        if(merged.isEmpty()){existingPoints.remove(i.key());continue;}auto point=i.value();point.name=merged.value("name").toString();point.unit=merged.value("unit").toString();
        if(!parseLogicalPointType(merged.value("type").toString(),&point.type)
            ||!decodeIec104InputBindings(QJsonDocument(merged.value("inputs").toArray()).toJson(QJsonDocument::Compact),&point.iec104Inputs))p.issue("POINT_MERGE_INVALID",QStringLiteral("点位人工修改与来源不兼容"),"conflicts");
        if(merged.value("historyPolicy").isObject()){history::HistoryRecordPolicy policy;if(decodeHistoryRecordPolicy(QJsonDocument(merged.value("historyPolicy").toObject()).toJson(QJsonDocument::Compact),&policy))point.historyPolicy=policy;else p.issue("HISTORY_MERGE_INVALID",QStringLiteral("历史策略无法保留"),"conflicts");}
        existingPoints.insert(i.key(),point);}
    for(auto i=oldPoints.begin();i!=oldPoints.end();++i)if(!p.importedPoints.contains(i.key())){
        const auto key="point."+i.key()+".removed";
        if(!p.inputReadIncomplete&&!p.sourceIdentityIncomplete&&p.resolutions.value(key)!="retain")p.issue("SOURCE_REMOVED",QStringLiteral("原来源已移除点 %1；请明确确认保留原点及其人工配置").arg(i.key()),"conflicts",{}, {},0,{},key);
        p.baselinePoints.insert(i.key(),i.value());}
    QSet<QString> endpoints,bindingIds;
    for(const auto &c:existingChannels)if(c.enabled&&c.iec104Client){const auto &settings=*c.iec104Client;
        const auto endpoint=QHostAddress(settings.remoteAddress).toString()+"/"+QString::number(settings.port)+"/"+QString::number(settings.commonAddress);
        if(endpoints.contains(endpoint))p.issue("CONNECTION_DUPLICATE",QStringLiteral("多个通道重复采集同一装置地址、端口与公共地址；请合并为同一通道的多份点表，或更正装置参数"),"sources",c.channelId);
        endpoints.insert(endpoint);}
    QSet<QString> addresses;
    // Standalone local points are the unchanged objects already validated by
    // readRow; all cross-point and channel checks below still run for them.
    for(const auto &point:existingPoints){if(!standaloneLocalImport&&!validateLogicalPoint(point,&validation))p.issue("POINT_INVALID",validation,"conflicts");
        int activeInputs=p.origins.value(point.pointId).toObject().contains("mmsType") && p.importedPoints.contains(point.pointId)?1:0;
        for(const auto &input:point.iec104Inputs)if(input.enabled){const auto c=existingChannels.value(input.channelId);
            ++activeInputs;
            if(bindingIds.contains(input.bindingId))p.issue("BINDING_DUPLICATE",QStringLiteral("不同点位不能共用同一来源绑定身份"),"conflicts");bindingIds.insert(input.bindingId);
            if(!existingChannels.contains(input.channelId)||!c.iec104Client){p.issue("INPUT_CHANNEL_MISSING",QStringLiteral("输入引用缺少通道参数"),"sources",input.channelId);continue;}
            if(!c.enabled)p.issue("CHANNEL_DISABLED",QStringLiteral("导入点引用了被人工停用的通道，请明确处理"),"conflicts",input.channelId);
            const auto key=c.nodeId+"/"+c.iec104Client->remoteAddress.toCaseFolded()+"/"+QString::number(c.iec104Client->port)+"/"+QString::number(c.iec104Client->commonAddress)+"/"+QString::number(input.ioa);
            if(addresses.contains(key))p.issue("ADDRESS_DUPLICATE",QStringLiteral("同一采集节点的设备来源地址重复"),"sources",input.channelId);addresses.insert(key);}
        if(activeInputs>1||(p.importedPoints.contains(point.pointId)&&activeInputs!=1))p.issue("INPUT_REQUIRED",QStringLiteral("导入点须保留唯一启用输入，不能将缺失绑定当作可运行"),"conflicts");
    }
    equipment::EquipmentDirectory directory;directory.projectId=snapshot.project.projectId;
    if(!snapshot.directory.directoryJson.isEmpty()&&!equipment::decodeEquipmentDirectory(snapshot.directory.directoryJson,&directory,&validation))p.issue("DIRECTORY_INVALID",validation,"equipment");
    auto directoryJson=equipment::equipmentDirectoryToJson(directory);auto equipmentArray=directoryJson.value("equipment").toArray();
    QMap<QString,QJsonObject> equipmentObjects;for(const auto &v:equipmentArray)equipmentObjects.insert(v.toObject().value("equipmentId").toString(),v.toObject());
    QSet<QString> newDevices;
    if(p.data.value("scheme")!="forward") {
        for(const auto &station:p.stations){bool found=false;for(const auto &existing:directory.stations)found|=existing.stationId==station.stationId;if(!found)directory.stations.append(station);}
        directoryJson=equipment::equipmentDirectoryToJson(directory);
        for(auto i=p.devices.begin();i!=p.devices.end();++i){const auto merged=p.merge("equipment",i.key(),p.old.value("equipment").toObject().value(i.key()).toObject(),equipmentObjects.value(i.key()),i.value());
            if (!equipmentObjects.contains(i.key()) && !p.old["equipment"].toObject().contains(i.key()))
                newDevices.insert(i.key());
            p.baselineEquipment.insert(i.key(),i.value());if(!merged.isEmpty())equipmentObjects.insert(i.key(),merged);}
        equipmentArray={};for(const auto &value:equipmentObjects)equipmentArray.append(value);directoryJson.insert("equipment",equipmentArray);
        if(!equipment::decodeEquipmentDirectory(QJsonDocument(directoryJson).toJson(QJsonDocument::Compact),&directory,&validation))p.issue("DIRECTORY_INVALID",validation,"equipment");
    }
    QMap<QString,screens::ScreenSceneRecord> scenes;for(const auto &scene:snapshot.screens)scenes.insert(scene.screenId,scene);
    // Monitoring pages are fixed business pages in auxiliary. Central diagrams
    // are configured explicitly. Existing location data and baselines survive.
    if(!p.rowCount&&!p.inputReadIncomplete)p.issue("POINTS_EMPTY",QStringLiteral("点表中没有可导入的数据行"));
    if(p.unassignedCount)p.warnings.append(QJsonObject{{"code","POINTS_UNASSIGNED"},
        {"message",QStringLiteral("%1 个点未能识别设备，已保留为未分配设备的点；未自动生成设备及画面，请按需核对归属。").arg(p.unassignedCount)}});
    if(existingPoints.size()>engineeringQuickRowLimit(p.data["scheme"].toString()))p.issue("POINT_BUDGET",QStringLiteral("当前草稿点数超出自动组态预算"));
    if(p.data.value("scheme").toString()==u"central"||p.data.value("scheme").toString()==u"auxiliary") {
        qsizetype selected=0;for(const auto &point:existingPoints)if(point.historyPolicy)++selected;
        if(selected>history::MaximumHistoryPoints)p.warnings.append(QJsonObject{{"code","HISTORY_POINT_LIMIT"},
            {"message",QStringLiteral("当前草稿有 %1 个留史点，超过 %2 个上限；请减少选择后发布。").arg(selected).arg(history::MaximumHistoryPoints)}});
    }
    if(existingChannels.size()>256||scenes.size()>screens::MaximumRevisionScreens)p.issue("MODEL_BUDGET",QStringLiteral("通道或画面数量超出预算"));
    qsizetype sceneBytes=0;for(const auto &s:scenes)sceneBytes+=s.sceneJson.size();
    if(sceneBytes>screens::MaximumScreenListBytes)p.issue("SCREEN_BYTES_BUDGET",QStringLiteral("全部画面内容合计超过 16 MiB，请简化 CAD 图层、裁剪范围或拆分内容"),"screens");
    if(detail==EngineeringPlanDetail::PointFileCheck) {
        // Parsing, per-point validation and all cross-point checks above remain
        // common. A stateless file check has no merge baseline or output model.
        plan.ready=p.issueCount==0;
        if(plan.ready)enrichFileSamples(p.files,p.rows,existingPoints);
        plan.report={{"ready",plan.ready},{"issueCount",p.issueCount},{"issues",p.issues},
            {"warnings",p.warnings},{"files",p.files},{"generationEligible",false}};
        return plan;
    }
    plan.projection.channels=existingChannels.values();plan.projection.points=existingPoints.values();plan.projection.directory=directory;plan.projection.screens=scenes.values();
    if (p.data["scheme"]=="auxiliary" && !p.issueCount)
        auxiliary_matching::associate(plan.projection,newDevices,existingPoints,existingChannels,p.pointNotes,p.outputs,p.warnings);
    plan.projection.generated={{"templateVersion",EngineeringTemplateVersion},{"channels",p.baselineChannels},{"points",p.baselinePoints},
        {"equipment",p.baselineEquipment},{"screens",p.baselineScreens},{"origins",p.origins},{"screenKeys",p.screenKeys},
        {"inputSha256",QString::fromLatin1(engineeringDigest(engineeringEditableSetup(p.data)))},
        {"revisionRowVersion",QString::number(snapshot.revision.rowVersion+1)}};
    QJsonArray channelEvidence,pointEvidence,sceneEvidence;for(const auto &c:snapshot.channels)channelEvidence.append(QJsonObject{{"id",c.channelId},{"version",QString::number(c.rowVersion)},{"content",channelJson(c)}});
    for(const auto &point:snapshot.points){auto content=pointJson(point);content.insert("stateSemantics",point.stateSemantics
        ? QJsonValue(object(encodeSinglePointStateSemantics(*point.stateSemantics))) : QJsonValue(QJsonValue::Null));
        pointEvidence.append(QJsonObject{{"id",point.pointId},{"version",QString::number(point.rowVersion)},{"content",content}});}
    for(const auto &s:snapshot.screens)sceneEvidence.append(QJsonObject{{"id",s.screenId},{"version",QString::number(s.rowVersion)},{"sha256",QString::fromLatin1(QCryptographicHash::hash(s.sceneJson,QCryptographicHash::Sha256).toHex())}});
    plan.sha256=engineeringDigest({{"recognitionRuleVersion",pointNameRuleVersion()},{"stateDefaultsRuleVersion",QStringLiteral("2")},{"input",p.data},{"revisionVersion",QString::number(snapshot.revision.rowVersion)},
        {"projectVersion",QString::number(snapshot.project.rowVersion)},{"activeRevisionId",snapshot.project.activeRevisionId},
        {"setupVersion",QString::number(snapshot.setup.rowVersion)},{"nodes",QJsonArray::fromStringList(defaultNodeIds)},
        {"channels",channelEvidence},{"points",pointEvidence},{"directory",QString::fromLatin1(QCryptographicHash::hash(snapshot.directory.directoryJson,QCryptographicHash::Sha256).toHex())},
        {"screens",sceneEvidence},{"templateVersion",EngineeringTemplateVersion}});
    if(p.data["scheme"]=="auxiliary")
        plan.sha256=engineeringDigest({{"base",QString::fromLatin1(plan.sha256)},{"equipmentAndControlRules",1}});
    plan.ready=p.issueCount==0;
    if(plan.ready&&detail==EngineeringPlanDetail::Full)for(int rowIndex=0;rowIndex<p.rows.size();++rowIndex) {
        auto row=p.rows[rowIndex].toObject();const auto pointId=row.value("pointId").toString();
        if(existingPoints.contains(pointId)) {const auto &point=existingPoints[pointId];
            row.insert("plannedPoint",QJsonObject{{"name",point.name},{"type",logicalPointTypeName(point.type)},
                {"iec104Inputs",QJsonDocument::fromJson(encodeIec104InputBindings(point.iec104Inputs)).array()}});
            // Manual conflict decisions may make the final point differ from
            // the source row; recommendations must describe the final point.
            row.insert("stateDefaultCandidate",stateDefaultJson(stateDefaultCandidate(point.name,point.type,p.data),point.name));
            p.rows[rowIndex]=row;}
    }
    if(plan.ready&&detail!=EngineeringPlanDetail::Generation&&detail!=EngineeringPlanDetail::LocalPointImport) {
        enrichFileSamples(p.files,p.rows,existingPoints);
    }
    QJsonArray reviewChannels;for(const auto &c:plan.projection.channels){auto value=channelJson(c);value.insert("channelId",c.channelId);reviewChannels.append(value);}
    plan.report={{"schemaVersion","1"},{"projectId",snapshot.project.projectId},{"revisionId",snapshot.revision.revisionId},
        {"revisionRowVersion",QString::number(snapshot.revision.rowVersion)},{"setupRowVersion",QString::number(snapshot.setup.rowVersion)},
        {"planSha256",QString::fromLatin1(plan.sha256)},{"templateVersion",EngineeringTemplateVersion},{"ready",plan.ready},
        {"issueCount",p.issueCount},{"issuesTruncated",p.issueCount>p.issues.size()},{"issues",p.issues},{"warnings",p.warnings},
        {"files",p.files},{"candidates",detail==EngineeringPlanDetail::Automatic?QJsonArray{}:p.rows},{"identityReviews",p.identityReviews},{"channels",reviewChannels},{"channelCount",p.channels.size()},{"pointCount",p.points.size()},
        {"equipmentCount",p.devices.size()},{"screenCount",p.baselineScreens.size()},{"drawingCount",p.data.value("drawings").toArray().size()},
        {"activeRevisionChanged",false},{"siteConnected",false}};
    return plan;
}
EngineeringPlan planEngineeringPointFile(const QJsonObject &file,QStringView channelId,QString *error) {
    if(error)error->clear();
    const QJsonObject source{{"channelId",channelId.toString()},{"name",QStringLiteral("点表检查")},{"vendor",""},
        {"protocolId","iec104"},{"nodeId","point-file-check"},{"remoteAddress","192.0.2.1"},
        {"port",2404},{"commonAddress",1},{"stationTimeZone","UTC"},{"equipmentCode",""},{"equipmentName",""},
        {"category","general"},{"stationCode","site"},{"stationName",""},{"files",QJsonArray{file}}};
    auto input=emptyEngineeringSetup(u"point-file-check",u"forward");input["sources"]=QJsonArray{source};
    EngineeringSnapshot snapshot;snapshot.project.projectId="point-file-check";snapshot.project.name=QStringLiteral("点表检查");
    snapshot.revision.projectId=snapshot.project.projectId;snapshot.revision.revisionId="point-file-check";snapshot.revision.rowVersion=1;
    snapshot.setup={snapshot.project.projectId,snapshot.revision.revisionId,1,QJsonDocument(input).toJson(QJsonDocument::Compact)};
    QString validation;
    if(!validateEngineeringSetupRecord(snapshot.setup,&validation)){
        if(error)*error=validation;
        return {};
    }
    return planEngineeringSetup(snapshot,{"point-file-check"},EngineeringPlanDetail::LocalPointImport);
}

QJsonObject engineeringPointFileCheck(const EngineeringPlan &plan,const QJsonObject &file,QStringView channelId) {
    QJsonArray issues;
    for(const auto &entry:plan.report["issues"].toArray()){
        if(issues.size()==20)break;
        auto issue=entry.toObject();issue["message"]=issue["message"].toString().left(512);issues.append(issue);
    }
    return {{"schemaVersion","1"},{"channelId",channelId.toString()},{"fileId",file["fileId"]},{"sha256",file["sha256"]},
        {"valid",plan.ready},{"generationEligible",false},{"issueCount",plan.report["issueCount"].toInt(issues.size())},
        {"issues",issues},{"files",plan.report["files"].toArray()},{"warnings",plan.report["warnings"].toArray()}};
}
} // namespace powercommscada::project
