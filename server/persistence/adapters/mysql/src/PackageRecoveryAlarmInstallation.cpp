#include "PackageRecoveryAlarmInstallationPrivate.h"
#include "powercommscada/project/AlarmRulePackageCodec.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QSqlError>
#include <QSqlQuery>

namespace powercommscada::persistence::mysql::package_recovery {
namespace {
using namespace project;
struct Failure { DbError error; };
void need(bool value,const char *code,DbErrorCode kind=DbErrorCode::InvalidData){
    if(!value)throw Failure{{kind,QStringLiteral("恢复告警规则写入验证未完成"),QString::fromLatin1(code),false}};
}
QSqlQuery query(QSqlDatabase &db,const char *sql,const QVariantList &args,const char *code){
    QSqlQuery q(db);const bool ready=q.prepare(QString::fromLatin1(sql));for(const auto &arg:args)q.addBindValue(arg);
    if(ready&&q.exec())return q;
    const auto n=q.lastError().nativeErrorCode();
    const auto kind=n==u"1062"?DbErrorCode::Conflict:n==u"1142"||n==u"1143"||n==u"1044"?DbErrorCode::PermissionDenied:
        n==u"1205"||n==u"1213"?DbErrorCode::Timeout:DbErrorCode::Unavailable;
    need(false,code,kind);return q;
}
QString identity(QStringView project,QStringView revision,QStringView local={}){
    return QString::fromUtf8(QJsonDocument(QJsonArray{project.toString(),revision.toString(),local.toString()}).toJson(QJsonDocument::Compact));
}
const QStringList metadata{"projectId","configRevision","ruleId","nodeId","ruleVersion","pointId","bindingId","channelId"};
struct Readback { bool exists=false;quint64 version=0;QByteArray envelope; };
Readback read(QSqlDatabase &db,const alarm::AlarmRule &source){
    auto q=query(db,"SELECT node_id,rule_version,point_id,binding_id,channel_id,enabled,row_version,conditions_json FROM project_alarm_rules WHERE revision_id=? AND rule_id=?",
        {source.configRevision,source.ruleId},"RECOVERY_ALARM_READ_FAILED");
    Readback result;
    if(q.next()){
        const auto payload=q.value(7).toByteArray();QJsonParseError parse;
        const auto doc=QJsonDocument::fromJson(payload,&parse);
        need(payload.size()<=alarm::MaximumAlarmRuleBytes&&parse.error==QJsonParseError::NoError&&doc.isObject(),"RECOVERY_ALARM_ROW_INVALID");
        auto object=doc.object();for(const auto &key:metadata)need(!object.contains(key),"RECOVERY_ALARM_ROW_INVALID");
        object["projectId"]=source.projectId;object["configRevision"]=source.configRevision;object["ruleId"]=source.ruleId;
        for(int i=0;i<5;++i)object[metadata[i+3]]=q.value(i).toString();
        const auto enabled=q.value(5).toInt();need(enabled==0||enabled==1,"RECOVERY_ALARM_ROW_INVALID");
        alarm::AlarmRuleRecord record;record.enabled=enabled==1;record.rowVersion=q.value(6).toULongLong();
        need(alarm::decodeAlarmRule(QJsonDocument(object).toJson(QJsonDocument::Compact),&record.rule)
            &&alarm::validateAlarmRuleRecord(record),"RECOVERY_ALARM_ROW_INVALID");
        result={true,record.rowVersion,AlarmRulePackageCodec::encode(record,PackageCoverage::FullBackup)};
        need(!result.envelope.isEmpty()&&!q.next(),"RECOVERY_ALARM_ROW_INVALID");
    }
    need(!q.lastError().isValid(),"RECOVERY_ALARM_READ_FAILED",DbErrorCode::Unavailable);return result;
}
bool matches(alarm::AlarmConditionKind kind,LogicalPointType type,quint8 asdu){
    using K=alarm::AlarmConditionKind;using T=LogicalPointType;
    const bool integer=asdu==11||asdu==12||asdu==35;
    const bool real=asdu==9||asdu==10||asdu==13||asdu==14||asdu==21||asdu==34||asdu==36;
    switch(kind){
    case K::CrossPoint:case K::ChannelConnectionLost:case K::NodeConnectionLost:case K::QualityAbnormal:return true;
    case K::BooleanEquals:case K::HeartbeatTimeout:return type==T::SinglePoint&&(asdu==1||asdu==2||asdu==30);
    case K::DoublePointEquals:return type==T::DoublePoint&&(asdu==3||asdu==4||asdu==31);
    case K::AnalogHigh:case K::AnalogLow:return type==T::Analog&&real;
    case K::IntegerHigh:case K::IntegerLow:return type==T::Analog&&integer;
    case K::Compound:return false; // alarmRuleSourceKind resolves this first.
    }
    return false;
}
}
DbResult<AlarmInstallation> prepareAlarmInstallation(QSqlDatabase &db,
    const PackageRecoveryProjectRecords &records,const PackageRecoveryPlan &plan,const QSet<QString> &newRevisions,
    ProjectInstallationRehearsal &report,const std::function<void()> &gate){
    using R=DbResult<AlarmInstallation>;
    try{
        // Reject oversized source revisions before any per-rule target SQL.
        // The complete source and plan are authenticated by the caller first.
        gate();QMap<QString,qsizetype> counts;
        for(const auto &r:records.alarmRules)
            need(++counts[r.value.rule.configRevision]<=alarm::MaximumRevisionAlarmRules,"RECOVERY_ALARM_COUNT_LIMIT",DbErrorCode::CapacityExceeded);
        QMap<QString,QList<alarm::AlarmRuleRecord>> directories;
        for (const auto &r : records.alarmRules) directories[r.value.rule.configRevision].append(r.value);
        for (const auto &directory : directories)
            need(alarm::validateAlarmRuleDependencies(directory),"RECOVERY_ALARM_INHIBITION_INVALID");
        gate();
        QMap<QString,const PackageRecoveryDecision*> decisions;
        for(const auto &d:plan.decisions)if(d.participantId==u"alarm.rules")decisions.insert(packageRecoveryEntityKeyString(d.key),&d);
        QMap<QString,QString> revisions;for(const auto &r:records.revisions)revisions.insert(r.value.revisionId,r.value.projectId);
        QMap<QString,const LogicalPoint*> points;for(const auto &p:records.points)points.insert(identity(p.value.projectId,p.value.revisionId,p.value.pointId),&p.value);
        QMap<QString,const Channel*> channels;for(const auto &c:records.channels)channels.insert(identity(c.value.projectId,c.value.revisionId,c.value.channelId),&c.value);
        AlarmInstallation prepared;
        for(const auto &r:records.alarmRules){
            gate();const auto &v=r.value;const auto &rule=v.rule;
            need(revisions.value(rule.configRevision)==rule.projectId,"RECOVERY_ALARM_REVISION_MISSING");
            const auto key=PackageRecoveryEntityKey{"alarm_rule",rule.projectId,rule.configRevision,rule.ruleId,{}};
            const auto d=decisions.value(packageRecoveryEntityKeyString(key),nullptr);
            need(d&&d->sourceSha256==r.sourceSha256,"RECOVERY_ALARM_DECISION_MISMATCH");
            need((d->classification==PackageRecoveryDecisionClass::NewEntity&&d->action==PackageRecoveryDecisionAction::StagePendingActivation)
                ||(d->classification==PackageRecoveryDecisionClass::IdenticalEntity&&d->action==PackageRecoveryDecisionAction::KeepExisting),"RECOVERY_ALARM_CONFLICT",DbErrorCode::Conflict);
            const auto point=points.value(identity(rule.projectId,rule.configRevision,rule.pointId),nullptr);
            const auto channel=channels.value(identity(rule.projectId,rule.configRevision,rule.channelId),nullptr);
            need(point&&channel&&channel->protocolId==u"iec104"&&channel->role!=ChannelRole::Forward
                &&(channel->nodeId==rule.nodeId||(!v.enabled&&rule.nodeId==u"unassigned"))
                &&(!v.enabled||(channel->enabled&&channel->iec104Client.has_value()&&rule.nodeId!=u"unassigned")),"RECOVERY_ALARM_SOURCE_INVALID");
            bool bound=false;
            for(const auto &input:point->iec104Inputs)if(input.bindingId==rule.bindingId&&input.channelId==rule.channelId
                &&(!v.enabled||input.enabled)&&matches(alarm::alarmRuleSourceKind(rule),point->type,input.typeId))bound=true;
            need(bound,"RECOVERY_ALARM_SOURCE_INVALID");
            const auto encoded=AlarmRulePackageCodec::encode(v,PackageCoverage::FullBackup);
            need(!encoded.isEmpty(),"RECOVERY_ALARM_PROJECTION_INVALID");
            const auto actual=read(db,rule);gate();const bool insert=d->action==PackageRecoveryDecisionAction::StagePendingActivation;
            if(insert){
                need(newRevisions.contains(rule.configRevision),"RECOVERY_ALARM_EXISTING_REVISION_WRITE_FORBIDDEN",DbErrorCode::Conflict);
                need(!actual.exists,"RECOVERY_ALARM_TARGET_CHANGED",DbErrorCode::Conflict);
            }else{
                need(actual.exists&&d->hasTargetRowVersion&&actual.version==d->targetRowVersion
                    &&packageRecoveryEntityContentSha256(u"alarm_rule",QJsonDocument::fromJson(actual.envelope).object())==r.sourceSha256,"RECOVERY_ALARM_TARGET_CHANGED",DbErrorCode::Conflict);
                ++report.keptAlarmRules;++report.verifiedRows;
            }
            prepared.rows.append({v,encoded,insert});
        }
        gate();return R::success(std::move(prepared));
    }catch(const Failure &f){return R::failure(f.error);}
}
DbResult<void> writeAlarmInstallation(QSqlDatabase &db,const AlarmInstallation &prepared,ProjectInstallationRehearsal &report,
    const std::function<void()> &gate,const std::function<void()> &progress){
    try{
        for(const auto &row:prepared.rows)if(row.insert){
            gate();const auto &v=row.value;const auto &r=v.rule;
            auto conditions=QJsonDocument::fromJson(alarm::encodeAlarmRule(r)).object();for(const auto &key:metadata)conditions.remove(key);
            auto q=query(db,"INSERT INTO project_alarm_rules(revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,row_version,conditions_json) VALUES(?,?,?,?,?,?,?,?,?,?)",
                {r.configRevision,r.ruleId,r.nodeId,r.ruleVersion,r.pointId,r.bindingId,r.channelId,v.enabled?1:0,QVariant::fromValue(v.rowVersion),QString::fromUtf8(QJsonDocument(conditions).toJson(QJsonDocument::Compact))},"RECOVERY_ALARM_WRITE_FAILED");
            need(q.numRowsAffected()==1,"RECOVERY_ALARM_WRITE_COUNT");q.finish();gate();
            const auto actual=read(db,r);need(actual.exists&&actual.version==v.rowVersion&&actual.envelope==row.envelope,"RECOVERY_ALARM_READBACK_MISMATCH");
            ++report.insertedAlarmRules;++report.verifiedRows;progress();gate();
        }
        return DbResult<void>::success();
    }catch(const Failure &f){return DbResult<void>::failure(f.error);}
}
}
