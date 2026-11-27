#include "EngineeringPointFields.h"
#include <QMap>
#include <QSet>
#include <QRegularExpression>
namespace powercommscada::project::engineering_fields {
QString explicitNameUnit(const QString &name, LogicalPointType type) {
    if (type != LogicalPointType::Analog && type != LogicalPointType::Counter) return {};
    if(name.contains(QStringLiteral("告警"))||name.contains(QStringLiteral("动作"))||name.contains(QStringLiteral("开关"))||name.contains(QStringLiteral("功率因数")))return {};
    static const QRegularExpression brackets(QStringLiteral("[（(\\[]([^()（）\\[\\]]+)[）)\\]]"));
    static const QSet<QString> units{QStringLiteral("V"),QStringLiteral("mV"),QStringLiteral("kV"),QStringLiteral("A"),QStringLiteral("mA"),QStringLiteral("kA"),QStringLiteral("W"),QStringLiteral("kW"),QStringLiteral("MW"),QStringLiteral("var"),QStringLiteral("kvar"),QStringLiteral("Mvar"),QStringLiteral("VA"),QStringLiteral("kVA"),QStringLiteral("MVA"),QStringLiteral("Wh"),QStringLiteral("kWh"),QStringLiteral("MWh"),QStringLiteral("Hz"),QStringLiteral("℃"),QStringLiteral("°C"),QStringLiteral("%"),QStringLiteral("Pa"),QStringLiteral("kPa"),QStringLiteral("MPa"),QStringLiteral("Ω"),QStringLiteral("kΩ"),QStringLiteral("MΩ"),QStringLiteral("mm"),QStringLiteral("m"),QStringLiteral("m/s")};
    QSet<QString> found;auto matches=brackets.globalMatch(name);
    while(matches.hasNext()){const auto token=matches.next().captured(1).trimmed();if(units.contains(token))found.insert(token);}
    return found.size()==1?*found.begin():QString{};
}
bool decimal(const QString &v,quint32 maximum,quint32 *out) {
    if(v.isEmpty()||v.size()>10)return false;for(const auto c:v)if(c<'0'||c>'9')return false;
    bool ok=false;const auto n=v.toULongLong(&ok);if(!ok||n>maximum)return false;*out=quint32(n);return true;
}
static const QMap<QString,QStringList> aliases={
    {"sourcePointId",{"sourcepointid","源点编码","测点编码","点编码"}},
    {"pointId",{"pointid","点id","逻辑点id"}},{"name",{"name","pointname","点名","测点名称","点名称",
        "名称","描述","信号描述","信号名称","遥信名称","遥测名称","遥信名","遥测名","遥信量名称","遥测量名称",
        "遥信描述","遥测描述","测点描述","点位名称","点位描述","监控量名称","转发点名称"}},
    {"type",{"type","pointtype","点类型","测点类型","信号类型","监控量类型"}},
    {"ioa",{"ioa","信息体地址","点地址","信息对象地址","104信息对象地址","104信息体地址"}},
    {"typeId",{"typeid","asdu类型","类型标识","类型标识号"}},{"unit",{"unit","单位","工程单位","备注(单位)"}},
    {"equipmentCode",{"equipmentcode","devicecode","设备编码"}},{"equipmentName",{"equipmentname","devicename","设备名称"}},
    {"category",{"category","devicetype","equipmenttype","设备类型","设备类别"}},
    {"propertyCode",{"propertycode","属性编码","测点属性编码"}},
    {"stationCode",{"stationcode","站点编码","站编码"}},{"stationName",{"stationname","站点名称","站名"}},
    {"remoteAddress",{"remoteaddress","ip","装置地址","设备ip"}},{"port",{"port","端口"}},
    {"monitorIndex",{"monitorindex","监控索引","接收端索引","udp索引"}},
    {"commonAddress",{"commonaddress","公共地址"}},{"nodeId",{"nodeid","节点id","节点编码"}}
};

namespace {
QString normalizedHeader(QString header) {
    // Spreadsheet headings commonly wrap or use full-width parentheses. Only
    // normalize headings: source names, units and protocol values stay intact.
    return header.remove(QRegularExpression(QStringLiteral("\\s+")))
        .replace(QChar(0xff08), QChar('(')).replace(QChar(0xff09), QChar(')')).toCaseFolded();
}
}
bool headerMatches(QStringView field,const QString &header){return aliases.value(field.toString()).contains(normalizedHeader(header));}
bool isMonitoringPointTable(const QStringList &headers) {
    QStringList normalized;
    for (const auto &header : headers) normalized.append(normalizedHeader(header));
    return normalized.count(QStringLiteral("设备名称")) == 1
        && normalized.count(QStringLiteral("监控量名称")) == 1
        && normalized.count(QStringLiteral("监控量类型")) == 1
        && (normalized.count(QStringLiteral("104信息对象地址")) + normalized.count(QStringLiteral("104信息体地址"))) == 1;
}
int monitoringReportedNameColumn(const QStringList &headers) {
    int column = -1;
    for (int index = 0; index < headers.size(); ++index) {
        if (normalizedHeader(headers[index]) != QStringLiteral("上报名称")) continue;
        if (column >= 0) return -1;
        column = index;
    }
    return column;
}
bool isProtocolAddressHeader(const QString &header) {
    const auto name = normalizedHeader(header);
    return name == QStringLiteral("信息对象地址") || name == QStringLiteral("104信息对象地址")
        || name == QStringLiteral("104信息体地址");
}
bool isDeviceChannelPointTable(const QStringList &headers) {
    // Only the observed complete templates give 装置ID this meaning.
    const QStringList base{QStringLiteral("序号"),QStringLiteral("装置ID"),QStringLiteral("通道ID"),QStringLiteral("装置名称"),QStringLiteral("通道名称")};
    auto analog=base;analog.append({QStringLiteral("系数"),QStringLiteral("遥测类型"),QStringLiteral("关联信号名称"),QStringLiteral("调度系数")});
    auto single=base;single.append({QStringLiteral("遥信类型"),QStringLiteral("关联信号名称")});
    const auto matches=[&](const QStringList &expected){if(headers.size()!=expected.size())return false;for(int i=0;i<headers.size();++i)if(headers[i].trimmed().compare(expected[i],Qt::CaseInsensitive)!=0)return false;return true;};
    return matches(analog)||matches(single);
}
QJsonObject resolveColumns(const QStringList &headers,QJsonObject mapping,const Issue &issue) {
    for(auto field=aliases.begin();field!=aliases.end();++field) {
        if(mapping.contains(field.key())) {
            if(mapping.value(field.key()).toInt()>=headers.size())issue("MAPPING_OUTSIDE",QStringLiteral("字段映射超过表头宽度"),field.key());
            continue;
        }
        QList<int> matches;
        for(int index=0;index<headers.size();++index)if(headerMatches(field.key(),headers[index]))matches.append(index);
        if(field.key()=="name") {
            const QSet<QString> strong{"name","pointname","点名","测点名称","点名称","监控量名称","转发点名称"};QList<int> preferred;
            for(const auto index:matches)if(strong.contains(normalizedHeader(headers[index])))preferred.append(index);
            if(!preferred.isEmpty())matches=preferred;
        }
        if(matches.size()==1)mapping.insert(field.key(),matches.first());
        else if(matches.size()>1)issue("HEADER_AMBIGUOUS",QStringLiteral("字段 %1 对应多列，请明确选择").arg(field.key()),field.key());
    }
    return mapping;
}
std::optional<LogicalPointType> pointType(const QString &text,quint32 typeId,bool typeIdValid,const Issue &issue) {
    const auto typeText=text.toCaseFolded();LogicalPointType type;
    const auto translated=QMap<QString,QString>{{"遥信","single_point"},{"单点","single_point"},{"bool","single_point"},
        {"双点","double_point"},{"遥测","analog"},{"模拟量","analog"},{"累计量","counter"},{"枚举","enumeration"},{"文本","text"}}.value(typeText,typeText);
    if(translated.isEmpty()) {
        if(typeId==1||typeId==30)type=LogicalPointType::SinglePoint;
        else if(typeId==3||typeId==31)type=LogicalPointType::DoublePoint;
        else if(typeId==15||typeId==37)type=LogicalPointType::Counter;
        else if(QSet<quint32>{9,11,13,34,35,36}.contains(typeId))type=LogicalPointType::Analog;
        else {if(typeIdValid)issue("POINT_TYPE_REQUIRED",QStringLiteral("点语义缺失或不受自动运行模型支持"),"type");return {};}
    } else if(!parseLogicalPointType(translated,&type)){issue("POINT_TYPE_INVALID",QStringLiteral("点类型无法识别，请明确映射"),"type");return {};}
    if(type!=LogicalPointType::SinglePoint&&type!=LogicalPointType::DoublePoint&&type!=LogicalPointType::Analog&&type!=LogicalPointType::Counter)
        issue("POINT_TYPE_UNSUPPORTED",QStringLiteral("当前自动运行模型只支持单点、双点、模拟量及 TI15/TI37 累计量；原语义未转换"),"type");
    return type;
}
}
