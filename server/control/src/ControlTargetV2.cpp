#include "powercommscada/control/Control.h"
#include <QJsonArray>
#include <QSet>

namespace powercommscada::control {
namespace {
bool fields(const QJsonObject&o,std::initializer_list<const char*>keys){if(o.size()!=qsizetype(keys.size()))return false;for(const auto k:keys)if(!o.contains(k))return false;return true;}
bool strings(const QJsonObject&o,std::initializer_list<const char*>keys){for(const auto k:keys)if(!o[k].isString())return false;return true;}
bool integer(const QJsonValue&v,int*o){if(!v.isDouble()||v.toDouble()!=v.toInt(-1))return false;*o=v.toInt();return true;}
bool generation(const QString&s){bool ok=false;const auto n=s.toULongLong(&ok);return ok&&n&&QString::number(n)==s;}
ControlTarget legacyBase(ControlTarget t){
    t.operation.reset();t.protocolControl.reset();t.permissives.clear();t.feedback.reset();
    if(t.action==ControlAction::Mode){t.action=ControlAction::Setpoint;t.parameterType=ControlParameterType::Boolean;t.minimum.clear();t.maximum.clear();}
    if(t.action==ControlAction::Raise||t.action==ControlAction::Lower)t.action=ControlAction::Start;
    return t;
}
ControlTarget validationBase(const ControlTarget &target){
    auto base=legacyBase(target);
    if(!base.enabled){
        if(base.pointId.isEmpty())base.pointId="draft-unbound";
        if(base.targetBindingId.isEmpty())base.targetBindingId="draft-unbound";
        if(base.sourceGeneration.isEmpty())base.sourceGeneration="1";
    }
    return base;
}
}
bool validateDeviceOperationTarget(const ControlTarget&t,QString*error){
    const auto fail=[&](const char*s){if(error)*error=QString::fromUtf8(s);return false;};
    if(t.pointId.isEmpty()!=t.targetBindingId.isEmpty())return fail("来源点与绑定必须一起指定或留空");
    if(!t.operation||!validateControlOperation(*t.operation,error)||!validateControlTarget(validationBase(t),error)||!isControlIdentifier(t.equipmentId))return fail("设备操作需要有效设备、来源与操作定义");
    if(t.action==ControlAction::Mode){if(t.parameterType!=ControlParameterType::Enumeration||(t.enabled&&t.operation->choices.isEmpty())||!t.minimum.isEmpty()||!t.maximum.isEmpty()||!t.operation->step.isEmpty())return fail("模式操作必须使用明确枚举选项");}
    else if(t.parameterType==ControlParameterType::Enumeration||!t.operation->choices.isEmpty())return fail("只有模式操作可以声明枚举选项");
    if(!t.operation->step.isEmpty()&&t.parameterType!=ControlParameterType::Decimal&&t.parameterType!=ControlParameterType::Int64)return fail("非数值操作不能声明步长");
    if(t.protocolControl){const auto&p=*t.protocolControl;
        if(t.executionMode!="protocol"||!p.encoding||!validateControlEncoding(*p.encoding,error)||!isControlIdentifier(p.channelId)||p.commonAddress<1||p.commonAddress>65535||p.ioa<0||p.ioa>0xffffff)return fail("设备协议命令配置无效");
        const auto&e=*p.encoding;
        if(t.action==ControlAction::Mode?e.valueSource!="choice":t.action==ControlAction::Setpoint?e.valueSource!="parameter":e.valueSource!="fixed")return fail("动作与协议参数来源不匹配");
        if((t.action==ControlAction::Raise||t.action==ControlAction::Lower)&&e.typeId!=47)return fail("升降动作必须配置TI47");
        if(t.action==ControlAction::Setpoint&&t.parameterType!=ControlParameterType::Boolean&&e.typeId<48)return fail("数值设定必须配置TI48至50");
        if(e.valueSource=="fixed"&&!encodeControlWireValue(e,*t.operation,{},error))return false;
        if(e.valueSource=="choice")for(const auto&c:t.operation->choices)if(!encodeControlWireValue(e,*t.operation,c.code,error))return false;
        if(e.valueSource=="parameter"){
            const auto lo=t.parameterType==ControlParameterType::Boolean?QStringLiteral("false"):t.minimum;
            const auto hi=t.parameterType==ControlParameterType::Boolean?QStringLiteral("true"):t.maximum;
            if(!encodeControlWireValue(e,*t.operation,lo,error)||!encodeControlWireValue(e,*t.operation,hi,error))return false;
        }
    }else if(t.enabled&&t.executionMode=="protocol")return fail("协议操作缺少显式命令绑定");
    if(t.enabled&&t.executionMode=="protocol"&&!t.feedback)return fail("新版设备协议操作必须有独立反馈");
    if(t.feedback){const auto&f=*t.feedback;
        if(!isControlIdentifier(f.pointId)||!isControlIdentifier(f.bindingId)||f.pointId==t.pointId||f.bindingId==t.targetBindingId||!generation(f.sourceGeneration)||f.timeoutMillis<100||f.timeoutMillis>60000||!f.predicate||!validateControlPredicate(*f.predicate,f.parameterRelative,error))return fail("设备独立反馈配置无效");
        if(f.parameterRelative&&t.action!=ControlAction::Setpoint&&t.action!=ControlAction::Mode)return fail("无参数操作不能按参数匹配反馈");
        if(f.parameterRelative&&f.predicate->kind!=(t.parameterType==ControlParameterType::Enumeration?"enum":t.parameterType==ControlParameterType::Boolean?"boolean":"range"))return fail("反馈类型必须匹配操作参数类型");
        if((t.action==ControlAction::Mode||t.action==ControlAction::Setpoint)&&!f.parameterRelative)return fail("模式和设定值必须独立读回本次请求参数");
    }
    if(t.permissives.size()>16)return fail("设备许可条件不能超过16项");
    QSet<QString>points;
    for(const auto&p:t.permissives){
        if(p.automaticOnly)return fail("设备操作目标不支持自动场景专用许可");
        if(!isControlIdentifier(p.role)||((t.enabled||!p.nodeId.isEmpty())&&!isControlIdentifier(p.nodeId))||!isControlIdentifier(p.pointId)||!isControlIdentifier(p.bindingId)||!generation(p.sourceGeneration)||points.contains(p.pointId)||!p.predicate||!validateControlPredicate(*p.predicate,false,error)
            ||(p.maximumAgeMillis!=0&&(p.maximumAgeMillis<100||p.maximumAgeMillis>3600000)))return fail("设备许可引用、范围或时效策略无效");points.insert(p.pointId);
    }
    return true;
}
QJsonObject deviceOperationTargetToJson(const ControlTarget&t){
    auto j=controlTargetToJson(legacyBase(t));j["action"]=controlActionName(t.action);j["parameterType"]=controlParameterTypeName(t.parameterType);j["minimum"]=t.minimum;j["maximum"]=t.maximum;j["operation"]=controlOperationToJson(*t.operation);
    if(t.protocolControl){const auto&p=*t.protocolControl;if(!p.encoding)return {};const auto&e=*p.encoding;
        j["protocolControl"]=QJsonObject{{"schemaVersion",2},{"kind","iec104Typed"},{"channelId",p.channelId},{"commonAddress",p.commonAddress},{"ioa",p.ioa},{"selectBeforeExecute",p.selectBeforeExecute},{"typeId",e.typeId},{"valueSource",e.valueSource},{"value",e.value},{"scale",e.scale},{"offset",e.offset}};}
    if(t.feedback){const auto&f=*t.feedback;if(!f.predicate)return {};j["feedback"]=QJsonObject{{"pointId",f.pointId},{"bindingId",f.bindingId},{"sourceGeneration",f.sourceGeneration},{"timeoutMillis",f.timeoutMillis},{"predicate",controlPredicateToJson(*f.predicate)},{"expectedSource",f.parameterRelative?"parameter":"fixed"}};}
    if(!t.permissives.isEmpty()){QJsonArray values;for(const auto&p:t.permissives){if(!p.predicate)return {};values.append(QJsonObject{{"role",p.role},{"nodeId",p.nodeId},{"pointId",p.pointId},{"bindingId",p.bindingId},{"sourceGeneration",p.sourceGeneration},{"maximumAgeMillis",p.maximumAgeMillis},{"predicate",controlPredicateToJson(*p.predicate)}});}j["permissives"]=values;}
    return j;
}
bool decodeDeviceOperationTarget(const QJsonObject&j,ControlTarget*out){
    if(!out||!j["operation"].isObject())return false;
    auto base=j;for(const auto k:{"operation","protocolControl","permissives","feedback"})base.remove(k);
    if(base["action"]==QJsonValue("mode")){base["action"]="setpoint";base["parameterType"]="boolean";base["minimum"]="";base["maximum"]="";}
    if(base["action"]==QJsonValue("raise")||base["action"]==QJsonValue("lower"))base["action"]="start";
    if(base["enabled"]==false){
        for(const auto key:{"pointId","targetBindingId"})if(base[key].isString()&&base[key].toString().isEmpty())base[key]="draft-unbound";
        if(base["sourceGeneration"].isString()&&base["sourceGeneration"].toString().isEmpty())base["sourceGeneration"]="1";
    }
    ControlTarget t;ControlOperation operation;
    if(!decodeControlTarget(base,&t)||!decodeControlOperation(j["operation"].toObject(),&operation)||!parseControlAction(j["action"].toString(),&t.action)||!parseControlParameterType(j["parameterType"].toString(),&t.parameterType)||!strings(j,{"minimum","maximum"}))return false;
    t.pointId=j["pointId"].toString();t.targetBindingId=j["targetBindingId"].toString();t.sourceGeneration=j["sourceGeneration"].toString();
    t.operation=operation;t.minimum=j["minimum"].toString();t.maximum=j["maximum"].toString();
    if(j.contains("protocolControl")){const auto p=j["protocolControl"].toObject();ControlProtocol protocol;ControlEncoding e;
        if(!j["protocolControl"].isObject()||!fields(p,{"schemaVersion","kind","channelId","commonAddress","ioa","selectBeforeExecute","typeId","valueSource","value","scale","offset"})||p["schemaVersion"]!=2||p["kind"]!="iec104Typed"||!p["selectBeforeExecute"].isBool()||!strings(p,{"channelId","valueSource","value","scale","offset"})||!integer(p["commonAddress"],&protocol.commonAddress)||!integer(p["ioa"],&protocol.ioa)||!integer(p["typeId"],&e.typeId))return false;
        protocol.channelId=p["channelId"].toString();e.valueSource=p["valueSource"].toString();e.value=p["value"].toString();e.scale=p["scale"].toString();e.offset=p["offset"].toString();protocol.encoding=e;protocol.selectBeforeExecute=p["selectBeforeExecute"].toBool();t.protocolControl=protocol;}
    if(j.contains("feedback")){const auto f=j["feedback"].toObject();ControlFeedback feedback;ControlPredicate predicate;
        if(!j["feedback"].isObject()||!fields(f,{"pointId","bindingId","sourceGeneration","timeoutMillis","predicate","expectedSource"})||!strings(f,{"pointId","bindingId","sourceGeneration","expectedSource"})||!integer(f["timeoutMillis"],&feedback.timeoutMillis)||!f["predicate"].isObject()||!decodeControlPredicate(f["predicate"].toObject(),&predicate)||(f["expectedSource"]!="fixed"&&f["expectedSource"]!="parameter"))return false;
        feedback.pointId=f["pointId"].toString();feedback.bindingId=f["bindingId"].toString();feedback.sourceGeneration=f["sourceGeneration"].toString();feedback.predicate=predicate;feedback.parameterRelative=f["expectedSource"]=="parameter";t.feedback=feedback;}
    if(j.contains("permissives")){if(!j["permissives"].isArray()||j["permissives"].toArray().size()>16)return false;
        for(const auto&v:j["permissives"].toArray()){const auto p=v.toObject();ControlPermissive permit;ControlPredicate predicate;
            if(!v.isObject()||!fields(p,{"role","nodeId","pointId","bindingId","sourceGeneration","maximumAgeMillis","predicate"})||!strings(p,{"role","nodeId","pointId","bindingId","sourceGeneration"})||!integer(p["maximumAgeMillis"],&permit.maximumAgeMillis)||!p["predicate"].isObject()||!decodeControlPredicate(p["predicate"].toObject(),&predicate))return false;
            permit.role=p["role"].toString();permit.nodeId=p["nodeId"].toString();permit.pointId=p["pointId"].toString();permit.bindingId=p["bindingId"].toString();permit.sourceGeneration=p["sourceGeneration"].toString();permit.predicate=predicate;t.permissives.append(permit);}}
    if(!validateDeviceOperationTarget(t))return false;*out=std::move(t);return true;
}
}
