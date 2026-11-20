#include "powercommscada/control/ControlSceneRun.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <limits>

namespace powercommscada::control {
namespace {
QString date(const QDateTime &v){return v.isValid()?v.toString(Qt::ISODateWithMs):QString{};}
bool utc(const QDateTime &v){return v.isValid()&&v.timeSpec()==Qt::UTC;}
bool hash(const QByteArray &v){return v.size()==64&&QByteArray::fromHex(v).toHex()==v;}
bool exact(const QJsonObject &o,std::initializer_list<const char*>keys){if(o.size()!=qsizetype(keys.size()))return false;for(const auto k:keys)if(!o.contains(k))return false;return true;}
bool version(const QJsonValue &v,quint64 *out){if(!v.isString())return false;bool ok=false;const auto n=v.toString().toULongLong(&ok);if(!ok||QString::number(n)!=v.toString()||n==std::numeric_limits<quint64>::max())return false;*out=n;return true;}
bool actorValid(const ControlActor &a,bool optional=false,bool allowSystem=true){
    if(optional&&a.actorId.isEmpty()&&a.sessionId.isEmpty()&&!a.authzVersion&&!a.system)return true;
    if(!isControlIdentifier(a.actorId)||!a.authzVersion)return false;
    if(a.system)return allowSystem&&a.sessionId.isEmpty();
    static const QRegularExpression uuid("\\A[a-fA-F0-9]{8}-[a-fA-F0-9]{4}-[a-fA-F0-9]{4}-[a-fA-F0-9]{4}-[a-fA-F0-9]{12}\\z");
    return uuid.match(a.sessionId).hasMatch();
}
QJsonObject actorJson(const ControlActor &a){return {{"actorId",a.actorId},{"sessionId",a.sessionId},{"authzVersion",QString::number(a.authzVersion)},{"system",a.system}};}
bool readActor(const QJsonValue &v,ControlActor *out){
    const auto o=v.toObject();if(!v.isObject()||!exact(o,{"actorId","sessionId","authzVersion","system"})||!o["actorId"].isString()||!o["sessionId"].isString()||!o["system"].isBool())return false;
    ControlActor a;a.actorId=o["actorId"].toString();a.sessionId=o["sessionId"].toString();a.system=o["system"].toBool();if(!version(o["authzVersion"],&a.authzVersion))return false;*out=a;return true;
}
QByteArray digest(const QJsonObject &o){return QCryptographicHash::hash(QJsonDocument(o).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex();}
const QStringList runNames{"awaiting_approval","ready","running","completed","stopped","interrupted","rejected","expired","result_unknown"};
const QStringList stepNames{"pending","prepared","sent","completed","rejected","unknown","cancelled"};
bool dateValue(const QJsonValue &v,QDateTime *out){if(!v.isString())return false;if(v.toString().isEmpty()){*out={};return true;}const auto t=QDateTime::fromString(v.toString(),Qt::ISODateWithMs);if(!utc(t)||date(t)!=v.toString())return false;*out=t;return true;}
}
QString controlRunStatusName(ControlRunStatus s){const auto i=int(s);return i>=0&&i<runNames.size()?runNames[i]:QString{};}
QString controlRunStepStatusName(ControlRunStepStatus s){const auto i=int(s);return i>=0&&i<stepNames.size()?stepNames[i]:QString{};}
bool controlRunTerminal(ControlRunStatus s){return s!=ControlRunStatus::AwaitingApproval&&s!=ControlRunStatus::Ready&&s!=ControlRunStatus::Running;}
bool controlRunApprovalRequired(const ControlSceneRun &r){for(const auto &t:r.frozen.targets)if(t.approvalRequired)return true;return false;}
QJsonObject controlRunManifestToJson(const ControlSceneRun &r){
    QJsonArray values;QHash<QString,const ControlTarget*> targets;for(const auto &t:r.frozen.targets)targets.insert(t.targetId,&t);
    if(r.frozen.scenes.size()==1)for(const auto &step:r.frozen.scenes[0].steps){const auto t=targets.value(step.targetId,nullptr);
        if(!t||!t->operation||!t->protocolControl||!t->protocolControl->encoding)return {};
        const auto wire=encodeControlWireValue(*t->protocolControl->encoding,*t->operation,step.parameter.value);if(!wire)return {};
        values.append(QJsonObject{{"typeId",wire->typeId},{"engineeringValue",wire->engineeringValue},{"protocolValue",wire->protocolValue},{"encodedHex",QString::fromLatin1(wire->encodedValue.toHex())}});
    }
    return {{"schemaVersion",2},{"runId",r.runId},{"frozen",controlTargetSetToJson(r.frozen)},{"actor",actorJson(r.actor)},
        {"createdAt",date(r.createdAtUtc)},{"dependencySha256",QString::fromLatin1(r.dependencySha256)},{"wireValues",values}};
}
QByteArray controlRunManifestDigest(const ControlSceneRun &r){const auto manifest=controlRunManifestToJson(r);return manifest.isEmpty()?QByteArray{}:digest(manifest);}
QJsonObject controlSceneRunToJson(const ControlSceneRun &r){
    QJsonArray steps;for(const auto &s:r.steps)steps.append(QJsonObject{{"commandId",s.commandId},{"status",controlRunStepStatusName(s.status)},{"commandRowVersion",QString::number(s.commandRowVersion)}});
    return {{"schemaVersion",2},{"recordType","controlSceneRun"},{"manifest",controlRunManifestToJson(r)},{"manifestSha256",QString::fromLatin1(r.manifestSha256)},
        {"approver",actorJson(r.approver)},{"stopActor",actorJson(r.stopActor)},{"approvedAt",date(r.approvedAtUtc)},{"startedAt",date(r.startedAtUtc)},
        {"deadline",date(r.deadlineUtc)},{"stopRequestedAt",date(r.stopRequestedAtUtc)},{"updatedAt",date(r.updatedAtUtc)},
        {"steps",steps},{"status",controlRunStatusName(r.status)},{"rowVersion",QString::number(r.rowVersion)},{"reasonCode",r.reasonCode},{"archived",r.archived}};
}
bool validateControlSceneRun(const ControlSceneRun &r){
    static const QRegularExpression id("\\A[a-f0-9]{32}\\z");
    if(!id.match(r.runId).hasMatch()||r.frozen.schemaVersion!=2||!r.frozen.rowVersion||!r.frozen.revisionRowVersion
        ||r.frozen.targets.isEmpty()||r.frozen.targets.size()>16||r.frozen.scenes.size()!=1||!r.frozen.scenes[0].enabled
        ||!validateControlTargetSet(r.frozen)||!actorValid(r.actor)||!actorValid(r.approver,true,false)||!actorValid(r.stopActor,true)
        ||!hash(r.dependencySha256)||!hash(r.manifestSha256)||r.manifestSha256!=controlRunManifestDigest(r)
        ||!utc(r.createdAtUtc)||!utc(r.updatedAtUtc)||r.updatedAtUtc<r.createdAtUtc||!r.rowVersion||r.rowVersion==std::numeric_limits<quint64>::max()
        ||controlRunStatusName(r.status).isEmpty()||(!r.reasonCode.isEmpty()&&!isControlIdentifier(r.reasonCode)))return false;
    const auto &scene=r.frozen.scenes[0];QSet<QString> required;
    for(const auto &s:scene.steps)required.insert(s.targetId);
    if(required.size()!=r.frozen.targets.size()||r.steps.size()!=scene.steps.size())return false;
    for(const auto &t:r.frozen.targets)if(!required.contains(t.targetId)||!t.operation||!t.enabled||t.executionMode!="protocol"||!t.protocolControl||!t.feedback)return false;
    const bool approval=controlRunApprovalRequired(r),approved=!r.approver.actorId.isEmpty();
    if(r.actor.system&&(!scene.trigger||scene.trigger->systemId!=r.actor.actorId||approval||approved))return false;
    if(approved){if(!approval||r.approver.actorId==r.actor.actorId||!utc(r.approvedAtUtc)||r.approvedAtUtc<r.createdAtUtc
        ||r.approvedAtUtc>=r.createdAtUtc.addSecs(300)||r.approvedAtUtc>r.updatedAtUtc)return false;}
    else if(r.approvedAtUtc.isValid())return false;
    const bool begun=r.startedAtUtc.isValid();
    if(begun){if(!utc(r.startedAtUtc)||!utc(r.deadlineUtc)||r.startedAtUtc!=(approval?r.approvedAtUtc:r.createdAtUtc)
        ||r.deadlineUtc!=r.startedAtUtc.addSecs(scene.durationSeconds)||r.startedAtUtc>r.updatedAtUtc||approval&&!approved)return false;}
    else if(r.deadlineUtc.isValid()||approved||!approval)return false;
    if(r.status==ControlRunStatus::AwaitingApproval&&(!approval||approved||begun))return false;
    if((r.status==ControlRunStatus::Ready||r.status==ControlRunStatus::Running||r.status==ControlRunStatus::Completed)&&!begun)return false;
    if(r.stopRequestedAtUtc.isValid()){
        if(!utc(r.stopRequestedAtUtc)||r.stopActor.actorId.isEmpty()||r.stopRequestedAtUtc<r.createdAtUtc||r.stopRequestedAtUtc>r.updatedAtUtc)return false;
    }else if(!r.stopActor.actorId.isEmpty())return false;
    if(r.status==ControlRunStatus::Stopped&&!r.stopRequestedAtUtc.isValid())return false;
    if(controlRunTerminal(r.status)&&r.status!=ControlRunStatus::Completed&&r.reasonCode.isEmpty())return false;
    bool prefix=true,unknown=false;int active=0,completed=0,unknownCount=0;
    for(qsizetype i=0;i<r.steps.size();++i){const auto &s=r.steps[i];
        if(s.commandId!=controlSceneCommandId(scene.sceneId,r.runId,int(i),2)||controlRunStepStatusName(s.status).isEmpty()
            ||s.commandRowVersion==std::numeric_limits<quint64>::max())return false;
        if(s.status==ControlRunStepStatus::Completed){if(!prefix||!s.commandRowVersion)return false;++completed;continue;}
        if(s.status==ControlRunStepStatus::Prepared||s.status==ControlRunStepStatus::Sent){if(!prefix||++active>1||!s.commandRowVersion)return false;}
        if(s.status==ControlRunStepStatus::Unknown){if(!s.commandRowVersion||++unknownCount>1)return false;unknown=true;}
        if(s.status==ControlRunStepStatus::Rejected&&(!s.commandRowVersion||!controlRunTerminal(r.status)))return false;
        if(s.status==ControlRunStepStatus::Pending&&s.commandRowVersion)return false;
        prefix=false;
        if((r.status==ControlRunStatus::AwaitingApproval||r.status==ControlRunStatus::Ready)&&s.status!=ControlRunStepStatus::Pending)return false;
        if(controlRunTerminal(r.status)&&(s.status==ControlRunStepStatus::Pending||s.status==ControlRunStepStatus::Prepared||s.status==ControlRunStepStatus::Sent))return false;
    }
    if((r.status==ControlRunStatus::AwaitingApproval||r.status==ControlRunStatus::Ready)&&completed)return false;
    if((r.status==ControlRunStatus::Completed)!=(completed==r.steps.size())||(r.status==ControlRunStatus::ResultUnknown&&!unknown)
        ||(r.status==ControlRunStatus::Stopped&&unknown)||(!controlRunTerminal(r.status)&&unknown))return false;
    return QJsonDocument(controlSceneRunToJson(r)).toJson(QJsonDocument::Compact).size()<=MaximumControlSceneRunBytes;
}
bool decodeControlSceneRun(QByteArrayView bytes,ControlSceneRun *out){
    if(!out||bytes.isEmpty()||bytes.size()>MaximumControlSceneRunBytes)return false;
    const auto o=QJsonDocument::fromJson(bytes.toByteArray()).object();ControlSceneRun r;
    if(!exact(o,{"schemaVersion","recordType","manifest","manifestSha256","approver","stopActor","approvedAt","startedAt","deadline","stopRequestedAt","updatedAt","steps","status","rowVersion","reasonCode","archived"})
        ||o["schemaVersion"]!=2||o["recordType"]!="controlSceneRun"||!o["archived"].isBool()||!o["steps"].isArray()||o["steps"].toArray().size()>16)return false;
    const auto m=o["manifest"].toObject();
    if(!o["manifest"].isObject()||!exact(m,{"schemaVersion","runId","frozen","actor","createdAt","dependencySha256","wireValues"})||m["schemaVersion"]!=2
        ||!m["runId"].isString()||!m["dependencySha256"].isString()||!m["frozen"].isObject()||!m["wireValues"].isArray()
        ||!readActor(m["actor"],&r.actor)||!readActor(o["approver"],&r.approver)||!readActor(o["stopActor"],&r.stopActor)
        ||!decodeControlTargetSet(QJsonDocument(m["frozen"].toObject()).toJson(QJsonDocument::Compact),&r.frozen)
        ||!dateValue(m["createdAt"],&r.createdAtUtc)||!dateValue(o["approvedAt"],&r.approvedAtUtc)||!dateValue(o["startedAt"],&r.startedAtUtc)
        ||!dateValue(o["deadline"],&r.deadlineUtc)||!dateValue(o["stopRequestedAt"],&r.stopRequestedAtUtc)||!dateValue(o["updatedAt"],&r.updatedAtUtc)
        ||!version(o["rowVersion"],&r.rowVersion)||!o["manifestSha256"].isString()||!o["reasonCode"].isString()||!o["status"].isString())return false;
    const auto status=runNames.indexOf(o["status"].toString());if(status<0)return false;r.status=ControlRunStatus(status);
    r.runId=m["runId"].toString();r.dependencySha256=m["dependencySha256"].toString().toLatin1();r.manifestSha256=o["manifestSha256"].toString().toLatin1();r.reasonCode=o["reasonCode"].toString();r.archived=o["archived"].toBool();
    for(const auto &v:o["steps"].toArray()){const auto s=v.toObject();ControlRunStepRecord step;
        if(!v.isObject()||!exact(s,{"commandId","status","commandRowVersion"})||!s["commandId"].isString()||!s["status"].isString()||!version(s["commandRowVersion"],&step.commandRowVersion))return false;
        const auto state=stepNames.indexOf(s["status"].toString());if(state<0)return false;step.status=ControlRunStepStatus(state);step.commandId=s["commandId"].toString();r.steps.append(step);
    }
    if(controlRunManifestToJson(r)!=m||!validateControlSceneRun(r))return false;*out=std::move(r);return true;
}
std::optional<ControlSceneRun> freezeControlSceneRun(ControlTargetSet frozen,QString id,ControlActor actor,QByteArray dependencies,const QDateTime &now){
    ControlSceneRun r;r.runId=std::move(id);r.frozen=std::move(frozen);r.actor=std::move(actor);r.dependencySha256=std::move(dependencies);r.createdAtUtc=r.updatedAtUtc=now;
    if(r.frozen.scenes.size()!=1)return {};
    for(int i=0;i<r.frozen.scenes[0].steps.size();++i)r.steps.append({controlSceneCommandId(r.frozen.scenes[0].sceneId,r.runId,i,2),ControlRunStepStatus::Pending,0});
    if(!controlRunApprovalRequired(r)){r.status=ControlRunStatus::Ready;r.startedAtUtc=now;r.deadlineUtc=now.addSecs(r.frozen.scenes[0].durationSeconds);}
    r.manifestSha256=controlRunManifestDigest(r);if(!validateControlSceneRun(r))return {};return r;
}
bool controlSceneRunTransitionAllowed(const ControlSceneRun &old,const ControlSceneRun &next){
    if(!validateControlSceneRun(old)||!validateControlSceneRun(next)||old.archived||next.archived||controlRunTerminal(old.status)
        ||old.manifestSha256!=next.manifestSha256||controlRunManifestToJson(old)!=controlRunManifestToJson(next)
        ||next.rowVersion!=old.rowVersion+1||next.updatedAtUtc<old.updatedAtUtc)return false;
    const bool approved=old.status==ControlRunStatus::AwaitingApproval&&next.status==ControlRunStatus::Ready;
    if(!approved&&(actorJson(old.approver)!=actorJson(next.approver)||old.approvedAtUtc!=next.approvedAtUtc||old.startedAtUtc!=next.startedAtUtc||old.deadlineUtc!=next.deadlineUtc))return false;
    if(old.stopRequestedAtUtc.isValid()&&(old.stopRequestedAtUtc!=next.stopRequestedAtUtc||actorJson(old.stopActor)!=actorJson(next.stopActor)))return false;
    if(next.status==ControlRunStatus::AwaitingApproval||old.status==ControlRunStatus::Running&&next.status==ControlRunStatus::Ready)return false;
    if(old.status==ControlRunStatus::AwaitingApproval&&!approved&&!controlRunTerminal(next.status))return false;
    for(qsizetype i=0;i<old.steps.size();++i){const auto&a=old.steps[i];const auto&b=next.steps[i];
        if(a.commandId!=b.commandId||b.commandRowVersion<a.commandRowVersion)return false;
        if(a.status==b.status){if(a.status!=ControlRunStepStatus::Sent&&a.commandRowVersion!=b.commandRowVersion)return false;continue;}
        bool allowed=false;
        switch(a.status){
        case ControlRunStepStatus::Pending:allowed=b.status==ControlRunStepStatus::Prepared||b.status==ControlRunStepStatus::Cancelled;break;
        case ControlRunStepStatus::Prepared:allowed=b.status==ControlRunStepStatus::Sent||b.status==ControlRunStepStatus::Cancelled||b.status==ControlRunStepStatus::Rejected;break;
        case ControlRunStepStatus::Sent:allowed=b.status==ControlRunStepStatus::Completed||b.status==ControlRunStepStatus::Rejected||b.status==ControlRunStepStatus::Unknown;break;
        default:break;
        }
        if(!allowed)return false;
        if(b.status==ControlRunStepStatus::Prepared||b.status==ControlRunStepStatus::Sent){
            if(old.stopRequestedAtUtc.isValid()||next.stopRequestedAtUtc.isValid()||next.status!=ControlRunStatus::Running)return false;
            for(qsizetype j=0;j<i;++j)if(old.steps[j].status!=ControlRunStepStatus::Completed)return false;
        }
    }
    return true;
}
ControlSceneRun interruptControlSceneRun(ControlSceneRun r,const QDateTime &now){
    if(r.archived||controlRunTerminal(r.status)||!utc(now)||now<r.updatedAtUtc)return r;
    r.status=ControlRunStatus::Interrupted;r.reasonCode="CONTROL_SCENE_RESTART_INTERRUPTED";r.updatedAtUtc=now;++r.rowVersion;
    for(auto &s:r.steps){if(s.status==ControlRunStepStatus::Sent)s.status=ControlRunStepStatus::Unknown;
        else if(s.status==ControlRunStepStatus::Pending||s.status==ControlRunStepStatus::Prepared)s.status=ControlRunStepStatus::Cancelled;}
    return r;
}
}
