#include "powercommscada/project/EngineeringReview.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <limits>

namespace powercommscada::project {
namespace {
QByteArray bytes(const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
bool exact(const QJsonObject &o,const QStringList &fields){if(o.size()!=fields.size())return false;for(const auto &f:fields)if(!o.contains(f))return false;return true;}
bool version(const QJsonValue &v,bool zero=false){bool ok=false;const auto n=v.toString().toULongLong(&ok);return ok&&(zero||n)&&n<std::numeric_limits<quint64>::max()&&QString::number(n)==v.toString();}
bool integer(const QJsonValue &v,int maximum){return v.isDouble()&&v.toDouble()==v.toInt(-1)&&v.toInt(-1)>=0&&v.toInt()<=maximum;}
bool sha(const QJsonValue &v){const auto s=v.toString().toLatin1();return s.size()==64&&QByteArray::fromHex(s).toHex()==s;}
QJsonObject proposed(const QJsonObject &c){return {{"type",c["type"]},{"name",c["name"]},{"unit",c["unit"]},{"inputs",QJsonArray{QJsonObject{{"bindingId",c["bindingId"]},{"channelId",c["channelId"]},{"ioa",c["ioa"]},{"typeId",c["typeId"]},{"enabled",true}}}}};}
}
bool validateEngineeringPreparation(const QJsonObject &p,const EngineeringStagingTask &t){
    if(!exact(p,{"schemaVersion","state","planTaskRowVersion","planContentSha256","sourceSha256","preparedSha256","afterRow","pointCount","startedAt"})||p["schemaVersion"]!=1||!QStringList{"preparing","completed"}.contains(p["state"].toString())||!version(p["planTaskRowVersion"])||p["planTaskRowVersion"].toString().toULongLong()>=t.rowVersion||!sha(p["planContentSha256"])||!sha(p["sourceSha256"])||!sha(p["preparedSha256"])||!integer(p["afterRow"],t.rowCount)||!integer(p["pointCount"],100000)||p["pointCount"].toInt()>p["afterRow"].toInt()||t.state!="completed"||t.reviewPlan.isEmpty()||t.reviewPlan["readyForGeneration"]!=true||t.reviewPlan["taskRowVersion"]!=p["planTaskRowVersion"]||t.reviewPlan["contentSha256"]!=p["planContentSha256"])return false;
    const auto time=QDateTime::fromString(p["startedAt"].toString(),Qt::ISODateWithMs);if(!time.isValid()||time.toUTC().toString(Qt::ISODateWithMs)!=p["startedAt"].toString()||time<t.createdAt||time>t.updatedAt)return false;
    const bool complete=p["state"]=="completed";
    return complete==(p["afterRow"].toInt()==t.rowCount)&&(!complete||(p["sourceSha256"]==p["planContentSha256"]&&p["pointCount"]==t.reviewPlan["pointCount"]));
}
bool validateEngineeringPreparedRow(const QJsonObject &p,const QJsonObject &row){
    if(!exact(p,{"schemaVersion","planTaskRowVersion","choice","point","sha256"})||p["schemaVersion"]!=1||!version(p["planTaskRowVersion"])||!sha(p["sha256"])||p["choice"].toString()!=engineeringReviewChoice(row)||!QStringList{"keep_current","use_source","delete"}.contains(p["choice"].toString()))return false;
    auto content=p;content.remove("sha256");if(QString::fromLatin1(QCryptographicHash::hash(bytes(content),QCryptographicHash::Sha256).toHex())!=p["sha256"].toString())return false;
    const auto choice=p["choice"].toString();const bool absent=choice=="delete"||(choice=="keep_current"&&row["current"].isNull());if(absent)return p["point"].isNull();
    if(!p["point"].isObject())return false;auto value=p["point"].toObject();if(!exact(value,{"type","name","unit","inputs","historyPolicy","stateSemantics","sourceRowVersion"})||!version(value["sourceRowVersion"],true)||(row["current"].isNull()!=(value["sourceRowVersion"]=="0")))return false;
    LogicalPoint point;point.projectId=row["projectId"].toString();point.revisionId=row["revisionId"].toString();point.pointId=row["pointId"].toString();point.name=value["name"].toString();point.unit=value["unit"].toString();if(!parseLogicalPointType(value["type"].toString(),&point.type)||!value["inputs"].isArray()||!decodeIec104InputBindings(QJsonDocument(value["inputs"].toArray()).toJson(QJsonDocument::Compact),&point.iec104Inputs))return false;
    if(!value["historyPolicy"].isNull()){history::HistoryRecordPolicy policy;if(!value["historyPolicy"].isObject()||!decodeHistoryRecordPolicy(bytes(value["historyPolicy"].toObject()),&policy))return false;point.historyPolicy=policy;}
    if(!value["stateSemantics"].isNull()){SinglePointStateSemantics semantics;if(!value["stateSemantics"].isObject()||!decodeSinglePointStateSemantics(bytes(value["stateSemantics"].toObject()),&semantics))return false;point.stateSemantics=semantics;}
    return validateLogicalPoint(point)&&engineeringComparablePoint(point)==(choice=="use_source"?proposed(row["candidate"].toObject()):row["current"].toObject());
}
QJsonObject prepareEngineeringRow(const QJsonObject &row,const std::optional<LogicalPoint> &current,quint64 planVersion){
    if(!validateEngineeringStagedRow(row)||row.contains("prepared")||!planVersion||row["current"].isNull()!=!current)return {};
    if(current&&(current->projectId!=row["projectId"]||current->revisionId!=row["revisionId"]||current->pointId!=row["pointId"]||engineeringComparablePoint(*current)!=row["current"].toObject()))return {};
    const auto choice=engineeringReviewChoice(row);if(choice=="unresolved")return {};
    QJsonObject result{{"schemaVersion",1},{"planTaskRowVersion",QString::number(planVersion)},{"choice",choice},{"point",QJsonValue(QJsonValue::Null)}};
    if(choice!="delete"&&(choice=="use_source"||current)){
        auto point=choice=="use_source"?proposed(row["candidate"].toObject()):row["current"].toObject();
        std::optional<history::HistoryRecordPolicy> history=current?current->historyPolicy:std::optional<history::HistoryRecordPolicy>{history::HistoryRecordPolicy{}};
        if(!current&&(point["type"]=="analog"||point["type"]=="counter")){history->onValueChange=false;history->periodicMillis=60000;}
        point["historyPolicy"]=history?QJsonValue(QJsonDocument::fromJson(encodeHistoryRecordPolicy(*history)).object()):QJsonValue(QJsonValue::Null);
        point["stateSemantics"]=current&&current->stateSemantics?QJsonValue(QJsonDocument::fromJson(encodeSinglePointStateSemantics(*current->stateSemantics)).object()):QJsonValue(QJsonValue::Null);
        point["sourceRowVersion"]=current?QString::number(current->rowVersion):QStringLiteral("0");result["point"]=point;
    }
    result["sha256"]=QString::fromLatin1(QCryptographicHash::hash(bytes(result),QCryptographicHash::Sha256).toHex());return validateEngineeringPreparedRow(result,row)?result:QJsonObject{};
}
}
