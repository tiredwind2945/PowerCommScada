#include "powercommscada/control/ControlOperation.h"
#include "powercommscada/control/Control.h"
#include <powercomm/controlwire/ExactDecimal.h>
#include <powercomm/controlwire/TypedControlValue.h>
#include <QJsonArray>
#include <QSet>
#include <QtEndian>
#include <cmath>
#include <cstring>
#include <limits>
#include <charconv>

namespace powercommscada::control {
namespace {
using Decimal=PowerComm::ControlWire::ExactDecimal;
bool fail(const char *reason,QString *error){if(error)*error=QString::fromUtf8(reason);return false;}
bool text(const QString &s,int maximum,bool empty=true){
    if(s.size()>maximum||(!empty&&s.isEmpty())||s.trimmed()!=s)return false;
    for(const auto c:s)if(c.unicode()<32||c.unicode()==127)return false;return true;
}
bool fields(const QJsonObject &o,std::initializer_list<const char*> keys){
    if(o.size()!=qsizetype(keys.size()))return false;for(const auto k:keys)if(!o.contains(k))return false;return true;
}
std::optional<Decimal> number(QStringView s){if(s.size()>64)return {};return Decimal::parse(s);}
QString pointNumber(const realtime::TypedValue &v){
    if(const auto p=std::get_if<qint64>(&v))return QString::number(*p);
    if(const auto p=std::get_if<quint64>(&v))return QString::number(*p);
    if(const auto p=std::get_if<double>(&v))return std::isfinite(*p)?QString::number(*p,'g',std::numeric_limits<double>::max_digits10):QString{};
    if(const auto p=std::get_if<realtime::DecimalValue>(&v))return QString::number(p->coefficient)+"e"+QString::number(-qint64(p->scale));
    return {};
}
}
bool validateControlOperation(const ControlOperation&o,QString *error){
    if(!text(o.name,80,false)||!text(o.unit,32)||o.choices.size()>32
        ||(o.maximumAgeMillis!=0&&(o.maximumAgeMillis<100||o.maximumAgeMillis>3600000)))return fail("设备操作名称、单位或时效策略无效",error);
    if(!o.step.isEmpty()){const auto s=number(o.step);if(!s||s->isZero()||s->isNegative())return fail("设定值步长必须是正精确十进制",error);}
    QSet<QString>codes;
    for(const auto &c:o.choices){if(!isControlIdentifier(c.code)||codes.contains(c.code)||!text(c.label,80,false)||!number(c.wireValue))return fail("模式选项或协议映射无效",error);codes.insert(c.code);}
    return true;
}
bool validateControlPredicate(const ControlPredicate&p,bool relative,QString *error){
    if(p.kind=="range"){
        const auto lo=number(p.minimum),hi=number(p.maximum);
        return (p.value.isEmpty()&&lo&&hi&&(relative?(!lo->isNegative()&&!hi->isNegative()):lo->compare(*hi)<=0))||fail("数值许可或反馈范围无效",error);
    }
    if(!p.minimum.isEmpty()||!p.maximum.isEmpty())return fail("非数值条件不能声明容差或范围",error);
    if(relative)return ((p.kind=="enum"||p.kind=="boolean")&&p.value.isEmpty())||fail("参数反馈必须使用对应枚举或布尔类型",error);
    if(p.kind=="boolean")return p.value=="true"||p.value=="false"||fail("布尔条件必须显式指定极性",error);
    if(p.kind=="doublePoint")return p.value=="off"||p.value=="on"||fail("双点中间态及不确定态不能作为完成条件",error);
    if(p.kind=="enum")return text(p.value,64,false)||fail("枚举条件无效",error);
    return fail("未知设备条件类型",error);
}
bool controlPredicateMatches(const ControlPredicate&p,const realtime::TypedValue&v,QStringView parameter){
    if(!validateControlPredicate(p,!parameter.isEmpty()))return false;
    const auto expected=parameter.isEmpty()?p.value:parameter.toString();
    if(p.kind=="boolean"){const auto b=std::get_if<bool>(&v);return b&&(expected=="true"||expected=="false")&&*b==(expected=="true");}
    if(p.kind=="doublePoint"){const auto b=std::get_if<realtime::DoublePointState>(&v);return b&&*b==(p.value=="on"?realtime::DoublePointState::On:realtime::DoublePointState::Off);}
    if(p.kind=="enum"){const auto b=std::get_if<realtime::EnumerationValue>(&v);return b&&b->code==expected;}
    const auto actual=Decimal::parse(pointNumber(v));auto lo=number(p.minimum),hi=number(p.maximum);
    if(!actual||!lo||!hi)return false;
    if(!parameter.isEmpty()){const auto desired=number(parameter);if(!desired)return false;lo=desired->subtract(*lo);hi=desired->add(*hi);if(!lo||!hi)return false;}
    return actual->compare(*lo)>=0&&actual->compare(*hi)<=0;
}
bool controlObservationSupportsPredicate(const ControlPredicate &predicate,const realtime::TypedValue &value){
    if(controlObservationValueToJson(value).isEmpty())return false;
    if(predicate.kind=="boolean")return std::holds_alternative<bool>(value);
    if(predicate.kind=="doublePoint")return std::holds_alternative<realtime::DoublePointState>(value);
    if(predicate.kind=="enum")return std::holds_alternative<realtime::EnumerationValue>(value);
    if(predicate.kind=="range")return std::holds_alternative<qint64>(value)||std::holds_alternative<quint64>(value)
        ||std::holds_alternative<double>(value)||std::holds_alternative<realtime::DecimalValue>(value);
    return false;
}
QJsonObject controlObservationValueToJson(const realtime::TypedValue &value){
    if(const auto v=std::get_if<bool>(&value))return {{"type","boolean"},{"value",*v}};
    if(const auto v=std::get_if<realtime::DoublePointState>(&value)){
        if(*v<realtime::DoublePointState::Intermediate||*v>realtime::DoublePointState::Indeterminate)return {};
        return {{"type","doublePoint"},{"value",int(*v)}};
    }
    if(const auto v=std::get_if<qint64>(&value))return {{"type","int64"},{"value",QString::number(*v)}};
    if(const auto v=std::get_if<quint64>(&value))return {{"type","uint64"},{"value",QString::number(*v)}};
    if(const auto v=std::get_if<double>(&value)){
        if(!std::isfinite(*v))return {};
        quint64 bits=0;std::memcpy(&bits,v,sizeof(bits));
        return {{"type","float64"},{"value",QString::number(bits,16).rightJustified(16,'0')}};
    }
    if(const auto v=std::get_if<realtime::DecimalValue>(&value)){
        if(v->scale < -308 || v->scale > 308)return {};
        return {{"type","decimal"},{"value",QString::number(v->coefficient)},{"scale",v->scale}};
    }
    if(const auto v=std::get_if<realtime::EnumerationValue>(&value)){
        if(!text(v->code,64,false))return {};
        return {{"type","enum"},{"value",v->code}};
    }
    return {};
}
bool decodeControlObservationValue(const QJsonObject &object,realtime::TypedValue *out){
    if(!out||!object["type"].isString())return false;
    const auto type=object["type"].toString();const auto value=object["value"];
    if(type=="decimal"){
        if(!fields(object,{"type","value","scale"})||!value.isString()||!object["scale"].isDouble())return false;
        bool ok=false;const auto n=value.toString().toLongLong(&ok);const int scale=object["scale"].toInt(309);
        if(!ok||QString::number(n)!=value.toString()||object["scale"].toDouble()!=scale||scale < -308||scale>308)return false;
        *out=realtime::DecimalValue{n,scale};return true;
    }
    if(!fields(object,{"type","value"}))return false;
    if(type=="boolean"&&value.isBool()){*out=value.toBool();return true;}
    if(type=="doublePoint"&&value.isDouble()&&value.toDouble()==value.toInt(-1)&&value.toInt(-1)>=0&&value.toInt()<=3){*out=realtime::DoublePointState(value.toInt());return true;}
    if(!value.isString())return false;const auto textValue=value.toString();bool ok=false;
    if(type=="int64"){const auto n=textValue.toLongLong(&ok);if(!ok||QString::number(n)!=textValue)return false;*out=qint64(n);return true;}
    if(type=="uint64"){const auto n=textValue.toULongLong(&ok);if(!ok||QString::number(n)!=textValue)return false;*out=quint64(n);return true;}
    if(type=="float64"){
        if(textValue.size()!=16)return false;const auto bits=textValue.toULongLong(&ok,16);
        if(!ok||QString::number(bits,16).rightJustified(16,'0')!=textValue)return false;
        double n=0;std::memcpy(&n,&bits,sizeof(n));if(!std::isfinite(n))return false;*out=n;return true;
    }
    if(type=="enum"&&text(textValue,64,false)){*out=realtime::EnumerationValue{textValue};return true;}
    return false;
}
bool validateControlEncoding(const ControlEncoding&e,QString *error){
    const auto scale=number(e.scale),offset=number(e.offset);
    if(e.typeId<45||e.typeId>50||!scale||scale->isZero()||!offset
        ||!QStringList{"fixed","parameter","choice"}.contains(e.valueSource)
        ||(e.valueSource=="fixed"?!number(e.value).has_value():!e.value.isEmpty()))return fail("IEC104类型化编码配置无效",error);
    return true;
}
std::optional<ControlWireValue> encodeControlWireValue(const ControlEncoding&e,const ControlOperation&o,QStringView parameter,QString *error){
    if(!validateControlEncoding(e,error)||!validateControlOperation(o,error))return {};
    const QJsonObject encoding{{"typeId",e.typeId},{"valueSource",e.valueSource},{"value",e.value},{"scale",e.scale},{"offset",e.offset}};
    const auto wire=PowerComm::ControlWire::typedControlValue(encoding,controlOperationToJson(o),parameter);
    if(wire.isEmpty()){fail("控制值格式、换算或IEC104类型范围无效",error);return {};}
    return ControlWireValue{e.typeId,wire["engineeringValue"].toString(),wire["protocolValue"].toString(),QByteArray::fromHex(wire["encodedHex"].toString().toLatin1())};
}
QJsonObject controlWireValueToJson(const ControlWireValue &value){
    if(value.typeId<45||value.typeId>50||value.engineeringValue.isEmpty()||value.protocolValue.isEmpty()
        ||value.encodedValue.size()!=(value.typeId<=47?1:value.typeId<=49?2:4))return {};
    return {{"typeId",value.typeId},{"engineeringValue",value.engineeringValue},{"protocolValue",value.protocolValue},
        {"encodedHex",QString::fromLatin1(value.encodedValue.toHex())}};
}
bool controlWireValueMatches(const QJsonObject &candidate,const ControlEncoding &encoding,const ControlOperation &operation,QStringView parameter){
    if(!fields(candidate,{"typeId","engineeringValue","protocolValue","encodedHex"}))return false;
    const auto expected=encodeControlWireValue(encoding,operation,parameter);
    return expected&&candidate==controlWireValueToJson(*expected);
}
bool controlOperationStepMatches(const ControlOperation&o,QStringView value,QStringView minimum){
    if(o.step.isEmpty())return true;const auto v=number(value),base=number(minimum),step=number(o.step);
    const auto delta=v&&base?v->subtract(*base):std::nullopt;return delta&&step&&delta->multipleOf(*step);
}
QJsonObject controlOperationToJson(const ControlOperation&o){
    QJsonArray choices;for(const auto &c:o.choices)choices.append(QJsonObject{{"code",c.code},{"label",c.label},{"wireValue",c.wireValue}});
    return {{"name",o.name},{"unit",o.unit},{"step",o.step},{"choices",choices},{"maximumAgeMillis",o.maximumAgeMillis}};
}
QJsonObject controlPredicateToJson(const ControlPredicate&p){return {{"kind",p.kind},{"value",p.value},{"minimum",p.minimum},{"maximum",p.maximum}};}
bool decodeControlOperation(const QJsonObject&j,ControlOperation*out){
    if(!out||!fields(j,{"name","unit","step","choices","maximumAgeMillis"})||!j["name"].isString()||!j["unit"].isString()||!j["step"].isString()||!j["choices"].isArray()
        ||!j["maximumAgeMillis"].isDouble()||j["maximumAgeMillis"].toDouble()!=j["maximumAgeMillis"].toInt(-1))return false;
    ControlOperation o;o.name=j["name"].toString();o.unit=j["unit"].toString();o.step=j["step"].toString();o.maximumAgeMillis=j["maximumAgeMillis"].toInt();
    for(const auto &v:j["choices"].toArray()){const auto c=v.toObject();if(!v.isObject()||!fields(c,{"code","label","wireValue"})||!c["code"].isString()||!c["label"].isString()||!c["wireValue"].isString())return false;o.choices.append({c["code"].toString(),c["label"].toString(),c["wireValue"].toString()});}
    if(!validateControlOperation(o))return false;*out=std::move(o);return true;
}
bool decodeControlPredicate(const QJsonObject&j,ControlPredicate*out){
    if(!out||!fields(j,{"kind","value","minimum","maximum"}))return false;for(const auto k:{"kind","value","minimum","maximum"})if(!j[k].isString())return false;
    *out={j["kind"].toString(),j["value"].toString(),j["minimum"].toString(),j["maximum"].toString()};return true;
}
}
