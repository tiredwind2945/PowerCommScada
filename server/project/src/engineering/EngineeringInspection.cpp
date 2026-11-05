#include "powercommscada/project/EngineeringInspection.h"
#include "EngineeringInspectionSemantics.h"
#include "powercomm/pointtable/PointTableImport.h"
#include "powercomm/pointtable/XlsxPointTable.h"
#include "powercomm/pointtable/XlsPointTable.h"
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <limits>

namespace powercommscada::project {
namespace {
using Import=powercomm::pointtable::PointTableImport;
QByteArray bytes(const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
bool fields(const QJsonObject &o,const QStringList &keys){if(o.size()!=keys.size())return false;for(const auto &key:keys)if(!o.contains(key))return false;return true;}
bool integer(const QJsonValue &v,int max){return v.isDouble()&&v.toDouble()>=0&&v.toDouble()<=max&&v.toDouble()==v.toInt(-1);}
bool text(const QJsonValue &v,int max,bool empty=false){return v.isString()&&v.toString().size()<=max&&(empty||!v.toString().isEmpty())&&!v.toString().contains(QChar::Null);}
bool version(const QJsonValue &v,quint64 &n){bool ok=false;n=v.toString().toULongLong(&ok);return ok&&n&&n<std::numeric_limits<quint64>::max()&&QString::number(n)==v.toString();}
bool hash(const QJsonValue &v){static const QRegularExpression re("\\A[a-f0-9]{64}\\z");return v.isString()&&re.match(v.toString()).hasMatch();}
int sum(const QJsonArray &reports,const char *key){int n=0;for(const auto &v:reports)n+=v.toObject().value(key).toInt();return n;}
QJsonArray files(const QJsonObject &input){QJsonArray result;for(const auto &v:input["sources"].toArray())for(const auto &f:v.toObject()["files"].toArray()){auto item=f.toObject();item["channelId"]=v.toObject()["channelId"];result.append(item);}return result;}
}
QJsonObject engineeringInspectionJson(const EngineeringInspectionTask &t){QJsonObject result{{"schemaVersion",1},{"recordType","engineeringInspection"},
    {"projectId",t.projectId},{"revisionId",t.revisionId},{"taskId",t.taskId},{"actorUserId",t.actorUserId},{"inputSha256",t.inputSha256},
    {"setupRowVersion",QString::number(t.setupRowVersion)},{"revisionRowVersion",QString::number(t.revisionRowVersion)},{"rowVersion",QString::number(t.rowVersion)},
    {"state",t.state},{"totalFiles",t.totalFiles},{"rowCount",sum(t.reports,"rows")},{"errorCount",sum(t.reports,"errorCount")},
    {"generationEligible",false},{"reports",t.reports},{"createdAt",t.createdAt.toUTC().toString(Qt::ISODateWithMs)},{"updatedAt",t.updatedAt.toUTC().toString(Qt::ISODateWithMs)}};
    if(!t.validationProfile.isEmpty())result["validation"]=QJsonObject{{"profile",t.validationProfile},{"completed",t.semanticCompleted}};
    return result;}
bool decodeEngineeringInspection(QByteArrayView raw,EngineeringInspectionTask *out,QString *error){
    auto fail=[&]{if(error)*error=QStringLiteral("分批检查任务的字段、版本或进度无法核验");return false;};
    if(!out||raw.isEmpty()||raw.size()>MaximumEngineeringInspectionBytes)return fail();
    const auto doc=QJsonDocument::fromJson(raw.toByteArray());const auto o=doc.object();
    auto base=o;base.remove("validation");
    if(!doc.isObject()||!fields(base,{"schemaVersion","recordType","projectId","revisionId","taskId","actorUserId","inputSha256","setupRowVersion","revisionRowVersion","rowVersion","state","totalFiles","rowCount","errorCount","generationEligible","reports","createdAt","updatedAt"})
        ||o["schemaVersion"]!=1||o["recordType"]!="engineeringInspection"||o["generationEligible"]!=false||!hash(o["inputSha256"]))return fail();
    for(const auto *key:{"projectId","revisionId","taskId","actorUserId"})if(!equipment::isEquipmentIdentifier(o[key].toString()))return fail();
    EngineeringInspectionTask t;t.projectId=o["projectId"].toString();t.revisionId=o["revisionId"].toString();t.taskId=o["taskId"].toString();t.actorUserId=o["actorUserId"].toString();t.inputSha256=o["inputSha256"].toString();t.state=o["state"].toString();
    if(!version(o["setupRowVersion"],t.setupRowVersion)||!version(o["revisionRowVersion"],t.revisionRowVersion)||!version(o["rowVersion"],t.rowVersion)
        ||!QSet<QString>{"pending","completed","failed","cancelled"}.contains(t.state)||!integer(o["totalFiles"],160)||o["totalFiles"].toInt()<1
        ||!o["reports"].isArray()||o["reports"].toArray().size()>o["totalFiles"].toInt())return fail();
    t.totalFiles=o["totalFiles"].toInt();t.reports=o["reports"].toArray();
    if(o.contains("validation")) {
        const auto validation=o["validation"].toObject();
        if(!o["validation"].isObject()||!fields(validation,{"profile","completed"})||validation["profile"]!="iec104-input-v1"||!validation["completed"].isBool())return fail();
        t.validationProfile=validation["profile"].toString();t.semanticCompleted=validation["completed"].toBool();
        if(t.semanticCompleted!=(t.state=="completed"))return fail();
    }
    if(t.rowVersion!=quint64(t.reports.size()+1+(t.semanticCompleted?1:0)+(t.state=="cancelled"?1:0)))return fail();QSet<QString> ids;
    for(const auto &v:t.reports){const auto r=v.toObject();
        if(!v.isObject()||!fields(r,{"channelId","fileId","name","sha256","format","sheetName","headerRow","rows","excludedRows","errorCount","complete","issues"})
            ||!equipment::isEquipmentIdentifier(r["channelId"].toString())||!equipment::isEquipmentIdentifier(r["fileId"].toString())||ids.contains(r["fileId"].toString())
            ||!text(r["name"],256)||!hash(r["sha256"])||!QSet<QString>{"csv","tsv","txt","xls","xlsx"}.contains(r["format"].toString())||!text(r["sheetName"],128,true)
            ||!integer(r["headerRow"],1000)||!r["headerRow"].toInt()||!integer(r["rows"],100001)||!integer(r["excludedRows"],11001)||!integer(r["errorCount"],1000000)
            ||!r["complete"].isBool()||(!r["complete"].toBool()&&!r["errorCount"].toInt())||!r["issues"].isArray()||r["issues"].toArray().size()>20||r["issues"].toArray().size()!=qMin(20,r["errorCount"].toInt()))return fail();
        for(const auto &e:r["issues"].toArray()){const auto issue=e.toObject();if(!e.isObject()||!fields(issue,{"code","message","row"})||!text(issue["code"],64)||!text(issue["message"],512)||!integer(issue["row"],11001))return fail();}
        ids.insert(r["fileId"].toString());
    }
    if(!integer(o["rowCount"],100001)||o["rowCount"].toInt()!=sum(t.reports,"rows")||!integer(o["errorCount"],160000000)||o["errorCount"].toInt()!=sum(t.reports,"errorCount")
        ||(t.state=="pending"&&t.reports.size()>=t.totalFiles&&t.validationProfile.isEmpty())||(t.state=="completed"&&t.reports.size()!=t.totalFiles)
        ||(t.state=="failed"&&o["rowCount"].toInt()!=100001)||(t.state!="failed"&&o["rowCount"].toInt()>100000))return fail();
    t.createdAt=QDateTime::fromString(o["createdAt"].toString(),Qt::ISODateWithMs);t.updatedAt=QDateTime::fromString(o["updatedAt"].toString(),Qt::ISODateWithMs);
    for(const auto *key:{"createdAt","updatedAt"}){const auto date=QDateTime::fromString(o[key].toString(),Qt::ISODateWithMs);if(!date.isValid()||date.toUTC().toString(Qt::ISODateWithMs)!=o[key].toString())return fail();}
    if(t.updatedAt<t.createdAt)return fail();*out=std::move(t);return true;
}
bool engineeringInspectionMatches(const EngineeringInspectionTask &t,const EngineeringInputState &s){
    QJsonObject input;return t.projectId==s.project.projectId&&t.revisionId==s.revision.revisionId&&t.setupRowVersion==s.setup.rowVersion&&t.revisionRowVersion==s.revision.rowVersion
        &&decodeEngineeringSetup(s.setup.setupJson,&input)&&(input["scheme"]=="central"||input["scheme"]=="forward")&&t.inputSha256==QString::fromLatin1(engineeringDigest(engineeringEditableSetup(input)));
}
std::optional<EngineeringInspectionTask> createEngineeringInspection(const EngineeringInputState &s,QStringView id,QStringView actor){
    QJsonObject input;if(!s.setup.rowVersion||!decodeEngineeringSetup(s.setup.setupJson,&input)||(input["scheme"]!="central"&&input["scheme"]!="forward"))return {};
    for(const auto &source:input["sources"].toArray())if(source.toObject()["files"].toArray().isEmpty())return {};
    EngineeringInspectionTask t;t.projectId=s.project.projectId;t.revisionId=s.revision.revisionId;t.taskId=id.toString();t.actorUserId=actor.toString();t.setupRowVersion=s.setup.rowVersion;t.revisionRowVersion=s.revision.rowVersion;
    t.inputSha256=QString::fromLatin1(engineeringDigest(engineeringEditableSetup(input)));t.totalFiles=files(input).size();t.validationProfile="iec104-input-v1";t.createdAt=t.updatedAt=QDateTime::currentDateTimeUtc();
    EngineeringInspectionTask checked;if(!decodeEngineeringInspection(bytes(engineeringInspectionJson(t)),&checked))return {};return t;
}
std::optional<EngineeringInspectionTask> advanceEngineeringInspection(const EngineeringInspectionTask &task,const EngineeringInputState &state,const std::function<bool()> &cancelled){
    if(task.state!="pending"||!engineeringInspectionMatches(task,state)||(cancelled&&cancelled()))return {};
    const auto input=QJsonDocument::fromJson(state.setup.setupJson).object();const auto all=files(input);if(all.size()!=task.totalFiles||task.reports.size()>all.size())return {};
    if(task.reports.size()==all.size()) {
        if(task.validationProfile!="iec104-input-v1"||task.semanticCompleted)return {};
        auto next=task;if(!inspectEngineeringInputSemantics(next,input,cancelled))return {};
        next.semanticCompleted=true;next.state="completed";++next.rowVersion;next.updatedAt=qMax(next.updatedAt,QDateTime::currentDateTimeUtc());
        EngineeringInspectionTask checked;if(!decodeEngineeringInspection(bytes(engineeringInspectionJson(next)),&checked))return {};return next;
    }
    auto t=task;const auto f=all[task.reports.size()].toObject();const auto raw=QByteArray::fromBase64(f["contentBase64"].toString().toLatin1());
    const auto format=f["format"].toString();QString sheet=f["sheetName"].toString();const auto header=f["headerRow"].toInt();
    const int previousRows=sum(task.reports,"rows");
    int rows=0,excluded=0,errors=0,width=0;bool headerSeen=false,complete=true,limit=false;QJsonArray issues;
    auto issue=[&](QString code,QString message,int row){++errors;if(issues.size()<20)issues.append(QJsonObject{{"code",code.left(64)},{"message",message.left(512)},{"row",qBound(0,row,11001)}});};
    Import::Callbacks callbacks;callbacks.cancelled=cancelled;
    auto consume=[&](const Import::Record &r){
        if(r.row>11000){complete=false;issue("FILE_ROW_LIMIT",QStringLiteral("单份点表超过11000记录扫描预算"),r.row);return false;}
        for(const auto &v:r.errors){const auto e=v.toObject();issue(e["code"].toString(),e["message"].toString(),r.row);}
        if(r.row<header)return true;
        if(!headerSeen){headerSeen=true;width=r.cells.size();if(!width){issue("HEADER_EMPTY",QStringLiteral("表头为空"),r.row);complete=false;return false;}
            const auto mapping=f["mapping"].toObject();for(auto it=mapping.begin();it!=mapping.end();++it)if(it.value().toInt()>=width)issue("MAPPING_OUTSIDE",QStringLiteral("映射列超过表头宽度：%1").arg(it.key()),r.row);return true;}
        bool blank=true;for(const auto &cell:r.cells)blank&=cell.trimmed().isEmpty();if(blank&&r.errors.isEmpty())return true;
        if(f.contains("dataEndRow")&&r.row>f["dataEndRow"].toInt()){++excluded;return true;}
        ++rows;if(previousRows+rows>100000){limit=true;complete=false;issue("TOTAL_ROW_LIMIT",QStringLiteral("资料超过10万数据行预算"),r.row);return false;}
        if(r.cells.size()!=width)issue("ROW_WIDTH",QStringLiteral("数据列数与表头不一致"),r.row);return true;
    };
    Import::ReadError error;
    if(f["autoRecognize"].toBool()) {complete=false;issue("EXPLICIT_SHEET_REQUIRED",QStringLiteral("分批检查要求明确表头和工作表，请关闭自动多表识别后检查"),0);}
    else if(format=="xls"||format=="xlsx"){
        const auto inspected=format=="xls"?powercomm::pointtable::XlsPointTable::inspect(raw):powercomm::pointtable::XlsxPointTable::inspect(raw);
        if(!inspected.valid){complete=false;issue(inspected.code,inspected.message,0);}
        else {if(sheet.isEmpty()&&inspected.sheets.size()==1)sheet=inspected.sheets.first().toObject()["name"].toString();
            if(sheet.isEmpty()){complete=false;issue("SHEET_REQUIRED",QStringLiteral("请选择本次检查的工作表"),0);}
            else error=format=="xls"?powercomm::pointtable::XlsPointTable::readRecords(raw,sheet,header,consume,callbacks):powercomm::pointtable::XlsxPointTable::readRecords(raw,sheet,header,consume,callbacks);}
    }else if(format=="txt")error=Import::readTextRecords(raw,header,consume,callbacks);
    else error=Import::readRecords(raw,format=="tsv"?QChar('\t'):QChar(','),consume,callbacks);
    if(error.cancelled||(cancelled&&cancelled()))return {};
    if(!error.code.isEmpty()){complete=false;issue(error.code,error.message,error.row);}
    if(!headerSeen&&!errors){complete=false;issue("HEADER_MISSING",QStringLiteral("未找到指定表头"),0);}
    t.reports.append(QJsonObject{{"channelId",f["channelId"]},{"fileId",f["fileId"]},{"name",f["name"]},{"sha256",f["sha256"]},{"format",format},{"sheetName",sheet},{"headerRow",header},
        {"rows",rows},{"excludedRows",excluded},{"errorCount",errors},{"complete",complete},{"issues",issues}});
    ++t.rowVersion;t.updatedAt=qMax(t.updatedAt,QDateTime::currentDateTimeUtc());t.state=limit?"failed":t.reports.size()==t.totalFiles&&t.validationProfile.isEmpty()?"completed":"pending";
    EngineeringInspectionTask checked;if(!decodeEngineeringInspection(bytes(engineeringInspectionJson(t)),&checked))return {};return t;
}
PackageParticipantDescriptor EngineeringInspectionPackageCodec::descriptor(){return {"project.engineeringInspections","project",1,{"project.engineeringSetups","identity.accounts"},{PackageCoverage::FullBackup},47};}
QByteArray EngineeringInspectionPackageCodec::encode(const EngineeringInspectionTask &t){const auto raw=bytes(engineeringInspectionJson(t));EngineeringInspectionTask checked;return decodeEngineeringInspection(raw,&checked)?raw:QByteArray{};}
bool EngineeringInspectionPackageCodec::decode(QByteArrayView raw,ProjectPackageImportMode mode,std::optional<EngineeringInspectionTask> *out,QString *error){EngineeringInspectionTask t;if(!out||!decodeEngineeringInspection(raw,&t,error))return false;if(mode==ProjectPackageImportMode::BackupRestore)*out=t;else out->reset();return true;}
}
