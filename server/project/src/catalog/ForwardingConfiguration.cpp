#include "powercommscada/project/ForwardingConfiguration.h"

#include <QCryptographicHash>
#include <QHash>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>
#include <cmath>
#include <limits>

namespace powercommscada::project {
namespace {
bool fail(QString *error, const QString &message) { if (error) *error = message; return false; }
bool fields(const QJsonObject &o, const QStringList &required, QString *error)
{
    for (const auto &key : required) if (!o.contains(key)) return fail(error, QStringLiteral("转发配置缺少字段：") + key);
    for (auto it=o.constBegin(); it!=o.constEnd(); ++it) if (!required.contains(it.key())) return fail(error, QStringLiteral("转发配置包含未知字段：") + it.key());
    return true;
}
bool string(const QJsonObject &o, const char *key, QString *value, QString *error)
{ auto v=o.value(QLatin1String(key)); if(!v.isString())return fail(error,QStringLiteral("转发配置字符串字段无效")); *value=v.toString(); return true; }
bool boolean(const QJsonObject &o, const char *key, bool *value, QString *error)
{ auto v=o.value(QLatin1String(key)); if(!v.isBool())return fail(error,QStringLiteral("转发配置布尔字段无效")); *value=v.toBool(); return true; }
bool number(const QJsonObject &o,const char *key,double *value,QString *error)
{ auto v=o.value(QLatin1String(key)); double n=v.toDouble(std::numeric_limits<double>::quiet_NaN());if(!v.isDouble()||!std::isfinite(n))return fail(error,QStringLiteral("转发数值必须是有限数"));*value=n;return true; }
template<typename T> bool integer(const QJsonObject&o,const char*key,int lo,int hi,T*value,QString*error)
{double n;if(!number(o,key,&n,error)||n!=std::floor(n)||n<lo||n>hi)return fail(error,QStringLiteral("转发整数字段超限或类型无效"));*value=static_cast<T>(n);return true;}
template<typename T,typename Name> bool enumField(const QJsonObject&o,const char*key,T*value,Name name,std::initializer_list<T> choices,QString*error)
{QString text;if(!string(o,key,&text,error))return false;for(auto x:choices)if(text==name(x)){*value=x;return true;}return fail(error,QStringLiteral("转发枚举字段无效"));}
bool object(const QJsonObject&o,const char*key,QJsonObject*result,QString*error)
{auto v=o.value(QLatin1String(key));if(!v.isObject())return fail(error,QStringLiteral("转发对象字段无效"));*result=v.toObject();return true;}
bool textValid(const QString &s,int max,bool required=true)
{if(s.size()>max||(required&&s.trimmed().isEmpty())||s!=s.trimmed())return false;for(auto c:s)if(c.isNull()||c.category()==QChar::Other_Control)return false;return true;}
bool ip(const QString &s,bool remote=false)
{QHostAddress address;if(s!=s.trimmed()||!address.setAddress(s)||address.isNull())return false;return !remote||(address!=QHostAddress(QHostAddress::AnyIPv4)&&address!=QHostAddress(QHostAddress::AnyIPv6));}
bool statusType(LogicalPointType t){return t==LogicalPointType::SinglePoint||t==LogicalPointType::DoublePoint;}
bool realInput(quint8 t){return t==9||t==10||t==13||t==14||t==21||t==34||t==36;}
bool integerInput(quint8 t){return t==11||t==12||t==35;}
int registerCount(ForwardingModbusEncoding e)
{switch(e){case ForwardingModbusEncoding::Boolean:case ForwardingModbusEncoding::UInt16:case ForwardingModbusEncoding::Int16:return 1;case ForwardingModbusEncoding::UInt32:case ForwardingModbusEncoding::Int32:return 2;case ForwardingModbusEncoding::Float64:return 4;}return 0;}
bool validateAddress(const ForwardingMapping&m,const ForwardingDestination&d,QString*error)
{
    if (int(m.iec104Address.has_value())+int(m.modbusAddress.has_value())+int(m.udpAddress.has_value())!=1)
        return fail(error,QStringLiteral("映射必须有且仅有一个类型化输出地址"));
    if(d.protocol==ForwardingProtocol::Iec104Server){
        if(!m.iec104Address)return fail(error,QStringLiteral("IEC104去向地址类型不匹配"));const auto&a=*m.iec104Address;
        const bool compatible=(m.expectedPointType==LogicalPointType::SinglePoint&&(a.typeId==1||a.typeId==30))||(m.expectedPointType==LogicalPointType::DoublePoint&&(a.typeId==3||a.typeId==31))||(m.expectedPointType==LogicalPointType::Analog&&(a.typeId==11||a.typeId==13||a.typeId==35||a.typeId==36))||(m.expectedPointType==LogicalPointType::Counter&&(a.typeId==15||a.typeId==37));
        if(a.ioa==0||a.ioa>0xffffff||!compatible||(m.operation==ForwardingOperation::ScaleOffset&&a.typeId!=13&&a.typeId!=36))return fail(error,QStringLiteral("IEC104输出需使用相容的单点、双点、标度整数、短浮点或累计量类型，IOA从1开始；带时标类型需要有效源时标"));
    }else if(d.protocol==ForwardingProtocol::ModbusTcpServer){
        if(!m.modbusAddress)return fail(error,QStringLiteral("Modbus去向地址类型不匹配"));const auto&a=*m.modbusAddress;
        const bool bits=a.table==ForwardingModbusTable::Coil||a.table==ForwardingModbusTable::DiscreteInput;
        const bool registers=a.table==ForwardingModbusTable::InputRegister||a.table==ForwardingModbusTable::HoldingRegister;
        const bool compatible=(m.expectedPointType==LogicalPointType::SinglePoint&&a.valueEncoding==ForwardingModbusEncoding::Boolean)
          ||(m.expectedPointType==LogicalPointType::DoublePoint&&a.valueEncoding==ForwardingModbusEncoding::UInt16)
          ||(m.expectedPointType==LogicalPointType::Analog&&(a.valueEncoding==ForwardingModbusEncoding::Int16||a.valueEncoding==ForwardingModbusEncoding::Int32||a.valueEncoding==ForwardingModbusEncoding::Float64));
        if(a.unitId<1||a.unitId>247||(!bits&&!registers)||!compatible||a.registerCount!=registerCount(a.valueEncoding)||quint32(a.offset)+a.registerCount>65536
           ||(bits&&(a.valueEncoding!=ForwardingModbusEncoding::Boolean||a.registerCount!=1))||forwardingWordOrderName(a.wordOrder).isEmpty()||forwardingByteOrderName(a.byteOrder).isEmpty()
           ||(m.operation==ForwardingOperation::ScaleOffset&&a.valueEncoding!=ForwardingModbusEncoding::Float64))
            return fail(error,QStringLiteral("Modbus类型、表、寄存器区间或编码不兼容"));
    }else if(d.protocol==ForwardingProtocol::UdpSender){
        if(!m.udpAddress||!textValid(m.udpAddress->key,128)||!d.udpSender)return fail(error,QStringLiteral("UDP输出key无效"));
        const bool ev=d.udpSender->payloadProfileId==u"ev8000.point.v1";
        if(ev!=m.udpAddress->monitorIndex.has_value() || (ev&&(m.expectedPointType==LogicalPointType::DoublePoint||m.operation!=ForwardingOperation::Direct||m.sourceKind!=u"acquired")))return fail(error,QStringLiteral("巡视UDP只支持显式索引的采集单点与模拟量直通"));
    }
    else return fail(error,QStringLiteral("转发协议不支持"));
    return true;
}
QJsonObject sendJson(const ForwardingSendPolicy&p)
{return {{"mode",forwardingSendModeName(p.mode)},{"deadband",p.deadband},{"intervalMs",p.intervalMs},{"durable",p.durable}};}
}

bool isForwardingIdentifier(QStringView value)
{static const QRegularExpression r(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}\\z"));return r.match(value.toString()).hasMatch();}
QString forwardingProtocolName(ForwardingProtocol v){switch(v){case ForwardingProtocol::Iec104Server:return QStringLiteral("iec104Server");case ForwardingProtocol::ModbusTcpServer:return QStringLiteral("modbusTcpServer");case ForwardingProtocol::UdpSender:return QStringLiteral("udpSender");}return {};}
QString forwardingQualityLossPolicyName(ForwardingQualityLossPolicy v){switch(v){case ForwardingQualityLossPolicy::AllowWithDiagnostic:return QStringLiteral("allowWithDiagnostic");case ForwardingQualityLossPolicy::Reject:return QStringLiteral("reject");}return {};}
QString forwardingSendModeName(ForwardingSendMode v){switch(v){case ForwardingSendMode::OnChange:return QStringLiteral("onChange");case ForwardingSendMode::EveryUpdate:return QStringLiteral("everyUpdate");case ForwardingSendMode::Periodic:return QStringLiteral("periodic");case ForwardingSendMode::ChangeOrPeriodic:return QStringLiteral("changeOrPeriodic");}return {};}
QString forwardingOperationName(ForwardingOperation v){switch(v){case ForwardingOperation::Direct:return QStringLiteral("direct");case ForwardingOperation::ScaleOffset:return QStringLiteral("scaleOffset");case ForwardingOperation::BoolInvert:return QStringLiteral("boolInvert");}return {};}
QString forwardingModbusTableName(ForwardingModbusTable v){switch(v){case ForwardingModbusTable::Coil:return QStringLiteral("coil");case ForwardingModbusTable::DiscreteInput:return QStringLiteral("discreteInput");case ForwardingModbusTable::InputRegister:return QStringLiteral("inputRegister");case ForwardingModbusTable::HoldingRegister:return QStringLiteral("holdingRegister");}return {};}
QString forwardingModbusEncodingName(ForwardingModbusEncoding v){switch(v){case ForwardingModbusEncoding::Boolean:return QStringLiteral("boolean");case ForwardingModbusEncoding::UInt16:return QStringLiteral("uint16");case ForwardingModbusEncoding::Int16:return QStringLiteral("int16");case ForwardingModbusEncoding::UInt32:return QStringLiteral("uint32");case ForwardingModbusEncoding::Int32:return QStringLiteral("int32");case ForwardingModbusEncoding::Float64:return QStringLiteral("float64");}return {};}
QString forwardingWordOrderName(ForwardingWordOrder v){switch(v){case ForwardingWordOrder::MostSignificantFirst:return QStringLiteral("mostSignificantFirst");case ForwardingWordOrder::LeastSignificantFirst:return QStringLiteral("leastSignificantFirst");}return {};}
QString forwardingByteOrderName(ForwardingByteOrder v){switch(v){case ForwardingByteOrder::BigEndian:return QStringLiteral("bigEndian");case ForwardingByteOrder::LittleEndian:return QStringLiteral("littleEndian");}return {};}
QString forwardingUdpAckModeName(ForwardingUdpAckMode v){switch(v){case ForwardingUdpAckMode::None:return QStringLiteral("none");case ForwardingUdpAckMode::Required:return QStringLiteral("required");}return {};}

QJsonObject forwardingConfigurationToJson(const ForwardingConfiguration&c)
{
    QJsonArray destinations,mappings;
    for(const auto&d:c.destinations){QJsonObject o{{"destinationId",d.destinationId},{"name",d.name},{"nodeId",d.nodeId},{"enabled",d.enabled},{"protocol",forwardingProtocolName(d.protocol)},{"qualityLossPolicy",forwardingQualityLossPolicyName(d.qualityLossPolicy)},{"sendPolicy",sendJson(d.sendPolicy)}};
        if(d.iec104Server){const auto&s=*d.iec104Server;QJsonObject v{{"listenAddress",s.listenAddress},{"port",s.port},{"commonAddress",s.commonAddress},{"maximumConnections",s.maximumConnections},{"independentSessions",s.independentSessions},{"interrogationEnabled",s.interrogationEnabled},{"clockSynchronizationEnabled",s.clockSynchronizationEnabled},{"stationTimeZone",s.stationTimeZone}};if(!s.allowedClientAddresses.isEmpty())v.insert("allowedClientAddresses",QJsonArray::fromStringList(s.allowedClientAddresses));o.insert("iec104Server",v);}
        if(d.modbusTcpServer){const auto&s=*d.modbusTcpServer;o.insert("modbusTcpServer",QJsonObject{{"listenAddress",s.listenAddress},{"port",s.port},{"defaultUnitId",s.defaultUnitId},{"maximumConnections",s.maximumConnections},{"writePolicy",s.writePolicy}});}
        if(d.udpSender){const auto&s=*d.udpSender;QJsonObject udp{{"remoteAddress",s.remoteAddress},{"remotePort",s.remotePort},{"localAddress",s.localAddress},{"localPort",s.localPort},{"payloadProfileId",s.payloadProfileId},{"maximumDatagramBytes",s.maximumDatagramBytes},{"batchWindowMs",s.batchWindowMs},{"maximumPointsPerBatch",s.maximumPointsPerBatch},{"ackMode",forwardingUdpAckModeName(s.ackMode)},{"ackTimeoutMs",s.ackTimeoutMs},{"maximumRetries",s.maximumRetries},{"maximumPendingBatches",s.maximumPendingBatches}};if(s.stationId)udp.insert("stationId",*s.stationId);if(!s.timestampZone.isEmpty())udp.insert("timestampZone",s.timestampZone);if(!s.missingSourceTime.isEmpty())udp.insert("missingSourceTime",s.missingSourceTime);o.insert("udpSender",udp);}
        destinations.append(o);
    }
    for(const auto&m:c.mappings){QJsonObject o{{"mappingId",m.mappingId},{"destinationId",m.destinationId},{"sourcePointId",m.sourcePointId},{"expectedPointType",logicalPointTypeName(m.expectedPointType)},{"enabled",m.enabled},{"operation",forwardingOperationName(m.operation)},{"scale",m.scale},{"offset",m.offset}};
        if(m.iec104Address){const auto&a=*m.iec104Address;o.insert("iec104Address",QJsonObject{{"ioa",qint64(a.ioa)},{"typeId",a.typeId}});}
        if(m.modbusAddress){const auto&a=*m.modbusAddress;o.insert("modbusAddress",QJsonObject{{"unitId",a.unitId},{"table",forwardingModbusTableName(a.table)},{"offset",a.offset},{"valueEncoding",forwardingModbusEncodingName(a.valueEncoding)},{"registerCount",a.registerCount},{"wordOrder",forwardingWordOrderName(a.wordOrder)},{"byteOrder",forwardingByteOrderName(a.byteOrder)}});}
        if(m.udpAddress){QJsonObject address{{"key",m.udpAddress->key}};if(m.udpAddress->monitorIndex)address.insert("monitorIndex",*m.udpAddress->monitorIndex);o.insert("udpAddress",address);}if(m.sourceKind!=u"acquired")o.insert("sourceKind",m.sourceKind);mappings.append(o);
    }
    QJsonObject result{{"schemaVersion",2},{"projectId",c.projectId},{"destinations",destinations},{"mappings",mappings}};
    QJsonArray ranges;
    for(const auto &r:c.iec104Ranges) ranges.append(QJsonObject{{"rangeId",r.rangeId},{"destinationId",r.destinationId},{"sourceChannelId",r.sourceChannelId},{"sourceTypeId",r.sourceTypeId},{"firstInputIoa",qint64(r.firstInputIoa)},{"lastInputIoa",qint64(r.lastInputIoa)},{"firstOutputIoa",qint64(r.firstOutputIoa)},{"outputTypeId",r.outputTypeId},{"enabled",r.enabled}});
    result["iec104Ranges"]=ranges;
    if(!c.controlPoints.isEmpty()){
        QJsonArray points;
        for(const auto &t:c.controlPoints)points.append(control::controlTargetToJson(t));
        result["controlPoints"]=points;
    }
    if(!c.controlMappings.isEmpty()){
        QJsonArray controls;
        for(const auto &m:c.controlMappings)controls.append(QJsonObject{{"destinationId",m.destinationId},
            {"targetId",m.targetId},{"action",m.action},{"ioa",qint64(m.ioa)}});
        result["controlMappings"]=controls;
    }
    if(!c.acquisitionControlModes.isEmpty())result["acquisitionControlModes"]=c.acquisitionControlModes;
    return result;
}
QByteArray encodeForwardingConfiguration(const ForwardingConfiguration&c)
{if(!validateForwardingConfiguration(c))return {};return QJsonDocument(forwardingConfigurationToJson(c)).toJson(QJsonDocument::Compact);}

bool decodeForwardingConfiguration(QByteArrayView payload,ForwardingConfiguration*out,QString*error)
{
    if(!out||payload.size()>MaximumForwardingConfigurationBytes)return fail(error,QStringLiteral("转发配置超过容量上限或输出无效"));
    QJsonParseError parse;auto doc=QJsonDocument::fromJson(payload.toByteArray(),&parse);if(parse.error!=QJsonParseError::NoError||!doc.isObject())return fail(error,QStringLiteral("转发配置JSON无效"));
    const auto o=doc.object();ForwardingConfiguration c;
    QStringList rootFields{"schemaVersion","projectId","destinations","mappings","iec104Ranges"};
    if(o.contains("controlPoints"))rootFields.append("controlPoints");
    if(o.contains("controlMappings"))rootFields.append("controlMappings");
    if(o.contains("acquisitionControlModes"))rootFields.append("acquisitionControlModes");
    if(!fields(o,rootFields,error)||o["schemaVersion"]!=QJsonValue(2)||!string(o,"projectId",&c.projectId,error)||!o.value("destinations").isArray()||!o.value("mappings").isArray()||!o.value("iec104Ranges").isArray())return fail(error,QStringLiteral("转发配置根字段或版本无效"));
    if(o.value("destinations").toArray().size()>MaximumForwardingDestinations||o.value("mappings").toArray().size()>MaximumForwardingMappings)return fail(error,QStringLiteral("转发配置对象数量超限"));
    for(const auto&v:o.value("destinations").toArray()){
        if(!v.isObject())return fail(error,QStringLiteral("转发去向对象无效"));auto djson=v.toObject();ForwardingDestination d;
        if(!enumField(djson,"protocol",&d.protocol,forwardingProtocolName,{ForwardingProtocol::Iec104Server,ForwardingProtocol::ModbusTcpServer,ForwardingProtocol::UdpSender},error))return false;
        if(!fields(djson,{"destinationId","name","nodeId","enabled","protocol","qualityLossPolicy","sendPolicy",forwardingProtocolName(d.protocol)},error)
           ||!string(djson,"destinationId",&d.destinationId,error)||!string(djson,"name",&d.name,error)||!string(djson,"nodeId",&d.nodeId,error)||!boolean(djson,"enabled",&d.enabled,error)
           ||!enumField(djson,"qualityLossPolicy",&d.qualityLossPolicy,forwardingQualityLossPolicyName,{ForwardingQualityLossPolicy::AllowWithDiagnostic,ForwardingQualityLossPolicy::Reject},error))return false;
        QJsonObject s;if(!object(djson,"sendPolicy",&s,error)||!fields(s,{"mode","deadband","intervalMs","durable"},error)
           ||!enumField(s,"mode",&d.sendPolicy.mode,forwardingSendModeName,{ForwardingSendMode::OnChange,ForwardingSendMode::EveryUpdate,ForwardingSendMode::Periodic,ForwardingSendMode::ChangeOrPeriodic},error)
           ||!number(s,"deadband",&d.sendPolicy.deadband,error)||!integer(s,"intervalMs",100,86400000,&d.sendPolicy.intervalMs,error)||!boolean(s,"durable",&d.sendPolicy.durable,error))return false;
        if(d.protocol==ForwardingProtocol::Iec104Server){ForwardingIec104ServerSettings x;
            const auto connection=djson.value("iec104Server").toObject();
            if(connection.contains("allowedClientAddresses")){const auto list=connection.value("allowedClientAddresses");if(!list.isArray()||list.toArray().isEmpty()||list.toArray().size()>64)return fail(error,QStringLiteral("IEC104允许来源地址列表无效"));for(const auto&v:list.toArray()){if(!v.isString())return fail(error,QStringLiteral("IEC104允许来源地址无效"));x.allowedClientAddresses.append(v.toString());}}
            if(!object(djson,"iec104Server",&s,error))return false;s.remove("allowedClientAddresses");
            if(!fields(s,{"listenAddress","port","commonAddress","maximumConnections","independentSessions","interrogationEnabled","clockSynchronizationEnabled","stationTimeZone"},error)
               ||!string(s,"listenAddress",&x.listenAddress,error)||!integer(s,"port",1,65535,&x.port,error)||!integer(s,"commonAddress",1,65535,&x.commonAddress,error)||!integer(s,"maximumConnections",1,64,&x.maximumConnections,error)
               ||!boolean(s,"independentSessions",&x.independentSessions,error)||!boolean(s,"interrogationEnabled",&x.interrogationEnabled,error)||!boolean(s,"clockSynchronizationEnabled",&x.clockSynchronizationEnabled,error)||!string(s,"stationTimeZone",&x.stationTimeZone,error))return false;d.iec104Server=x;
        }else if(d.protocol==ForwardingProtocol::ModbusTcpServer){ForwardingModbusTcpServerSettings x;
            if(!object(djson,"modbusTcpServer",&s,error)||!fields(s,{"listenAddress","port","defaultUnitId","maximumConnections","writePolicy"},error)||!string(s,"listenAddress",&x.listenAddress,error)||!integer(s,"port",1,65535,&x.port,error)
               ||!integer(s,"defaultUnitId",1,247,&x.defaultUnitId,error)||!integer(s,"maximumConnections",1,64,&x.maximumConnections,error)||!string(s,"writePolicy",&x.writePolicy,error))return false;d.modbusTcpServer=x;
        }else{ForwardingUdpSenderSettings x;
            if(!object(djson,"udpSender",&s,error))return false;
            if(s.contains("stationId")){quint16 v;if(!integer(s,"stationId",0,65535,&v,error))return false;x.stationId=v;s.remove("stationId");}
            if(s.contains("timestampZone")){if(!string(s,"timestampZone",&x.timestampZone,error))return false;s.remove("timestampZone");}
            if(s.contains("missingSourceTime")){if(!string(s,"missingSourceTime",&x.missingSourceTime,error))return false;s.remove("missingSourceTime");}
            if(!fields(s,{"remoteAddress","remotePort","localAddress","localPort","payloadProfileId","maximumDatagramBytes","batchWindowMs","maximumPointsPerBatch","ackMode","ackTimeoutMs","maximumRetries","maximumPendingBatches"},error)
               ||!string(s,"remoteAddress",&x.remoteAddress,error)||!integer(s,"remotePort",1,65535,&x.remotePort,error)||!string(s,"localAddress",&x.localAddress,error)||!integer(s,"localPort",0,65535,&x.localPort,error)||!string(s,"payloadProfileId",&x.payloadProfileId,error)
               ||!integer(s,"maximumDatagramBytes",256,65507,&x.maximumDatagramBytes,error)||!integer(s,"batchWindowMs",0,1000,&x.batchWindowMs,error)||!integer(s,"maximumPointsPerBatch",1,512,&x.maximumPointsPerBatch,error)
               ||!enumField(s,"ackMode",&x.ackMode,forwardingUdpAckModeName,{ForwardingUdpAckMode::None,ForwardingUdpAckMode::Required},error)||!integer(s,"ackTimeoutMs",100,60000,&x.ackTimeoutMs,error)||!integer(s,"maximumRetries",0,10,&x.maximumRetries,error)||!integer(s,"maximumPendingBatches",1,4096,&x.maximumPendingBatches,error))return false;d.udpSender=x;
        }c.destinations.append(d);
    }
    for(const auto&v:o.value("mappings").toArray()){
        if(!v.isObject())return fail(error,QStringLiteral("转发映射对象无效"));auto mjson=v.toObject();ForwardingMapping m;QString pointType;QString addressKey;
        for(const auto &candidate:{QStringLiteral("iec104Address"),QStringLiteral("modbusAddress"),QStringLiteral("udpAddress")})if(mjson.contains(candidate)){if(!addressKey.isEmpty())return fail(error,QStringLiteral("输出地址重复"));addressKey=candidate;}
        if(mjson.contains("sourceKind")){if(!mjson["sourceKind"].isString())return fail(error,QStringLiteral("sourceKind无效"));m.sourceKind=mjson.take("sourceKind").toString();}
        if(addressKey.isEmpty()||!fields(mjson,{"mappingId","destinationId","sourcePointId","expectedPointType","enabled","operation","scale","offset",addressKey},error)
           ||!string(mjson,"mappingId",&m.mappingId,error)||!string(mjson,"destinationId",&m.destinationId,error)||!string(mjson,"sourcePointId",&m.sourcePointId,error)||!string(mjson,"expectedPointType",&pointType,error)||!parseLogicalPointType(pointType,&m.expectedPointType)
           ||!boolean(mjson,"enabled",&m.enabled,error)||!enumField(mjson,"operation",&m.operation,forwardingOperationName,{ForwardingOperation::Direct,ForwardingOperation::ScaleOffset,ForwardingOperation::BoolInvert},error)||!number(mjson,"scale",&m.scale,error)||!number(mjson,"offset",&m.offset,error))return false;
        QJsonObject a;if(!object(mjson,addressKey.toLatin1().constData(),&a,error))return false;
        if(addressKey==QStringLiteral("iec104Address")){ForwardingIec104Address x;if(!fields(a,{"ioa","typeId"},error)||!integer(a,"ioa",1,0xffffff,&x.ioa,error)||!integer(a,"typeId",0,255,&x.typeId,error))return false;m.iec104Address=x;}
        else if(addressKey==QStringLiteral("modbusAddress")){ForwardingModbusAddress x;
            if(!fields(a,{"unitId","table","offset","valueEncoding","registerCount","wordOrder","byteOrder"},error)||!integer(a,"unitId",1,247,&x.unitId,error)||!integer(a,"offset",0,65535,&x.offset,error)||!integer(a,"registerCount",1,4,&x.registerCount,error)
               ||!enumField(a,"table",&x.table,forwardingModbusTableName,{ForwardingModbusTable::Coil,ForwardingModbusTable::DiscreteInput,ForwardingModbusTable::InputRegister,ForwardingModbusTable::HoldingRegister},error)
               ||!enumField(a,"valueEncoding",&x.valueEncoding,forwardingModbusEncodingName,{ForwardingModbusEncoding::Boolean,ForwardingModbusEncoding::UInt16,ForwardingModbusEncoding::Int16,ForwardingModbusEncoding::UInt32,ForwardingModbusEncoding::Int32,ForwardingModbusEncoding::Float64},error)
               ||!enumField(a,"wordOrder",&x.wordOrder,forwardingWordOrderName,{ForwardingWordOrder::MostSignificantFirst,ForwardingWordOrder::LeastSignificantFirst},error)||!enumField(a,"byteOrder",&x.byteOrder,forwardingByteOrderName,{ForwardingByteOrder::BigEndian,ForwardingByteOrder::LittleEndian},error))return false;m.modbusAddress=x;
        }else{ForwardingUdpAddress x;if(a.contains("monitorIndex")){quint16 v;if(!integer(a,"monitorIndex",0,65535,&v,error))return false;x.monitorIndex=v;a.remove("monitorIndex");}if(!fields(a,{"key"},error)||!string(a,"key",&x.key,error))return false;m.udpAddress=x;}c.mappings.append(m);
    }
    if(o["iec104Ranges"].toArray().size()>MaximumForwardingIec104Ranges)return fail(error,QStringLiteral("104范围数组无效"));
    for(const auto &v:o["iec104Ranges"].toArray()) {
        if(!v.isObject())return fail(error,QStringLiteral("104范围对象无效"));
        const auto r=v.toObject();ForwardingIec104Range x;
        if(!fields(r,{"rangeId","destinationId","sourceChannelId","sourceTypeId","firstInputIoa","lastInputIoa","firstOutputIoa","outputTypeId","enabled"},error)
            ||!string(r,"rangeId",&x.rangeId,error)||!string(r,"destinationId",&x.destinationId,error)||!string(r,"sourceChannelId",&x.sourceChannelId,error)
            ||!integer(r,"sourceTypeId",1,255,&x.sourceTypeId,error)||!integer(r,"outputTypeId",1,255,&x.outputTypeId,error)
            ||!integer(r,"firstInputIoa",1,0xffffff,&x.firstInputIoa,error)||!integer(r,"lastInputIoa",1,0xffffff,&x.lastInputIoa,error)
            ||!integer(r,"firstOutputIoa",1,0xffffff,&x.firstOutputIoa,error)||!boolean(r,"enabled",&x.enabled,error))return false;
        c.iec104Ranges.append(x);
    }
    if(o.contains("acquisitionControlModes")){
        if(!o["acquisitionControlModes"].isObject())return fail(error,QStringLiteral("采集控制方式配置无效"));
        c.acquisitionControlModes=o["acquisitionControlModes"].toObject();
        if(c.acquisitionControlModes.isEmpty())return fail(error,QStringLiteral("空采集控制方式应省略"));
    }
    if(o.contains("controlPoints")){
        const auto points=o["controlPoints"].toArray();
        if(!o["controlPoints"].isArray()||points.size()>control::MaximumForwardControlActions)return fail(error,QStringLiteral("采集控制点超过容量上限"));
        for(const auto &entry:points){
            control::ControlTarget point;
            if(!entry.isObject()||!control::decodeControlTarget(entry.toObject(),&point,error))return false;
            c.controlPoints.append(std::move(point));
        }
    }
    if(o.contains("controlMappings")){
        const auto controls=o["controlMappings"].toArray();
        if(!o["controlMappings"].isArray()||controls.size()>control::MaximumForwardControlRoutes)return fail(error,QStringLiteral("遥控遥调映射超出范围"));
        for(const auto &entry:controls){
            ForwardingControlMapping m;const auto row=entry.toObject();
            if(!fields(row,{"destinationId","targetId","action","ioa"},error)
                ||!string(row,"destinationId",&m.destinationId,error)||!string(row,"targetId",&m.targetId,error)
                ||!string(row,"action",&m.action,error)||!integer(row,"ioa",1,0xffffff,&m.ioa,error))return false;
            c.controlMappings.append(m);
        }
    }
    if(!validateForwardingConfiguration(c,error))return false;*out=std::move(c);return true;
}

bool validateForwardingConfiguration(const ForwardingConfiguration&c,QString*error)
{
    if(!isForwardingIdentifier(c.projectId)||c.destinations.size()>MaximumForwardingDestinations||c.mappings.size()>MaximumForwardingMappings)return fail(error,QStringLiteral("转发工程身份无效或对象超限"));
    QHash<QString,const ForwardingDestination*> destinations;QSet<QString> mappingIds,addresses,registers;QHash<QString,int> counts;
    for(const auto&d:c.destinations){
        if(!isForwardingIdentifier(d.destinationId)||destinations.contains(d.destinationId)||!textValid(d.name,128)||(!d.nodeId.isEmpty()&&!isForwardingIdentifier(d.nodeId))||(d.enabled&&(d.nodeId.isEmpty()||d.nodeId==QStringLiteral("unassigned")))
           ||forwardingProtocolName(d.protocol).isEmpty()||forwardingQualityLossPolicyName(d.qualityLossPolicy).isEmpty()||forwardingSendModeName(d.sendPolicy.mode).isEmpty()||!std::isfinite(d.sendPolicy.deadband)||d.sendPolicy.deadband<0||d.sendPolicy.intervalMs<100||d.sendPolicy.intervalMs>86400000||d.sendPolicy.durable)
            return fail(error,QStringLiteral("去向身份、节点分配或发送策略无效；首切片不支持durable"));
        if(int(d.iec104Server.has_value())+int(d.modbusTcpServer.has_value())+int(d.udpSender.has_value())!=1)return fail(error,QStringLiteral("去向必须有且仅有一个类型化协议配置"));
        if(d.protocol==ForwardingProtocol::Iec104Server){if(!d.iec104Server)return fail(error,QStringLiteral("IEC104配置缺失"));const auto&s=*d.iec104Server;
            if(!ip(s.listenAddress)||s.port==0||s.commonAddress==0||s.maximumConnections<1||s.maximumConnections>64||s.clockSynchronizationEnabled||!QTimeZone::isTimeZoneIdAvailable(s.stationTimeZone.toUtf8()))return fail(error,QStringLiteral("IEC104监听参数或时区无效；不开放时钟同步"));
            if(s.allowedClientAddresses.size()>64)return fail(error,QStringLiteral("IEC104允许来源地址过多"));QSet<QHostAddress> allowed;for(const auto&text:s.allowedClientAddresses){QHostAddress address(text);bool is4=false;const auto v4=address.toIPv4Address(&is4);if(is4)address=QHostAddress(v4);if(!ip(text,true)||address.isMulticast()||allowed.contains(address))return fail(error,QStringLiteral("IEC104允许来源地址无效或重复"));allowed.insert(address);}
        }else if(d.protocol==ForwardingProtocol::ModbusTcpServer){if(!d.modbusTcpServer)return fail(error,QStringLiteral("Modbus配置缺失"));const auto&s=*d.modbusTcpServer;
            if(!ip(s.listenAddress)||s.port==0||s.defaultUnitId<1||s.defaultUnitId>247||s.maximumConnections<1||s.maximumConnections>64||s.writePolicy!=QStringLiteral("reject"))return fail(error,QStringLiteral("Modbus监听无效或写入策略不是reject"));
        }else{if(!d.udpSender)return fail(error,QStringLiteral("UDP配置缺失"));const auto&s=*d.udpSender;
            if(!ip(s.remoteAddress,true)||!ip(s.localAddress)||s.remotePort==0||(s.payloadProfileId!=u"powercomm.point.v1"&&s.payloadProfileId!=u"ev8000.point.v1")||s.maximumDatagramBytes<256||s.maximumDatagramBytes>65507||s.batchWindowMs<0||s.batchWindowMs>1000||s.maximumPointsPerBatch<1||s.maximumPointsPerBatch>512||forwardingUdpAckModeName(s.ackMode).isEmpty()||s.ackTimeoutMs<100||s.ackTimeoutMs>60000||s.maximumRetries<0||s.maximumRetries>10||s.maximumPendingBatches<1||s.maximumPendingBatches>4096)return fail(error,QStringLiteral("UDP发送或队列参数无效"));
            const bool ev=s.payloadProfileId==u"ev8000.point.v1";
            if(ev){if(!s.stationId||!QTimeZone::isTimeZoneIdAvailable(s.timestampZone.toUtf8())||(s.missingSourceTime!=u"reject"&&s.missingSourceTime!=u"sendTime")||s.ackMode!=ForwardingUdpAckMode::None||d.qualityLossPolicy!=ForwardingQualityLossPolicy::AllowWithDiagnostic)return fail(error,QStringLiteral("巡视UDP站号、时区、时标策略或质量确认无效"));}
            else if(s.stationId||!s.timestampZone.isEmpty()||!s.missingSourceTime.isEmpty())return fail(error,QStringLiteral("通用UDP不接受巡视字段"));
        }
        destinations.insert(d.destinationId,&d);
    }
    // Listener ownership is reserved even while disabled; binding Any covers all
    // local interfaces. Acquisition/output cycles need the full runtime source.
    for(qsizetype i=0;i<c.destinations.size();++i)for(qsizetype j=i+1;j<c.destinations.size();++j){const auto&a=c.destinations[i];const auto&b=c.destinations[j];if(a.nodeId.isEmpty()||a.nodeId!=b.nodeId||a.protocol==ForwardingProtocol::UdpSender||b.protocol==ForwardingProtocol::UdpSender)continue;
        const QString aa=a.iec104Server?a.iec104Server->listenAddress:a.modbusTcpServer->listenAddress;const QString ba=b.iec104Server?b.iec104Server->listenAddress:b.modbusTcpServer->listenAddress;
        const auto ap=a.iec104Server?a.iec104Server->port:a.modbusTcpServer->port;const auto bp=b.iec104Server?b.iec104Server->port:b.modbusTcpServer->port;const QHostAddress ah(aa),bh(ba);
        if(ap==bp&&(ah==bh||ah==QHostAddress(QHostAddress::AnyIPv4)||ah==QHostAddress(QHostAddress::AnyIPv6)||bh==QHostAddress(QHostAddress::AnyIPv4)||bh==QHostAddress(QHostAddress::AnyIPv6)))return fail(error,QStringLiteral("同节点转发监听端点冲突"));}
    for(const auto&m:c.mappings){const auto*d=destinations.value(m.destinationId,nullptr);
        if((m.sourceKind!=u"acquired"&&m.sourceKind!=u"calculated")||!isForwardingIdentifier(m.mappingId)||mappingIds.contains(m.mappingId)||!isForwardingIdentifier(m.sourcePointId)||!d||(!statusType(m.expectedPointType)&&m.expectedPointType!=LogicalPointType::Analog&&!(m.expectedPointType==LogicalPointType::Counter&&d->protocol==ForwardingProtocol::Iec104Server&&m.sourceKind==u"acquired"))||forwardingOperationName(m.operation).isEmpty()||!std::isfinite(m.scale)||!std::isfinite(m.offset)
           ||(m.operation==ForwardingOperation::BoolInvert&&m.expectedPointType!=LogicalPointType::SinglePoint)||(m.operation==ForwardingOperation::ScaleOffset&&m.expectedPointType!=LogicalPointType::Analog)
           ||(m.operation!=ForwardingOperation::ScaleOffset&&(m.scale!=1.0||m.offset!=0.0))||!validateAddress(m,*d,error))return fail(error,QStringLiteral("映射身份、类型、参数或协议地址无效"));
        mappingIds.insert(m.mappingId);if(++counts[m.destinationId]>MaximumForwardingMappingsPerDestination)return fail(error,QStringLiteral("单去向映射超过容量上限"));
        QString address=m.destinationId+QLatin1Char('/');if(m.iec104Address)address+=QStringLiteral("iec/%1").arg(m.iec104Address->ioa);else if(m.udpAddress)address+=(m.udpAddress->monitorIndex?QStringLiteral("udp/monitor/%1").arg(*m.udpAddress->monitorIndex):QStringLiteral("udp/key/%1").arg(m.udpAddress->key));else{const auto&a=*m.modbusAddress;for(quint32 offset=a.offset;offset<quint32(a.offset)+a.registerCount;++offset){const auto key=address+QStringLiteral("mb/%1/%2/%3").arg(a.unitId).arg(int(a.table)).arg(offset);if(registers.contains(key))return fail(error,QStringLiteral("Modbus输出寄存器区间重叠"));registers.insert(key);}address.clear();}
        if(!address.isEmpty()){if(addresses.contains(address))return fail(error,QStringLiteral("输出协议地址重复"));addresses.insert(address);}
    }
    QHash<QString,const control::ControlTarget*> points;
    QHash<QString,const control::ControlTarget*> commands;
    if(c.acquisitionControlModes.size()>256)return fail(error,QStringLiteral("采集控制方式超过容量上限"));
    for(auto it=c.acquisitionControlModes.constBegin();it!=c.acquisitionControlModes.constEnd();++it){
        if(!isForwardingIdentifier(it.key())||(it.value()!="direct"&&it.value()!="selectBeforeExecute"))
            return fail(error,QStringLiteral("采集通道或控制方式无效"));
    }
    if(c.controlPoints.size()>control::MaximumForwardControlActions)return fail(error,QStringLiteral("采集控制点超过容量上限"));
    for(const auto &t:c.controlPoints){
        const auto action=control::controlActionName(t.action);
        const bool analog=t.action==control::ControlAction::Setpoint;
        if(t.enabled||!t.approvalRequired||t.configRevision!="forwarding-config-only"||t.executionMode!="protocol"
            ||!isForwardingIdentifier(t.nodeId)||!isForwardingIdentifier(t.pointId)||!isForwardingIdentifier(t.targetBindingId)
            ||!t.permissives.isEmpty()||points.contains(t.targetId)||!t.protocolControl||!t.protocolControl->encoding
            ||(action!="open"&&action!="close"&&action!="setpoint")||!control::validateDeviceOperationTarget(t,error))
            return fail(error,QStringLiteral("采集控制点定义无效或重复"));
        const auto &p=*t.protocolControl;
        const auto configured=c.acquisitionControlModes.value(p.channelId);
        if(!configured.isUndefined()&&(configured=="selectBeforeExecute")!=p.selectBeforeExecute)
            return fail(error,QStringLiteral("控制点执行方式与采集通道设置不一致"));
        const auto &encoding=*p.encoding;
        if(!p.ioa||encoding.scale!="1"||encoding.offset!="0"
            ||(analog?(encoding.typeId!=50||t.parameterType!=control::ControlParameterType::Decimal||!t.feedback
                ||t.operation->unit.isEmpty()||t.operation->step.isEmpty()):
                (encoding.typeId!=45||encoding.value!=(action=="close"?"1":"0")||t.feedback.has_value())))
            return fail(error,QStringLiteral("仅支持单点遥控以及带独立反馈的短浮点遥调"));
        const auto key=p.channelId+QLatin1Char('/')+QString::number(p.ioa)+QLatin1Char('/')+QString::number(encoding.typeId);
        const auto *paired=commands.value(key);
        if(paired&&(paired->action==t.action||analog||paired->equipmentId!=t.equipmentId
            ||paired->pointId!=t.pointId||paired->targetBindingId!=t.targetBindingId))
            return fail(error,QStringLiteral("下游命令地址重复或分合目标不一致"));
        commands.insert(key,&t);points.insert(t.targetId,&t);
        if(commands.size()>control::MaximumForwardControlPoints)return fail(error,QStringLiteral("采集控制点超过容量上限"));
    }
    QSet<QString> controls;
    QHash<QString,const control::ControlTarget*> pairedControls;
    if(c.controlMappings.size()>control::MaximumForwardControlRoutes)return fail(error,QStringLiteral("遥控遥调映射超过容量上限"));
    for(const auto &m:c.controlMappings){
        const auto *d=destinations.value(m.destinationId);
        const auto key=m.destinationId+QLatin1Char('/')+QString::number(m.ioa)+QLatin1Char('/')+m.action;
        const auto *target=points.value(m.targetId);
        if(!d||d->protocol!=ForwardingProtocol::Iec104Server||!target||d->nodeId!=target->nodeId
            ||control::controlActionName(target->action)!=m.action
            ||!m.ioa||m.ioa>0xffffff||(m.action!="open"&&m.action!="close"&&m.action!="setpoint")
            ||controls.contains(key))return fail(error,QStringLiteral("遥控遥调映射的去向、动作或地址无效或重复"));
        const auto address=m.destinationId+QLatin1Char('/')+QString::number(m.ioa)
            +(m.action=="setpoint"?QStringLiteral("/50"):QStringLiteral("/45"));
        const auto *paired=pairedControls.value(address);
        if(paired&&(paired->equipmentId!=target->equipmentId||paired->pointId!=target->pointId
            ||paired->protocolControl->ioa!=target->protocolControl->ioa
            ||paired->protocolControl->channelId!=target->protocolControl->channelId))
            return fail(error,QStringLiteral("同一上级遥控地址的分合动作必须对应同一个下游点"));
        pairedControls.insert(address,target);controls.insert(key);
    }
    if(!validateForwardingIec104Ranges(c,error))return false;
    if(QJsonDocument(forwardingConfigurationToJson(c)).toJson(QJsonDocument::Compact).size()>MaximumForwardingConfigurationBytes)return fail(error,QStringLiteral("转发配置超过容量上限"));return true;
}

bool validateForwardingConfigurationRecord(const ForwardingConfigurationRecord&r,QString*error)
{ForwardingConfiguration c;if(!isForwardingIdentifier(r.projectId)||!isForwardingIdentifier(r.revisionId)||!decodeForwardingConfiguration(r.configurationJson,&c,error)||c.projectId!=r.projectId)return fail(error,QStringLiteral("转发配置记录与工程/修订不一致"));if(!r.sha256.isEmpty()&&r.sha256!=QCryptographicHash::hash(r.configurationJson,QCryptographicHash::Sha256))return fail(error,QStringLiteral("转发配置摘要不一致"));return true;}
bool validateForwardingOperationRecord(const ForwardingOperationRecord&r,QString*error)
{if(!isForwardingIdentifier(r.projectId)||!isForwardingIdentifier(r.revisionId)||!isForwardingIdentifier(r.operationId)||!isForwardingIdentifier(r.actorUserId)||r.requestSha256.size()!=32||r.contentSha256.size()!=32||r.configurationRowVersion==0||r.revisionRowVersion==0||!r.createdAtUtc.isValid()||r.createdAtUtc.offsetFromUtc()!=0)return fail(error,QStringLiteral("转发操作回执无效"));return true;}
QVector<ForwardingSourceReference> forwardingSourceReferences(const ForwardingConfiguration&c)
{QVector<ForwardingSourceReference> out;if(!validateForwardingConfiguration(c))return out;QHash<QString,const ForwardingDestination*> ds;for(const auto&d:c.destinations)ds.insert(d.destinationId,&d);for(const auto&m:c.mappings){const auto*d=ds.value(m.destinationId);out.append({m.mappingId,m.destinationId,d->nodeId,m.sourcePointId,m.expectedPointType,m.enabled&&d->enabled,m.sourceKind});}return out;}
bool validateForwardingSourcePoint(const ForwardingMapping&m,const LogicalPoint&p,QString*error)
{
    if(m.sourcePointId!=p.pointId||m.expectedPointType!=p.type||(!statusType(p.type)&&p.type!=LogicalPointType::Analog&&p.type!=LogicalPointType::Counter))return fail(error,QStringLiteral("源点身份或类型已变化"));
    if(m.sourceKind==u"calculated"){if(!p.iec104Inputs.isEmpty())return fail(error,QStringLiteral("计算源不能拥有协议输入"));return true;}
    bool hasEnabled=false;for(const auto&i:p.iec104Inputs)hasEnabled=hasEnabled||i.enabled;
    for(const auto&i:p.iec104Inputs){if(hasEnabled&&!i.enabled)continue;
        if(p.type==LogicalPointType::SinglePoint&&(i.typeId!=1&&i.typeId!=2&&i.typeId!=30))return fail(error,QStringLiteral("单点输入源类型无效"));
        if(p.type==LogicalPointType::DoublePoint&&(i.typeId!=3&&i.typeId!=4&&i.typeId!=31))return fail(error,QStringLiteral("双点输入源类型无效"));
        if(p.type==LogicalPointType::Counter&&(i.typeId!=15&&i.typeId!=37))return fail(error,QStringLiteral("累计量必须来自 IEC104 TI15/37"));
        if(m.iec104Address&&(m.iec104Address->typeId==31||m.iec104Address->typeId==35||m.iec104Address->typeId==37)&&m.iec104Address->typeId!=i.typeId)
            return fail(error,QStringLiteral("带时标的双点、标度整数和累计量须匹配带 CP56 源类型"));
        if(p.type!=LogicalPointType::Analog)continue;
        if(!realInput(i.typeId)&&!integerInput(i.typeId))return fail(error,QStringLiteral("模拟量输入源类型无效"));
        if(m.operation==ForwardingOperation::ScaleOffset&&!realInput(i.typeId))return fail(error,QStringLiteral("整数模拟量禁止转换为double执行线性变换"));
        if(m.iec104Address&&(((m.iec104Address->typeId==11||m.iec104Address->typeId==35)&&!integerInput(i.typeId))||((m.iec104Address->typeId==13||m.iec104Address->typeId==36)&&!realInput(i.typeId))))return fail(error,QStringLiteral("IEC104输出整数/实数类型族与输入不同"));
        if(m.modbusAddress&&((m.modbusAddress->valueEncoding==ForwardingModbusEncoding::Float64&&!realInput(i.typeId))||(m.modbusAddress->valueEncoding!=ForwardingModbusEncoding::Float64&&!integerInput(i.typeId))))return fail(error,QStringLiteral("Modbus输出整数/实数类型族与输入不同"));
    }return true;
}
QString forwardingRuntimeId(QStringView kind,QStringView projectId,QStringView destinationId,QStringView identity)
{const auto input=QJsonDocument(QJsonArray{kind.toString(),projectId.toString(),destinationId.toString(),identity.toString()}).toJson(QJsonDocument::Compact);return QStringLiteral("fw-%1-%2").arg(kind.toString(),QString::fromLatin1(QCryptographicHash::hash(input,QCryptographicHash::Sha256).toHex().left(40)));}

} // namespace powercommscada::project
