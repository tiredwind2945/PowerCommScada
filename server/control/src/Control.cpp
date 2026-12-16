#include "powercommscada/control/Control.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>

namespace powercommscada::control {
namespace {
bool fail(QString text, QString *error) { if (error) *error = std::move(text); return false; }
bool utc(const QDateTime &time) { return time.isValid() && time.timeSpec() == Qt::UTC; }
QString date(const QDateTime &time) { return time.isValid() ? time.toString(Qt::ISODateWithMs) : QString{}; }
bool version(const QJsonValue &value, quint64 *out) {
    if (!value.isString()) return false;
    bool ok = false; const auto text = value.toString(); const auto number = text.toULongLong(&ok);
    if (!ok || QString::number(number) != text) return false;
    *out = number; return true;
}
bool fields(const QJsonObject &object, const QSet<QString> &keys) {
    if (object.size() != keys.size()) return false;
    for (auto it = object.begin(); it != object.end(); ++it) if (!keys.contains(it.key())) return false;
    return true;
}
bool strings(const QJsonObject &object, std::initializer_list<const char *> keys) {
    for (const auto *key : keys) if (!object[QLatin1String(key)].isString()) return false;
    return true;
}
bool integer(QStringView text, qint64 *out) {
    static const QRegularExpression expression(QStringLiteral("\\A(0|-?[1-9][0-9]*)\\z"));
    if (!expression.match(text.toString()).hasMatch()) return false;
    bool ok = false; *out = text.toString().toLongLong(&ok); return ok;
}
struct ExactDecimal { bool negative=false; QString digits; int exponent=0; };
bool decimal(QStringView text, ExactDecimal *out) {
    static const QRegularExpression expression(QStringLiteral("\\A-?(0|[1-9][0-9]*)(\\.[0-9]+)?([eE][+-]?[0-9]+)?\\z"));
    if (text.isEmpty() || text.size() > 64 || !expression.match(text.toString()).hasMatch()) return false;
    ExactDecimal number;auto mantissa=text.toString();number.negative=mantissa.startsWith('-');
    if(number.negative)mantissa.remove(0,1);
    const auto scientific=mantissa.indexOf(QRegularExpression(QStringLiteral("[eE]")));
    if(scientific>=0){bool ok=false;number.exponent=mantissa.mid(scientific+1).toInt(&ok);
        if(!ok||number.exponent < -308||number.exponent > 308)return false;mantissa.truncate(scientific);}
    const auto dot=mantissa.indexOf('.');
    if(dot>=0){number.exponent-=mantissa.size()-dot-1;mantissa.remove(dot,1);}
    while(mantissa.size()>1&&mantissa.front()=='0')mantissa.remove(0,1);
    if(mantissa=="0"){number.negative=false;number.exponent=0;}
    else while(mantissa.size()>1&&mantissa.back()=='0'){mantissa.chop(1);++number.exponent;}
    number.digits=mantissa;*out=std::move(number);return true;
}
int compare(const ExactDecimal &left,const ExactDecimal &right) {
    if(left.negative!=right.negative)return left.negative?-1:1;
    int result=0;
    if(left.digits=="0"||right.digits=="0")result=left.digits==right.digits?0:left.digits=="0"?-1:1;
    else {
        const int leftMagnitude=left.digits.size()+left.exponent,rightMagnitude=right.digits.size()+right.exponent;
        if(leftMagnitude!=rightMagnitude)result=leftMagnitude<rightMagnitude?-1:1;
        else {const auto length=std::max(left.digits.size(),right.digits.size());
            for(qsizetype i=0;i<length;++i){const QChar a=i<left.digits.size()?left.digits[i]:QChar('0');const QChar b=i<right.digits.size()?right.digits[i]:QChar('0');
                if(a!=b){result=a<b?-1:1;break;}}
        }
    }
    return left.negative?-result:result;
}
bool actorValid(const ControlActor &actor, bool optional = false) {
    if(actor.system)return !optional&&isControlIdentifier(actor.actorId)&&actor.sessionId.isEmpty()&&actor.authzVersion;
    if (optional && actor.actorId.isEmpty() && actor.sessionId.isEmpty() && !actor.authzVersion) return true;
    static const QRegularExpression uuid(QStringLiteral("\\A[a-fA-F0-9]{8}-[a-fA-F0-9]{4}-[a-fA-F0-9]{4}-[a-fA-F0-9]{4}-[a-fA-F0-9]{12}\\z"));
    return isControlIdentifier(actor.actorId) && uuid.match(actor.sessionId).hasMatch() && actor.authzVersion;
}
QJsonObject actorJson(const ControlActor &actor) {
    QJsonObject result{{"actorId",actor.actorId},{"sessionId",actor.sessionId},{"authzVersion",QString::number(actor.authzVersion)}};if(actor.system)result["subjectType"]="system";return result;
}
bool readActor(const QJsonValue &value, ControlActor *actor) {
    if (!value.isObject()) return false;
    const auto object = value.toObject();
    auto keys=QSet<QString>{"actorId","sessionId","authzVersion"};if(object.contains("subjectType")){keys.insert("subjectType");if(object["subjectType"]!=QJsonValue("system"))return false;actor->system=true;}
    if (!fields(object,keys) || !strings(object,{"actorId","sessionId"})
        || !version(object["authzVersion"],&actor->authzVersion)) return false;
    actor->actorId = object["actorId"].toString(); actor->sessionId = object["sessionId"].toString(); return true;
}
QJsonObject parameterJson(const ControlParameter &parameter) {
    return {{"type",controlParameterTypeName(parameter.type)},{"value",parameter.value}};
}
bool readTarget(const QJsonValue &value, ControlTarget *target) {
    if (!value.isObject()) return false;
    const auto object = value.toObject();
    if(object.contains("operation"))return decodeDeviceOperationTarget(object,target);
    auto keys=QSet<QString>{"targetId","equipmentId","nodeId","pointId","targetBindingId","action","parameterType",
            "minimum","maximum","approvalRequired","configRevision","sourceGeneration","enabled","executionMode"};
    if(object.contains("permissives"))keys.insert("permissives");
    if(object.contains("feedback"))keys.insert("feedback");
    if(object.contains("protocolControl"))keys.insert("protocolControl");
    if (!fields(object,keys)
        || !strings(object,{"targetId","equipmentId","nodeId","pointId","targetBindingId","action","parameterType",
            "minimum","maximum","configRevision","sourceGeneration","executionMode"})
        || !object["enabled"].isBool() || !object["approvalRequired"].isBool()
        || !parseControlAction(object["action"].toString(),&target->action)
        || !parseControlParameterType(object["parameterType"].toString(),&target->parameterType)) return false;
    target->targetId=object["targetId"].toString(); target->equipmentId=object["equipmentId"].toString();
    target->nodeId=object["nodeId"].toString(); target->pointId=object["pointId"].toString();
    target->targetBindingId=object["targetBindingId"].toString(); target->minimum=object["minimum"].toString();
    target->maximum=object["maximum"].toString(); target->approvalRequired=object["approvalRequired"].toBool();
    target->configRevision=object["configRevision"].toString(); target->sourceGeneration=object["sourceGeneration"].toString();
    target->enabled=object["enabled"].toBool(); target->executionMode=object["executionMode"].toString();
    if(object.contains("permissives")){
        if(!object["permissives"].isArray()||object["permissives"].toArray().size()>4)return false;
        for(const auto &value:object["permissives"].toArray()){
            auto p=value.toObject();
            const bool automaticOnly=p.contains("automaticOnly");
            if(automaticOnly && p.take("automaticOnly")!=QJsonValue(true))return false;
            if(!value.isObject()||!fields(p,{"role","pointId","bindingId","sourceGeneration","expectedValue"})
                ||!strings(p,{"role","pointId","bindingId","sourceGeneration"})||!p["expectedValue"].isBool())return false;
            ControlPermissive permit{p["role"].toString(),p["pointId"].toString(),p["bindingId"].toString(),p["sourceGeneration"].toString(),p["expectedValue"].toBool()};
            permit.automaticOnly=automaticOnly;
            target->permissives.append(permit);
        }
    }
    if(object.contains("feedback")){
        const auto f=object["feedback"].toObject();
        if(!object["feedback"].isObject()||!fields(f,{"pointId","bindingId","sourceGeneration","expectedValue","timeoutMillis"})
            ||!strings(f,{"pointId","bindingId","sourceGeneration"})||!f["expectedValue"].isBool()
            ||!f["timeoutMillis"].isDouble()||f["timeoutMillis"].toDouble()!=f["timeoutMillis"].toInt(-1))return false;
        target->feedback=ControlFeedback{f["pointId"].toString(),f["bindingId"].toString(),f["sourceGeneration"].toString(),f["expectedValue"].toBool(),f["timeoutMillis"].toInt()};
    }
    if(object.contains("protocolControl")){
        const auto p=object["protocolControl"].toObject();
        if(!object["protocolControl"].isObject()||!fields(p,{"schemaVersion","kind","channelId","commonAddress","ioa","close","selectBeforeExecute"})
            ||p["schemaVersion"]!=QJsonValue(1)||p["kind"]!=QJsonValue("iec104Single")||!p["channelId"].isString()
            ||!p["close"].isBool()||!p["selectBeforeExecute"].isBool())return false;
        for(const auto key:{"commonAddress","ioa"})if(!p[key].isDouble()||p[key].toDouble()!=p[key].toInt(-1))return false;
        target->protocolControl=ControlProtocol{p["channelId"].toString(),p["commonAddress"].toInt(),p["ioa"].toInt(),p["close"].toBool(),{},p["selectBeforeExecute"].toBool()};
    }
    return validateControlTarget(*target);
}
QJsonObject identityJson(const ControlCommand &command) {
    QJsonObject identity{{"schemaVersion",command.target.operation?2:1},{"projectId",command.projectId},{"commandId",command.commandId},
        {"idempotencyKey",command.idempotencyKey},{"target",controlTargetToJson(command.target)},
        {"parameter",parameterJson(command.parameter)},{"actor",actorJson(command.actor)},
        {"deadline",date(command.deadlineUtc)}};
    if(command.target.operation&&command.target.executionMode=="protocol"&&command.target.protocolControl&&command.target.protocolControl->encoding){
        const auto wire=encodeControlWireValue(*command.target.protocolControl->encoding,*command.target.operation,command.parameter.value);
        identity["wireValue"]=wire?controlWireValueToJson(*wire):QJsonObject{};
    }
    return identity;
}
}

static bool managedHumanFloatShape(const ControlCommand &command){
    const auto &t=command.target;
    return !command.actor.system&&!command.idempotencyKey.startsWith("s.")&&!command.idempotencyKey.startsWith("f.")
        &&!command.commandId.startsWith("s.")&&!command.commandId.startsWith("f.")
        &&t.approvalRequired&&t.executionMode=="protocol"&&t.action==ControlAction::Setpoint
        &&t.operation&&!t.operation->unit.trimmed().isEmpty()&&!t.operation->step.isEmpty()
        &&t.parameterType==ControlParameterType::Decimal&&t.feedback&&t.feedback->parameterRelative
        &&t.feedback->pointId!=t.pointId&&t.feedback->bindingId!=t.targetBindingId
        &&t.feedback->predicate&&t.feedback->predicate->kind=="range"
        &&t.protocolControl&&!t.protocolControl->close&&t.protocolControl->encoding
        &&t.protocolControl->encoding->typeId==50&&t.protocolControl->encoding->valueSource=="parameter";
}
bool isManagedHumanFloatSetpoint(const ControlCommand &command){
    return managedHumanFloatShape(command)&&command.target.protocolControl->selectBeforeExecute;
}
bool isManagedHumanDirect(const ControlCommand &command){
    const auto &t=command.target;
    if(command.projectId=="local-project"||t.nodeId=="local-node"||command.actor.system
        ||command.idempotencyKey.startsWith("s.")||command.idempotencyKey.startsWith("f.")
        ||command.commandId.startsWith("s.")||command.commandId.startsWith("f.")
        ||!t.approvalRequired||t.executionMode!="protocol"||!t.protocolControl||t.protocolControl->selectBeforeExecute
        ||!t.feedback||t.feedback->pointId==t.pointId||t.feedback->bindingId==t.targetBindingId)return false;
    if(t.operation)return managedHumanFloatShape(command);
    return !t.protocolControl->encoding&&t.parameterType==ControlParameterType::None
        &&(t.action==ControlAction::Open||t.action==ControlAction::Close)
        &&t.protocolControl->close==(t.action==ControlAction::Close)&&!t.feedback->parameterRelative;
}
QString controlActionName(ControlAction value) {
    switch(value) { case ControlAction::Open:return "open"; case ControlAction::Close:return "close";
    case ControlAction::Start:return "start"; case ControlAction::Stop:return "stop"; case ControlAction::Setpoint:return "setpoint";
    case ControlAction::Mode:return "mode";case ControlAction::Raise:return "raise";case ControlAction::Lower:return "lower"; }
    return {};
}
QString controlParameterTypeName(ControlParameterType value) {
    switch(value) { case ControlParameterType::None:return "none"; case ControlParameterType::Boolean:return "boolean";
    case ControlParameterType::Int64:return "int64"; case ControlParameterType::Decimal:return "decimal";case ControlParameterType::Enumeration:return "enum"; }
    return {};
}
QString controlStatusName(ControlStatus value) {
    switch(value) { case ControlStatus::AwaitingApproval:return "awaiting_approval"; case ControlStatus::Ready:return "ready";
    case ControlStatus::Dispatching:return "dispatching"; case ControlStatus::Sent:return "sent";
    case ControlStatus::ProtocolCompleted:return "protocol_completed"; case ControlStatus::FeedbackVerified:return "feedback_verified";
    case ControlStatus::Rejected:return "rejected"; case ControlStatus::Expired:return "expired";
    case ControlStatus::Cancelled:return "cancelled"; case ControlStatus::ResultUnknown:return "result_unknown"; }
    return {};
}
bool parseControlAction(QStringView text, ControlAction *out) {
    if (!out) return false;
    for(auto value:{ControlAction::Open,ControlAction::Close,ControlAction::Start,ControlAction::Stop,ControlAction::Setpoint,ControlAction::Mode,ControlAction::Raise,ControlAction::Lower})
        if(text==controlActionName(value)) { *out=value; return true; }
    return false;
}
bool parseControlParameterType(QStringView text, ControlParameterType *out) {
    if (!out) return false;
    for(auto value:{ControlParameterType::None,ControlParameterType::Boolean,ControlParameterType::Int64,ControlParameterType::Decimal,ControlParameterType::Enumeration})
        if(text==controlParameterTypeName(value)) { *out=value; return true; }
    return false;
}
bool parseControlStatus(QStringView text, ControlStatus *out) {
    if (!out) return false;
    for(auto value:{ControlStatus::AwaitingApproval,ControlStatus::Ready,ControlStatus::Dispatching,ControlStatus::Sent,
            ControlStatus::ProtocolCompleted,ControlStatus::FeedbackVerified,ControlStatus::Rejected,
            ControlStatus::Expired,ControlStatus::Cancelled,ControlStatus::ResultUnknown})
        if(text==controlStatusName(value)) { *out=value; return true; }
    return false;
}
bool isControlIdentifier(QStringView text) {
    static const QRegularExpression expression(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}\\z"));
    return expression.match(text.toString()).hasMatch();
}
bool controlStatusTerminal(ControlStatus status) {
    return status==ControlStatus::ProtocolCompleted || status==ControlStatus::FeedbackVerified
        || status==ControlStatus::Rejected || status==ControlStatus::Expired
        || status==ControlStatus::Cancelled || status==ControlStatus::ResultUnknown;
}
bool controlTransitionAllowed(ControlStatus previous, ControlStatus next) {
    if(previous==next) return previous==ControlStatus::Sent;
    if(previous==ControlStatus::AwaitingApproval)
        return next==ControlStatus::Ready || next==ControlStatus::Rejected || next==ControlStatus::Expired || next==ControlStatus::Cancelled;
    if(previous==ControlStatus::Ready)
        return next==ControlStatus::Dispatching || next==ControlStatus::Rejected || next==ControlStatus::Expired || next==ControlStatus::Cancelled;
    if(previous==ControlStatus::Dispatching)
        return next==ControlStatus::Sent || next==ControlStatus::Rejected || next==ControlStatus::ResultUnknown;
    if(previous==ControlStatus::Sent)
        return next==ControlStatus::ProtocolCompleted || next==ControlStatus::Rejected || next==ControlStatus::ResultUnknown;
    // A separate future readback verifier may permit ProtocolCompleted -> FeedbackVerified.
    // No generic receipt or repository transition enables that path in v1.
    return false;
}
bool validateControlTarget(const ControlTarget &target, QString *error) {
    if(target.operation)return validateDeviceOperationTarget(target,error);
    if(target.action==ControlAction::Mode||target.action==ControlAction::Raise||target.action==ControlAction::Lower||target.parameterType==ControlParameterType::Enumeration
        ||(target.protocolControl&&target.protocolControl->encoding)||(target.feedback&&(target.feedback->predicate||target.feedback->parameterRelative)))return fail("旧目标不能使用新版设备操作字段",error);
    if(target.protocolControl){const auto &p=*target.protocolControl;
        if(target.executionMode!="protocol"||target.equipmentId.isEmpty()||target.action==ControlAction::Setpoint
            ||target.parameterType!=ControlParameterType::None||!isControlIdentifier(p.channelId)
            ||p.commonAddress<1||p.commonAddress>65535||p.ioa<0||p.ioa>16777215)
            return fail("IEC104命令通道、地址或离散动作无效",error);
    }
    if(target.feedback){const auto &f=*target.feedback;bool ok=false;const auto g=f.sourceGeneration.toULongLong(&ok);
        if(target.equipmentId.isEmpty()||!isControlIdentifier(f.pointId)||!isControlIdentifier(f.bindingId)
            ||f.pointId==target.pointId||f.bindingId==target.targetBindingId||!ok||!g||QString::number(g)!=f.sourceGeneration
            ||f.timeoutMillis<100||f.timeoutMillis>30000)return fail("独立反馈点、来源代次或时限无效",error);
    }
    if(target.permissives.size()>4||(!target.permissives.isEmpty()&&target.equipmentId.isEmpty()))return fail("控制许可条件必须关联设备且最多4项",error);
    QSet<QString> roles,points;
    for(const auto &p:target.permissives){
        if(p.predicate||!p.nodeId.isEmpty()||p.maximumAgeMillis)return fail("旧许可条件不能使用新版字段",error);
        if(p.automaticOnly&&p.role!="permit")return fail("只有其他许可可以限定为自动场景使用",error);
        bool ok=false;const auto generation=p.sourceGeneration.toULongLong(&ok);
        if(!QStringList{"remote","maintenance","fault","permit"}.contains(p.role)||roles.contains(p.role)||points.contains(p.pointId)
            ||!isControlIdentifier(p.pointId)||!isControlIdentifier(p.bindingId)||!ok||!generation||QString::number(generation)!=p.sourceGeneration)
            return fail("控制许可条件身份、角色或来源代次无效",error);
        roles.insert(p.role);points.insert(p.pointId);
    }
    for(const auto &id:{target.targetId,target.pointId,target.targetBindingId,target.configRevision})
        if(!isControlIdentifier(id)) return fail("控制目标缺少稳定身份或版本",error);
    if((target.nodeId.isEmpty()&&target.enabled)||(!target.nodeId.isEmpty()&&!isControlIdentifier(target.nodeId)))
        return fail("启用目标必须绑定执行节点",error);
    bool generationOk=false;const auto generation=target.sourceGeneration.toULongLong(&generationOk);
    if(!generationOk||!generation||QString::number(generation)!=target.sourceGeneration)
        return fail("来源代次必须为正十进制整数",error);
    if(!target.equipmentId.isEmpty()&&!isControlIdentifier(target.equipmentId)) return fail("设备标识无效",error);
    if(target.executionMode!="simulation"&&target.executionMode!="protocol") return fail("控制执行模式无效",error);
    if(controlActionName(target.action).isEmpty()||controlParameterTypeName(target.parameterType).isEmpty()) return fail("控制类型无效",error);
    if(target.action!=ControlAction::Setpoint && target.parameterType!=ControlParameterType::None) return fail("离散动作不接受参数",error);
    if(target.action==ControlAction::Setpoint && target.parameterType==ControlParameterType::None) return fail("设定值必须声明类型",error);
    if(target.parameterType==ControlParameterType::None||target.parameterType==ControlParameterType::Boolean) {
        if(!target.minimum.isEmpty()||!target.maximum.isEmpty()) return fail("非数值参数不能声明数值范围",error);
    } else if(target.parameterType==ControlParameterType::Int64) {
        qint64 minimum=0,maximum=0;
        if(!integer(target.minimum,&minimum)||!integer(target.maximum,&maximum)||minimum>maximum) return fail("整数范围无效",error);
    } else {
        ExactDecimal minimum,maximum;
        if(!decimal(target.minimum,&minimum)||!decimal(target.maximum,&maximum)||compare(minimum,maximum)>0) return fail("数值范围无效",error);
    }
    return true;
}
bool validateControlParameter(const ControlParameter &parameter,const ControlTarget &target,QString *error) {
    if(parameter.type!=target.parameterType||parameter.value.size()>64) return fail("控制参数类型不匹配",error);
    if(target.operation){
        if(parameter.type==ControlParameterType::Enumeration){
            if(!std::any_of(target.operation->choices.cbegin(),target.operation->choices.cend(),[&](const auto &c){return c.code==parameter.value;}))return fail("模式未配置",error);
        }else if(!target.operation->step.isEmpty()&&!controlOperationStepMatches(*target.operation,parameter.value,target.minimum))return fail("参数不符合已发布步长",error);
        if(target.protocolControl&&target.protocolControl->encoding&&!encodeControlWireValue(*target.protocolControl->encoding,*target.operation,parameter.value,error))return false;
        if(parameter.type==ControlParameterType::Enumeration)return true;
    }
    if(parameter.type==ControlParameterType::None) return parameter.value.isEmpty()||fail("无参数动作的值必须为空",error);
    if(parameter.type==ControlParameterType::Boolean) return parameter.value=="true"||parameter.value=="false"||fail("布尔值无效",error);
    if(parameter.type==ControlParameterType::Int64) {
        qint64 value=0,minimum=0,maximum=0;
        return (integer(parameter.value,&value)&&integer(target.minimum,&minimum)&&integer(target.maximum,&maximum)
                &&value>=minimum&&value<=maximum)||fail("整数参数超出范围或格式无效",error);
    }
    ExactDecimal value,minimum,maximum;
    return (decimal(parameter.value,&value)&&decimal(target.minimum,&minimum)&&decimal(target.maximum,&maximum)
            &&compare(value,minimum)>=0&&compare(value,maximum)<=0)||fail("数值参数超出范围或格式无效",error);
}
bool compareControlDecimals(QStringView left,QStringView right,int *comparison) {
    ExactDecimal a,b;if(!comparison||!decimal(left,&a)||!decimal(right,&b))return false;*comparison=compare(a,b);return true;
}
bool validateLocalForwardControlCapacity(const ControlTargetSet &set) {
    if(set.projectId!=u"local-project"||!set.scenes.isEmpty()||set.targets.size()>MaximumForwardControlActions)return false;
    QSet<QString> addresses, equipment;
    for(const auto &target:set.targets){
        if(target.nodeId!=u"local-node"||target.executionMode!=u"protocol"||!target.protocolControl)return false;
        const auto &p=*target.protocolControl;
        addresses.insert(p.channelId+"/"+QString::number(p.commonAddress)+"/"+QString::number(p.ioa)
            +(target.action==ControlAction::Setpoint?"/50":"/45"));
        if(!target.equipmentId.isEmpty())equipment.insert(target.equipmentId);
        if(addresses.size()>MaximumForwardControlPoints||equipment.size()>MaximumForwardControlPoints)return false;
    }
    return true;
}
bool validateControlTargetSet(const ControlTargetSet &set,QString *error) {
    if((set.schemaVersion!=1&&set.schemaVersion!=2)||!isControlIdentifier(set.projectId)||!isControlIdentifier(set.revisionId)||set.targets.size()>(set.schemaVersion==2?MaximumDeviceOperationTargets:MaximumControlTargets))
        return fail("控制目标集合无效或超出容量",error);
    QSet<QString> ids,equipment;
    QHash<QString,const ControlTarget*> targets;
    for(const auto &target:set.targets) {
        if(!validateControlTarget(target,error)||target.configRevision!=set.revisionId||ids.contains(target.targetId)||(set.schemaVersion==1&&target.operation))
            return fail("控制目标重复或修订不匹配",error);
        ids.insert(target.targetId);
        if(!target.equipmentId.isEmpty())equipment.insert(target.equipmentId);targets.insert(target.targetId,&target);
    }
    if(set.schemaVersion==2&&equipment.size()>MaximumDeviceOperationEquipment&&!validateLocalForwardControlCapacity(set))return fail("可控设备数超过1000",error);
    if(set.scenes.size()>(set.schemaVersion==2?MaximumDeviceOperationScenes:16))return fail("场景数超限",error);
    QSet<QString> sceneIds;
    for(const auto &scene:set.scenes){
        if(controlSceneCommandId(scene.sceneId,QString(32,'a'),0).isEmpty()||sceneIds.contains(scene.sceneId)
            ||scene.name.trimmed()!=scene.name||scene.name.isEmpty()||scene.name.size()>80
            ||scene.steps.isEmpty()||scene.steps.size()>(set.schemaVersion==2?MaximumDeviceOperationSteps:8)
            ||scene.durationSeconds<1||scene.durationSeconds>900||(set.schemaVersion==1&&scene.durationSeconds!=300))return fail("场景身份、名称、时限或步骤数无效",error);
        for(const auto c:scene.name)if(c.unicode()<32)return fail("场景名称包含控制字符",error);
        if(scene.trigger){const auto &t=*scene.trigger;
            if(!QStringList{"pointBoolean","pointHigh","pointLow","alarmActivated"}.contains(t.kind)||!isControlIdentifier(t.systemId)||(scene.enabled||!t.nodeId.isEmpty())&&!isControlIdentifier(t.nodeId)||!isControlIdentifier(t.pointId)||!isControlIdentifier(t.bindingId))return fail("自动场景触发身份无效",error);
            int compared=0;
            if(t.kind=="alarmActivated"?(!isControlIdentifier(t.ruleId)||!t.value.isEmpty()):(!t.ruleId.isEmpty()||(t.kind=="pointBoolean"?(t.value!="true"&&t.value!="false"):!compareControlDecimals(t.value,t.value,&compared))))return fail("自动场景触发条件无效",error);
        }
        sceneIds.insert(scene.sceneId);QSet<QString> bindings;
        for(const auto &step:scene.steps){
            const auto target=targets.value(step.targetId,nullptr);
            if(!target||!validateControlParameter(step.parameter,*target)
                ||(scene.enabled&&(!target->enabled||target->equipmentId.isEmpty()||(scene.trigger&&target->approvalRequired))))return fail("场景必须引用允许的设备目标及参数",error);
            const auto key=target->nodeId+"/"+target->targetBindingId;
            if(set.schemaVersion==1&&bindings.contains(key))return fail("同场景不能重复操作同一来源绑定",error);
            bindings.insert(key);
        }
    }
    return true;
}
bool supportedProtocolControlScene(const ControlTargetSet &set,const ControlScene &scene){
    if(scene.steps.isEmpty()||scene.steps.size()>2)return false;
    QString node;
    for(const auto &step:scene.steps){
        const auto target=std::find_if(set.targets.cbegin(),set.targets.cend(),[&](const auto &t){return t.targetId==step.targetId;});
        if(target==set.targets.cend()||target->executionMode!="protocol"||!target->protocolControl||!target->feedback
            ||target->action==ControlAction::Setpoint||target->parameterType!=ControlParameterType::None
            ||(scene.trigger&&target->approvalRequired))return false;
        if(node.isEmpty())node=target->nodeId;
        else if(node!=target->nodeId)return false;
    }
    return !node.isEmpty()&&(!scene.trigger||scene.trigger->nodeId==node);
}
QString controlSceneCommandId(QStringView sceneId,QStringView runId,int stepIndex,int schemaVersion){
    static const QRegularExpression scenePattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9_-]{0,23}\\z"));
    static const QRegularExpression runPattern(QStringLiteral("\\A[a-f0-9]{32}\\z"));
    if((schemaVersion!=1&&schemaVersion!=2)||!scenePattern.match(sceneId.toString()).hasMatch()||!runPattern.match(runId.toString()).hasMatch()||stepIndex<0||stepIndex>=(schemaVersion==2?16:8))return {};
    return QStringLiteral("s.%1.%2.%3").arg(sceneId.toString(),runId.toString()).arg(stepIndex);
}
QJsonObject controlTargetToJson(const ControlTarget &target) {
    if(target.operation)return deviceOperationTargetToJson(target);
    QJsonObject result{{"targetId",target.targetId},{"equipmentId",target.equipmentId},{"nodeId",target.nodeId},
        {"pointId",target.pointId},{"targetBindingId",target.targetBindingId},{"action",controlActionName(target.action)},
        {"parameterType",controlParameterTypeName(target.parameterType)},{"minimum",target.minimum},{"maximum",target.maximum},
        {"approvalRequired",target.approvalRequired},{"configRevision",target.configRevision},
        {"sourceGeneration",target.sourceGeneration},{"enabled",target.enabled},{"executionMode",target.executionMode}};
    if(target.protocolControl){const auto &p=*target.protocolControl;
        result["protocolControl"]=QJsonObject{{"schemaVersion",1},{"kind","iec104Single"},{"channelId",p.channelId},
            {"commonAddress",p.commonAddress},{"ioa",p.ioa},{"close",p.close},{"selectBeforeExecute",p.selectBeforeExecute}};
    }
    if(!target.permissives.isEmpty()){QJsonArray values;
        for(const auto &p:target.permissives){
            QJsonObject permit{{"role",p.role},{"pointId",p.pointId},{"bindingId",p.bindingId},{"sourceGeneration",p.sourceGeneration},{"expectedValue",p.expectedValue}};
            if(p.automaticOnly)permit.insert("automaticOnly",true);
            values.append(permit);
        }
        result["permissives"]=values;
    }
    if(target.feedback){const auto &f=*target.feedback;result["feedback"]=QJsonObject{{"pointId",f.pointId},{"bindingId",f.bindingId},{"sourceGeneration",f.sourceGeneration},{"expectedValue",f.expectedValue},{"timeoutMillis",f.timeoutMillis}};}
    return result;
}
QJsonObject controlTargetSetToJson(const ControlTargetSet &set) {
    QJsonArray targets; for(const auto &target:set.targets) targets.append(controlTargetToJson(target));
    QJsonObject result{{"schemaVersion",set.schemaVersion},{"projectId",set.projectId},{"revisionId",set.revisionId},
        {"rowVersion",QString::number(set.rowVersion)},{"revisionRowVersion",QString::number(set.revisionRowVersion)}, {"targets",targets}};
    if(!set.scenes.isEmpty()){QJsonArray scenes;for(const auto &scene:set.scenes){QJsonArray steps;
        for(const auto &step:scene.steps)steps.append(QJsonObject{{"targetId",step.targetId},{"parameter",parameterJson(step.parameter)}});
        QJsonObject entry{{"sceneId",scene.sceneId},{"name",scene.name},{"enabled",scene.enabled},{"steps",steps}};
        if(set.schemaVersion==2)entry["durationSeconds"]=scene.durationSeconds;
        if(scene.trigger){const auto&t=*scene.trigger;entry["trigger"]=QJsonObject{{"kind",t.kind},{"systemId",t.systemId},{"nodeId",t.nodeId},{"pointId",t.pointId},{"bindingId",t.bindingId},{"ruleId",t.ruleId},{"value",t.value}};}scenes.append(entry);
    }result["scenes"]=scenes;}return result;
}
QByteArray encodeControlTargetSet(const ControlTargetSet &set) {
    if(!validateControlTargetSet(set))return {};
    auto bytes=QJsonDocument(controlTargetSetToJson(set)).toJson(QJsonDocument::Compact);
    return bytes.size()<=(set.schemaVersion==2?MaximumDeviceOperationBytes:MaximumControlTargetSetBytes)?bytes:QByteArray{};
}
bool decodeControlTargetSet(QByteArrayView payload,ControlTargetSet *out,QString *error) {
    if(!out||payload.size()>MaximumDeviceOperationBytes)return fail("控制目标载荷超限",error);
    QJsonParseError parse;const auto document=QJsonDocument::fromJson(payload.toByteArray(),&parse);
    if(parse.error!=QJsonParseError::NoError||!document.isObject())return fail("控制目标JSON无效",error);
    const auto object=document.object(); ControlTargetSet set;
    set.schemaVersion=object["schemaVersion"].toInt(-1);
    if((set.schemaVersion!=1&&set.schemaVersion!=2)||(set.schemaVersion==1&&payload.size()>MaximumControlTargetSetBytes))return fail("目标集版本或字节预算无效",error);
    auto required=QSet<QString>{"schemaVersion","projectId","revisionId","rowVersion","revisionRowVersion","targets"};
    if(object.contains("scenes"))required.insert("scenes");
    if(!fields(object,required)
        ||object["schemaVersion"]!=QJsonValue(set.schemaVersion)||!strings(object,{"projectId","revisionId"})
        ||!version(object["rowVersion"],&set.rowVersion)||!version(object["revisionRowVersion"],&set.revisionRowVersion)
        ||!object["targets"].isArray()||object["targets"].toArray().size()>(set.schemaVersion==2?MaximumDeviceOperationTargets:MaximumControlTargets))
        return fail("控制目标字段集合无效",error);
    set.projectId=object["projectId"].toString();set.revisionId=object["revisionId"].toString();
    for(const auto &value:object["targets"].toArray()) { ControlTarget target;if(!readTarget(value,&target))return fail("控制目标无效",error);set.targets.append(target); }
    if(object.contains("scenes")){
        if(!object["scenes"].isArray()||object["scenes"].toArray().size()>(set.schemaVersion==2?MaximumDeviceOperationScenes:16))return fail("场景集合无效",error);
        for(const auto &value:object["scenes"].toArray()){
            const auto o=value.toObject();ControlScene scene;
            QSet<QString> sceneKeys{"sceneId","name","enabled","steps"};
            if(set.schemaVersion==2){sceneKeys.insert("durationSeconds");if(!o["durationSeconds"].isDouble()||o["durationSeconds"].toDouble()!=o["durationSeconds"].toInt(-1))return fail("场景时限无效",error);scene.durationSeconds=o["durationSeconds"].toInt();}
            if(o.contains("trigger")){
                sceneKeys.insert("trigger");const auto t=o["trigger"].toObject();
                if(!o["trigger"].isObject()||!fields(t,{"kind","systemId","nodeId","pointId","bindingId","ruleId","value"})||!strings(t,{"kind","systemId","nodeId","pointId","bindingId","ruleId","value"}))return fail("自动条件格式无效",error);
                scene.trigger=ControlSceneTrigger{t["kind"].toString(),t["systemId"].toString(),t["nodeId"].toString(),t["pointId"].toString(),t["bindingId"].toString(),t["ruleId"].toString(),t["value"].toString()};
            }
            if(!value.isObject()||!fields(o,sceneKeys)||!strings(o,{"sceneId","name"})||!o["enabled"].isBool()||!o["steps"].isArray())return fail("场景字段无效",error);
            scene.sceneId=o["sceneId"].toString();scene.name=o["name"].toString();scene.enabled=o["enabled"].toBool();
            for(const auto &entry:o["steps"].toArray()){
                const auto step=entry.toObject(),parameter=step["parameter"].toObject();ControlSceneStep parsed;
                if(!entry.isObject()||!fields(step,{"targetId","parameter"})||!strings(step,{"targetId"})||!fields(parameter,{"type","value"})||!strings(parameter,{"type","value"})||!parseControlParameterType(parameter["type"].toString(),&parsed.parameter.type))return fail("场景步骤无效",error);
                parsed.targetId=step["targetId"].toString();parsed.parameter.value=parameter["value"].toString();scene.steps.append(parsed);
            }set.scenes.append(scene);
        }
    }
    if(!validateControlTargetSet(set,error))return false;*out=std::move(set);return true;
}
QByteArray controlCommandDigest(const ControlCommand &command) {
    return QCryptographicHash::hash(QJsonDocument(identityJson(command)).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex();
}
bool sameControlCommandIdentity(const ControlCommand &previous,const ControlCommand &next) {
    return previous.requestSha256==next.requestSha256&&previous.requestSha256==controlCommandDigest(next)
        &&controlCommandDigest(previous)==controlCommandDigest(next)&&previous.createdAtUtc==next.createdAtUtc;
}
bool controlEvidenceTransitionAllowed(const ControlCommand &old,const ControlCommand &next){
    if(!old.feedbackEvidence)return old.status!=next.status&&(!next.feedbackEvidence||(old.status==ControlStatus::Ready&&next.status==ControlStatus::Dispatching));
    if(!next.feedbackEvidence)return false;
    const auto &a=*old.feedbackEvidence,&b=*next.feedbackEvidence;
    if(a.armedAtUtc!=b.armedAtUtc||a.deadlineUtc!=b.deadlineUtc||a.streamId!=b.streamId
        ||a.baselineReceived.seconds!=b.baselineReceived.seconds||a.baselineReceived.nanos!=b.baselineReceived.nanos)return false;
    if(a.protocolCompletedAtUtc!=b.protocolCompletedAtUtc&&!(old.status==ControlStatus::Sent&&next.status==ControlStatus::Sent&&!a.protocolCompletedAtUtc.isValid()&&b.protocolCompletedAtUtc.isValid()&&next.reasonCode=="CONTROL_FEEDBACK_PENDING"))return false;
    if(old.status==next.status)return old.status==ControlStatus::Sent&&!a.protocolCompletedAtUtc.isValid()&&b.protocolCompletedAtUtc.isValid()&&a.sample==b.sample;
    return a.sample==b.sample||(old.status==ControlStatus::Sent&&next.status==ControlStatus::ProtocolCompleted&&a.sample.isEmpty()&&!b.sample.isEmpty());
}
bool validateControlCommand(const ControlCommand &command,QString *error) {
    if(!isControlIdentifier(command.projectId)||!isControlIdentifier(command.commandId)||!isControlIdentifier(command.idempotencyKey)
        ||!validateControlTarget(command.target,error)||!validateControlParameter(command.parameter,command.target,error)
        ||!actorValid(command.actor)||!actorValid(command.approver,true)||!command.rowVersion
        ||controlStatusName(command.status).isEmpty()||!utc(command.createdAtUtc)||!utc(command.updatedAtUtc)||!utc(command.deadlineUtc)
        ||command.updatedAtUtc<command.createdAtUtc||command.deadlineUtc<=command.createdAtUtc
        ||command.deadlineUtc>command.createdAtUtc.addSecs(MaximumControlDeadlineSeconds)
        ||(!command.reasonCode.isEmpty()&&!isControlIdentifier(command.reasonCode)))return fail("控制命令字段无效",error);
    if(command.requestSha256.size()!=64||command.requestSha256!=controlCommandDigest(command)) return fail("命令绑定摘要不匹配",error);
    const bool approved=!command.approver.actorId.isEmpty();
    if(approved && (!utc(command.approvedAtUtc)||command.approver.actorId==command.actor.actorId
        ||command.approvedAtUtc<command.createdAtUtc||command.approvedAtUtc>=command.deadlineUtc)) return fail("审批绑定无效",error);
    if(!approved&&command.approvedAtUtc.isValid())return fail("审批时间缺少审批主体",error);
    if(command.status==ControlStatus::AwaitingApproval&&(!command.target.approvalRequired||approved))return fail("待审批状态无效",error);
    if(command.target.approvalRequired&&(command.status==ControlStatus::Ready||command.status==ControlStatus::Dispatching
        ||command.status==ControlStatus::Sent||command.status==ControlStatus::ProtocolCompleted||command.status==ControlStatus::FeedbackVerified)
        &&!approved)return fail("执行命令缺少审批",error);
    if((command.status==ControlStatus::Dispatching||command.status==ControlStatus::Sent||command.status==ControlStatus::ProtocolCompleted
        ||command.status==ControlStatus::FeedbackVerified||command.status==ControlStatus::ResultUnknown)&&!command.executionGeneration)
        return fail("派发命令缺少执行代次",error);
    const bool feedbackMatched=command.reasonCode=="CONTROL_SIMULATION_FEEDBACK_MATCHED"
        ||command.reasonCode=="CONTROL_PROTOCOL_FEEDBACK_MATCHED";
    if(feedbackMatched&&(command.status!=ControlStatus::ProtocolCompleted||!command.target.feedback||!command.feedbackEvidence))
        return fail("反馈匹配原因缺少完成状态或证据",error);
    if(command.reasonCode=="CONTROL_FEEDBACK_PENDING"&&(command.status!=ControlStatus::Sent||!command.feedbackEvidence
        ||!command.feedbackEvidence->protocolCompletedAtUtc.isValid()))return fail("反馈等待缺少协议完成证据",error);
    if(command.feedbackEvidence){const auto &e=*command.feedbackEvidence;
        if(!command.target.feedback||!utc(e.armedAtUtc)||!utc(e.deadlineUtc)||e.armedAtUtc<command.createdAtUtc||e.deadlineUtc>command.deadlineUtc
            ||e.deadlineUtc<=e.armedAtUtc||e.deadlineUtc>e.armedAtUtc.addMSecs(command.target.feedback->timeoutMillis)
            ||e.streamId.isEmpty()||e.streamId.size()>128||e.baselineReceived.nanos>=1000000000
            ||(e.protocolCompletedAtUtc.isValid()&&(!utc(e.protocolCompletedAtUtc)||e.protocolCompletedAtUtc<e.armedAtUtc)))return fail("反馈证据基线无效",error);
        if(command.status==ControlStatus::ProtocolCompleted){
            const auto &sample=e.sample;
            bool receivedOk=false;const auto seconds=sample["receivedSeconds"].toString().toLongLong(&receivedOk);quint64 sequence=0;
            const auto nanos=sample["receivedNanos"].toInt(-1);const auto quality=sample["quality"].toObject();auto qualityKeys=QSet<QString>{"validity","freshness","test","substituted"};if(quality.contains("raw"))qualityKeys.insert("raw");
            bool valueMatches=false;
            if(command.target.operation){
                realtime::TypedValue observed;const auto &feedback=*command.target.feedback;
                valueMatches=feedback.predicate&&sample["value"].isObject()
                    &&decodeControlObservationValue(sample["value"].toObject(),&observed)
                    &&controlObservationSupportsPredicate(*feedback.predicate,observed)
                    &&controlPredicateMatches(*feedback.predicate,observed,feedback.parameterRelative?QStringView(command.parameter.value):QStringView{});
            }else valueMatches=sample["value"].isBool()&&sample["value"].toBool()==command.target.feedback->expectedValue;
            if(!e.protocolCompletedAtUtc.isValid()||e.protocolCompletedAtUtc>command.updatedAtUtc||!fields(sample,{"sequence","value","receivedSeconds","receivedNanos","sourceTime","quality"})
                ||!version(sample["sequence"],&sequence)||!valueMatches
                ||!receivedOk||QString::number(seconds)!=sample["receivedSeconds"].toString()||!sample["receivedNanos"].isDouble()||sample["receivedNanos"].toDouble()!=nanos||nanos<0||nanos>=1000000000
                ||seconds<e.armedAtUtc.toSecsSinceEpoch()||seconds>command.updatedAtUtc.toSecsSinceEpoch()
                ||seconds*1000+nanos/1000000<=e.armedAtUtc.toMSecsSinceEpoch()||seconds*1000+nanos/1000000>=e.deadlineUtc.toMSecsSinceEpoch()
                ||seconds*1000+nanos/1000000>command.updatedAtUtc.toMSecsSinceEpoch()
                ||seconds<e.baselineReceived.seconds||(seconds==e.baselineReceived.seconds&&quint32(nanos)<=e.baselineReceived.nanos)
                ||!fields(quality,qualityKeys)||quality["validity"]!=QJsonValue("good")||quality["freshness"]!=QJsonValue("fresh")||quality["test"]!=QJsonValue(false)||quality["substituted"]!=QJsonValue(false)
                ||command.reasonCode!=(command.target.executionMode=="protocol"?QStringLiteral("CONTROL_PROTOCOL_FEEDBACK_MATCHED"):QStringLiteral("CONTROL_SIMULATION_FEEDBACK_MATCHED")))return fail("反馈完成缺少独立观测",error);
            if(quality.contains("raw")){const auto raw=quality["raw"].toObject();quint64 bits=0;
                if(!fields(raw,{"protocol","bits"})||!raw["protocol"].isString()||raw["protocol"].toString().size()>64||!version(raw["bits"],&bits))return fail("反馈原始质量无效",error);}
            if(!sample["sourceTime"].isNull()){const auto time=sample["sourceTime"].toObject();bool ok=false;const auto sec=time["seconds"].toString().toLongLong(&ok);const auto ns=time["nanos"].toInt(-1),precision=time["precision"].toInt(-1);
                if(!fields(time,{"seconds","nanos","precision","trusted"})||!ok||QString::number(sec)!=time["seconds"].toString()||!time["trusted"].isBool()
                    ||!time["nanos"].isDouble()||time["nanos"].toDouble()!=ns||ns<0||ns>=1000000000||!time["precision"].isDouble()||time["precision"].toDouble()!=precision||precision<0||precision>4)return fail("反馈源时间无效",error);}

        } else if(!e.sample.isEmpty())return fail("非完成命令不可声明反馈匹配",error);
    } else if(command.target.feedback&&(command.status==ControlStatus::Dispatching||command.status==ControlStatus::Sent||command.status==ControlStatus::ProtocolCompleted))return fail("派发命令缺少反馈基线",error);
    if((command.target.executionMode=="simulation"||command.target.feedback)&&command.status==ControlStatus::FeedbackVerified)
        return fail("本执行路径不能声明反馈验证",error);
    return true;
}
QJsonObject controlCommandToJson(const ControlCommand &command) {
    auto object=identityJson(command);object.insert("approver",actorJson(command.approver));
    if(command.feedbackEvidence){const auto&e=*command.feedbackEvidence;object["feedbackEvidence"]=QJsonObject{{"armedAt",date(e.armedAtUtc)},{"protocolCompletedAt",date(e.protocolCompletedAtUtc)},{"deadline",date(e.deadlineUtc)},{"streamId",e.streamId},{"baselineSeconds",QString::number(e.baselineReceived.seconds)},{"baselineNanos",int(e.baselineReceived.nanos)},{"sample",e.sample}};}

    object.insert("requestSha256",QString::fromLatin1(command.requestSha256));
    object.insert("createdAt",date(command.createdAtUtc));object.insert("updatedAt",date(command.updatedAtUtc));object.insert("approvedAt",date(command.approvedAtUtc));
    object.insert("executionGeneration",QString::number(command.executionGeneration));object.insert("rowVersion",QString::number(command.rowVersion));
    object.insert("status",controlStatusName(command.status));object.insert("reasonCode",command.reasonCode);object.insert("archived",command.archived);return object;
}
QByteArray encodeControlCommand(const ControlCommand &command) {
    if(!validateControlCommand(command))return {};
    const auto bytes=QJsonDocument(controlCommandToJson(command)).toJson(QJsonDocument::Compact);
    return bytes.size()<=MaximumControlCommandBytes?bytes:QByteArray{};
}
bool decodeControlCommand(QByteArrayView payload,ControlCommand *out,QString *error) {
    if(!out||payload.size()>MaximumControlCommandBytes)return fail("命令载荷超限",error);
    QJsonParseError parse;const auto document=QJsonDocument::fromJson(payload.toByteArray(),&parse);
    if(parse.error!=QJsonParseError::NoError||!document.isObject())return fail("命令JSON无效",error);
    const auto object=document.object();ControlCommand command;
    auto keys=QSet<QString>{"schemaVersion","projectId","commandId","idempotencyKey","target","parameter","actor","approver",
            "deadline","requestSha256","createdAt","updatedAt","approvedAt","executionGeneration","rowVersion","status","reasonCode","archived"};
    if(object.contains("feedbackEvidence"))keys.insert("feedbackEvidence");
    if(object.contains("wireValue"))keys.insert("wireValue");
    if(!fields(object,keys)
        ||(object["schemaVersion"]!=QJsonValue(1)&&object["schemaVersion"]!=QJsonValue(2))||!strings(object,{"projectId","commandId","idempotencyKey","deadline","requestSha256","createdAt","updatedAt","approvedAt","status","reasonCode"})
        ||!readTarget(object["target"],&command.target)||!readActor(object["actor"],&command.actor)||!readActor(object["approver"],&command.approver)
        ||!version(object["executionGeneration"],&command.executionGeneration)||!version(object["rowVersion"],&command.rowVersion)
        ||!parseControlStatus(object["status"].toString(),&command.status)||!object["archived"].isBool()||!object["parameter"].isObject())
        return fail("命令字段集合无效",error);
    const auto parameter=object["parameter"].toObject();
    if(object["schemaVersion"]!=QJsonValue(command.target.operation?2:1))return fail("命令与目标版本不匹配",error);
    if(!fields(parameter,{"type","value"})||!strings(parameter,{"type","value"})||!parseControlParameterType(parameter["type"].toString(),&command.parameter.type))
        return fail("类型化命令参数无效",error);
    command.parameter.value=parameter["value"].toString();command.projectId=object["projectId"].toString();command.commandId=object["commandId"].toString();
    if(command.target.operation&&command.target.executionMode=="protocol"){
        if(!object["wireValue"].isObject()||!command.target.protocolControl||!command.target.protocolControl->encoding
            ||!controlWireValueMatches(object["wireValue"].toObject(),*command.target.protocolControl->encoding,*command.target.operation,command.parameter.value))return fail("命令编码与目标或参数不匹配",error);
    }else if(object.contains("wireValue"))return fail("旧命令或非协议命令不能声明类型化编码",error);
    command.idempotencyKey=object["idempotencyKey"].toString();command.deadlineUtc=QDateTime::fromString(object["deadline"].toString(),Qt::ISODateWithMs);
    command.createdAtUtc=QDateTime::fromString(object["createdAt"].toString(),Qt::ISODateWithMs);command.updatedAtUtc=QDateTime::fromString(object["updatedAt"].toString(),Qt::ISODateWithMs);
    if(!object["approvedAt"].toString().isEmpty())command.approvedAtUtc=QDateTime::fromString(object["approvedAt"].toString(),Qt::ISODateWithMs);
    command.requestSha256=object["requestSha256"].toString().toLatin1();command.reasonCode=object["reasonCode"].toString();command.archived=object["archived"].toBool();
    if(object.contains("feedbackEvidence")){
        const auto f=object["feedbackEvidence"].toObject();ControlFeedbackEvidence e;bool ok=false;
        if(!object["feedbackEvidence"].isObject()||!fields(f,{"armedAt","protocolCompletedAt","deadline","streamId","baselineSeconds","baselineNanos","sample"})
            ||!strings(f,{"armedAt","protocolCompletedAt","deadline","streamId","baselineSeconds"})||!f["sample"].isObject()
            ||!f["baselineNanos"].isDouble()||f["baselineNanos"].toDouble()!=f["baselineNanos"].toInt(-1)||f["baselineNanos"].toInt(-1)<0)return false;
        e.armedAtUtc=QDateTime::fromString(f["armedAt"].toString(),Qt::ISODateWithMs);e.deadlineUtc=QDateTime::fromString(f["deadline"].toString(),Qt::ISODateWithMs);
        if(!f["protocolCompletedAt"].toString().isEmpty()){e.protocolCompletedAtUtc=QDateTime::fromString(f["protocolCompletedAt"].toString(),Qt::ISODateWithMs);if(!e.protocolCompletedAtUtc.isValid())return false;}
        e.streamId=f["streamId"].toString();e.baselineReceived.seconds=f["baselineSeconds"].toString().toLongLong(&ok);
        if(!ok||QString::number(e.baselineReceived.seconds)!=f["baselineSeconds"].toString())return false;
        e.baselineReceived.nanos=f["baselineNanos"].toInt();e.sample=f["sample"].toObject();command.feedbackEvidence=e;
    }
    if(!validateControlCommand(command,error))return false;*out=std::move(command);return true;
}
bool decodeControlTarget(const QJsonObject &j,ControlTarget *out,QString *error){
    ControlTarget target;if(!out||!readTarget(j,&target))return fail("控制目标无效",error);*out=std::move(target);return true;
}
} // namespace powercommscada::control
