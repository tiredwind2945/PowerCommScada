#include "AuxiliaryPointMatching.h"
#include "powercommscada/equipment/CardTemplateCatalog.h"
#include "powercommscada/project/PointNameRecognition.h"
#include <QRegularExpression>
#include <QSet>

namespace powercommscada::project::auxiliary_matching {
namespace {
using namespace control;
using equipment::Equipment;

QString canonical(const QString &value)
{
    return normalizePointName(value).toCaseFolded().remove(' ');
}

QString label(const Equipment &device, const QString &point)
{
    auto suffix = canonical(point);
    const auto prefix = canonical(device.name);
    if (suffix.startsWith(prefix)) suffix.remove(0, prefix.size());
    static const QRegularExpression separator("^[#_:、/·—-]+");
    return suffix.remove(separator);
}

// Only used on newly generated, unedited slots. Never change point identity or units.
QStringList aliases(const QString &type, const QString &role)
{
    static const QHash<QString, QStringList> common{
        {"running", {"运行状态","启停状态","工作状态","运行信号","运行"}},
        {"auto", {"自动模式反馈","自动状态","手自动状态"}},
        {"fault", {"故障","故障信号","故障状态","设备运行异常"}},
        {"roomTemperature", {"室内温度","温度","环境温度"}},
        {"setpoint", {"温度设定","设定温度反馈","目标温度"}},
        {"state", {"开灯状态","照明状态","照明反馈","开关状态"}},
        {"open", {"门开启反馈","开门状态","门状态"}},
        {"level", {"水位","水位值","液位值"}},
        {"high", {"水位高报警"}}, {"low", {"水位低报警"}},
        {"concentration", {"sf6浓度","六氟化硫浓度","sf6"}},
        {"oxygen", {"o2浓度","o2"}},
        {"communicationFault", {"通讯异常报警","通信异常报警","通信中断","通讯中断"}},
        {"p20", {"密度(p20)","密度(p20压力)","sf6气体密度(p20压力)"}},
        {"remote", {"远方反馈","远方模式"}}
    };
    auto result = common.value(role);
    if (type == "pump" && role == "fault") result << "回路状态";
    if (type == "pump" && role == "auto") result << "启动方式";
    if ((type == "light" || type == "sf6") && role == "fault") result << "传感器工作状态";
    if (role == "alarm") {
        if (type == "water") result << "水浸告警" << "漏水报警";
        if (type == "smoke") result << "烟感报警" << "烟雾告警";
        if (type == "manual") result << "手报报警";
        if (type == "infrared") result << "入侵告警";
    }
    return result;
}

std::optional<bool> activeValue(const QString &role, const QString &note, const QString &signal)
{
    static const QHash<QString, QStringList> positive{
        {"running",{"运行","运行中","开机","启动","开"}}, {"state",{"开","开灯","合","开启"}},
        {"open",{"开","开启","开门","未锁"}}, {"auto",{"自动"}}, {"remote",{"远方","远程"}},
        {"fault",{"故障","异常","报警"}}, {"communicationFault",{"报警","中断","异常","故障"}},
        {"armed",{"布防"}}, {"alarm",{"报警","告警","入侵","动作","水浸"}}
    };
    static const QRegularExpression values(R"((?<![0-9])([01])\s*[:=]\s*([\x{3400}-\x{9fff}]+))");
    auto matches = values.globalMatch(note.normalized(QString::NormalizationForm_KC));
    std::optional<bool> result;
    bool described = false;
    while (matches.hasNext()) {
        const auto value = matches.next();
        described = true;
        if (!positive.value(role, {"报警","告警","动作","开","是","投入"}).contains(value.captured(2))) continue;
        if (result.has_value()) return {};
        result = value.captured(1) == "1";
    }
    if (described || signal == "回路状态" || signal == "传感器工作状态" || signal == "启动方式")
        return result;
    return true;
}

bool applyTemplate(Equipment &device, const QHash<QString, QString> &notes)
{
    const auto recognition = recognizePointName(device.name)["device"].toObject();
    if (recognition["status"] != "matched" || device.cardTemplate || device.auxiliaryMonitoring || device.projectTemplate)
        return false;
    auto type = recognition["id"].toString();
    QHash<QString, QString> pointForSlot;
    for (const auto &binding : device.pointBindings) pointForSlot.insert(binding.slotId, binding.pointId);
    QHash<QString, QVector<const equipment::PointSlot *>> slotsByLabel;
    for (const auto &slot : device.pointSlots) {
        const auto name = label(device, slot.name);
        slotsByLabel[name].append(&slot);
        if (type == "level" && slot.unit == "mm" && (name == "液位" || aliases(type,"level").contains(name)))
            type = "levelMm";
        if (type == "gasDensity" && name.contains("p20")) type = "gasP20";
    }
    const auto category = "aux." + type + ".v2";
    const auto definition = equipment::cardTemplateDefinition(category);
    if (definition.isEmpty()) return false;
    equipment::CardTemplateInstance card{type,2,{}};
    for (const auto &v : definition["roles"].toArray()) {
        const auto role = v.toObject();
        const auto id = role["id"].toString();
        auto names = aliases(type, id);
        names.append(canonical(role["name"].toString()));
        names.removeDuplicates();
        QVector<const equipment::PointSlot *> candidates;
        for (const auto &name : names) candidates += slotsByLabel.value(name);
        const auto *slot = candidates.size() == 1 ? candidates.first() : nullptr;
        const bool analog = role["type"] == "analog";
        const auto expected = analog ? equipment::PointSemantic::Analog : equipment::PointSemantic::SinglePoint;
        if (slot && slot->allowedPointTypes == QVector<equipment::PointSemantic>{expected}
            && pointForSlot.contains(slot->slotId) && role["units"].toArray().contains(slot->unit)) {
            std::optional<bool> active;
            if (!analog) active = activeValue(id, notes.value(pointForSlot.value(slot->slotId)), label(device, slot->name));
            if (analog || active.has_value()) {
                card.roles.append({id,slot->slotId,active});
                continue;
            }
        }
        if (role["required"].toBool()) return false;
    }
    auto updated = device;
    updated.cardTemplate = card;
    updated.category = category;
    if (!equipment::validateCardTemplate(updated)) return false;
    device = std::move(updated);
    return true;
}

struct Source {
    const Equipment *device;
    const LogicalPoint *point;
    QString binding;
};
using SourceIndex = QHash<QPair<QString,QString>,QVector<Source>>;

void indexDevice(SourceIndex &index, const Equipment &device, const QMap<QString,LogicalPoint> &points)
{
    for (const auto &binding : device.pointBindings) {
        const auto point = points.constFind(binding.pointId);
        if (point == points.cend()) continue;
        for (const auto &input : point->iec104Inputs) {
            if (!input.enabled) continue;
            const Source source{&device,&point.value(),input.bindingId};
            index[{input.channelId,canonical(device.name)}].append(source);
            const auto name = canonical(point->name);
            if (name.startsWith("防盗报警主机_") && name.endsWith("_全站撤/布防状态"))
                index[{input.channelId,"防盗报警主机_全站"}].append(source);
        }
    }
}

struct Action {
    ControlAction action;
    QString name, wire;
};

QVector<ControlChoice> choices(const QString &note)
{
    static const QRegularExpression pair(R"(([\x{3400}-\x{9fff}a-zA-Z]+)\s*[:=]\s*(-?[0-9]+))");
    auto matches = pair.globalMatch(note.normalized(QString::NormalizationForm_KC));
    QVector<ControlChoice> result;
    QSet<QString> labels, values;
    while (matches.hasNext()) {
        const auto match = matches.next();
        const auto name = match.captured(1), value = match.captured(2);
        if (labels.contains(name) || values.contains(value) || result.size() >= 32) return {};
        result.append({"v" + value, name, value});
        labels.insert(name);
        values.insert(value);
    }
    return result;
}

bool configureAdjustment(const QString &action, const Output &output, QStringList &signalNames, ControlTarget &target)
{
    const auto options = choices(output.note);
    if (action == "工作模式" || action == "模式设定" || action == "运行模式" || action == "模式") {
        signalNames = {"工作模式","运行模式","模式反馈","模式"};
    } else if (action == "风速设定" || action == "速度设定" || action == "风速") {
        signalNames = {"风速","速度","风速设定","设定风速","风速反馈"};
    } else if (action == "温度设定" || action == "设定温度" || action == "温度设定值" || action == "目标温度") {
        signalNames = {"设定温度","温度设定","设定温度反馈","目标温度","温度设定值"};
    } else {
        signalNames = {action, action+"反馈"};
    }
    if (options.size() >= 2) {
        target.operation->choices = options;
        target.action = ControlAction::Mode;
        target.parameterType = ControlParameterType::Enumeration;
        return true;
    }
    static const QRegularExpression range(R"((-?[0-9]+(?:\.[0-9]+)?)\s*(?:到|至|~|～|—|-)\s*(-?[0-9]+(?:\.[0-9]+)?))");
    const auto match = range.match(output.note.normalized(QString::NormalizationForm_KC));
    if (!match.hasMatch()) return false;
    target.action = ControlAction::Setpoint;
    target.parameterType = ControlParameterType::Decimal;
    target.minimum = match.captured(1);
    target.maximum = match.captured(2);
    return true;
}

QVector<Action> discrete(const QString &verb, const QString &note, QStringList &signalNames)
{
    using A = ControlAction;
    Action on{A::Start,"启动",{}}, off{A::Stop,"停止",{}};
    bool negative = false;
    if (QStringList{"开灯","关灯","照明控制","灯光控制","开关灯"}.contains(verb)) {
        signalNames = {"开灯状态","照明开关反馈","照明反馈","照明状态","开关状态"};
        on = {A::Close,"开灯",{}}; off = {A::Open,"关灯",{}};
        negative = verb == "关灯";
    } else if (QStringList{"开门","关门","门禁控制","开关门"}.contains(verb)) {
        signalNames = {"开门状态","门开启","门开启反馈","门状态"};
        on = {A::Open,"开门",{}}; off = {A::Close,"关门",{}};
        negative = verb == "关门";
    } else if (verb == "撤/布防" || verb == "布撤防" || verb == "撤布防") {
        signalNames = {"全站撤/布防状态","撤布防状态","布防状态"};
        on = {A::Start,"布防",{}}; off = {A::Stop,"撤防",{}};
    } else if (QStringList{"启动","停止","开机","关机","启停","启停控制","启动控制","开关机","开关机控制","开关控制"}.contains(verb)) {
        signalNames = {"运行状态","工作状态","运行反馈","启停状态","运行信号","运行"};
        negative = verb == "停止" || verb == "关机";
    } else return {};
    static const QRegularExpression pair(R"((?<![0-9])([0-9]+)\s*[:=]\s*([\x{3400}-\x{9fff}]+))");
    auto values = pair.globalMatch(note.normalized(QString::NormalizationForm_KC));
    while (values.hasNext()) {
        const auto pairValue = values.next();
        const auto key = pairValue.captured(2);
        auto *action = QStringList{on.name,"开","开启","开机","启动","运行"}.contains(key) ? &on
            : QStringList{off.name,"关","关闭","关机","停止","停机"}.contains(key) ? &off : nullptr;
        if (!action) continue;
        if (!action->wire.isEmpty()) return {};
        action->wire = pairValue.captured(1);
    }
    if (!on.wire.isEmpty() && !off.wire.isEmpty()) {
        if (on.wire == off.wire) return {};
        return {on,off};
    }
    if (negative || QStringList{"开机","启动","开门","开灯"}.contains(verb))
        return {negative ? off : on};
    return {};
}

void explicitProtocol(ControlTarget &target, const Output &output, const Channel &channel, const QString &wire)
{
    bool ok = false;
    const auto address = output.ioa.toInt(&ok);
    const auto type = output.type.toInt();
    if (!ok || address < 0 || address > 0xffffff || !channel.iec104Client) return;
    if (output.adjustment ? type < 48 || type > 50 : (type != 45 && type != 46) || wire.isEmpty()) return;
    const auto source = !output.adjustment ? "fixed" : target.action == ControlAction::Mode ? "choice" : "parameter";
    target.protocolControl = ControlProtocol{channel.channelId,channel.iec104Client->commonAddress,address,
        false,ControlEncoding{type,source,wire,"1","0"},true};
    if (!validateControlTarget(target)) target.protocolControl.reset();
}

QVector<ControlTarget> match(const Output &output, const SourceIndex &index, const Channel &channel)
{
    const auto name = canonical(output.name);
    static const QRegularExpression separator("[_:-]");
    const auto split = name.lastIndexOf(separator);
    if (split < 1) return {};
    const auto verb = name.mid(split+1);
    const auto sources = index.constFind({output.channel,name.left(split)});
    if (sources == index.cend() || sources->isEmpty()) return {};
    // Identically named devices in different stations must never be disambiguated by point order.
    if (sources->first().device != sources->last().device) return {};
    ControlTarget target;
    target.configRevision = channel.revisionId;
    target.nodeId = channel.nodeId;
    target.executionMode = "protocol";
    target.enabled = false;
    target.approvalRequired = true;
    target.operation.emplace();
    QStringList signalNames;
    QVector<Action> actions;
    if (output.adjustment) {
        if (!configureAdjustment(verb,output,signalNames,target)) return {};
        actions.append({target.action,verb,{}});
    } else actions = discrete(verb,output.note,signalNames);
    for (const auto &source : *sources) {
        if (source.point->type != (output.adjustment ? LogicalPointType::Analog : LogicalPointType::SinglePoint)
            || !signalNames.contains(label(*source.device,source.point->name))) continue;
        if (!target.pointId.isEmpty()) return {};
        target.equipmentId = source.device->equipmentId;
        target.pointId = source.point->pointId;
        target.targetBindingId = source.binding;
        if (target.action == ControlAction::Setpoint) target.operation->unit = source.point->unit;
    }
    if (target.pointId.isEmpty()) return {};
    QVector<ControlTarget> result;
    for (const auto &action : actions) {
        target.action = action.action;
        target.targetId = "auto-" + QString::fromLatin1(engineeringDigest({{"channel",output.channel},
            {"sheet",output.sheet},{"number",output.number},{"action",controlActionName(action.action)}}).left(40));
        target.operation->name = QStringLiteral("%1 %2 · %3  %4").arg(output.sheet,output.number,action.name,output.note)
            .simplified().left(80).trimmed();
        explicitProtocol(target,output,channel,action.wire);
        if (!validateControlTarget(target)) return {};
        result.append(target);
    }
    return result;
}
} // namespace

void completeGroup(QJsonObject &structure, const QString &name)
{
    // A host and a site-wide arm state can carry different location prefixes.
    static const QRegularExpression security(R"(^(防盗报警主机[0-9]*_[^_]+)_(?:全站撤/布防状态|撤布防状态|通信中断|故障状态)$)");
    const auto host = security.match(normalizePointName(name));
    if (host.hasMatch())
        structure = {{"automatic",true},{"module","security"},{"deviceId","alarmHost"},
                     {"groupName",host.captured(1)},{"ruleId","structure.securityHost"}};
}

bool SheetReader::append(const QString &channel, const QString &sheet, const QStringList &cells, int row,
                         QVector<Output> &outputs)
{
    const bool adjusting = sheet.trimmed().startsWith("遥调");
    const QStringList names{adjusting ? "遥调描述" : "遥控描述",adjusting ? "遥调名称" : "遥控名称","名称","点名","点名称","描述","测点名称","信号名称"};
    if (headers.isEmpty()) {
        for (const auto &value : cells) {
            if (!names.contains(value.simplified().remove(' '))) continue;
            for (const auto &header : cells) headers.append(header.simplified().remove(' ').toLower());
            break;
        }
        return row < 20 || !headers.isEmpty();
    }
    const auto field = [&](const QStringList &keys) {
        for (const auto &key : keys) {
            const auto column = headers.indexOf(key);
            if (column >= 0 && headers.lastIndexOf(key) == column) return cells.value(column).trimmed();
        }
        return QString{};
    };
    const auto name = field(names);
    if (name.isEmpty() || name.startsWith("备用") || name == "预留") return true;
    const auto ioa = field({"ioa","命令ioa","信息体地址","命令地址"});
    auto number = field({"点号","序号","编号","点编号"});
    if (number.isEmpty()) number = ioa.isEmpty() ? QStringLiteral("行%1").arg(row) : "IOA"+ioa;
    if (number.size() > 32 || name.size() > 200 || outputs.size() >= MaximumDeviceOperationTargets) return false;
    outputs.append({channel,sheet.trimmed(),number,name,field({"备注","取值说明","说明","取值"}).left(512),
                    ioa,field({"typeid","类型标识","ti"}),adjusting});
    return true;
}

void associate(EngineeringProjection &projection, const QSet<QString> &newDevices,
               const QMap<QString,LogicalPoint> &points, const QMap<QString,Channel> &channels,
               const QHash<QString,QString> &notes, const QVector<Output> &outputs, QJsonArray &warnings)
{
    SourceIndex index;
    int cards = 0;
    for (auto &device : projection.directory.equipment) {
        if (!newDevices.contains(device.equipmentId)) continue;
        if (applyTemplate(device,notes)) ++cards;
        if (!outputs.isEmpty()) indexDevice(index,device,points);
    }
    if (cards) warnings.append(QJsonObject{{"code","AUXILIARY_CARD_MATCHED"},
        {"message",QStringLiteral("已自动匹配 %1 台设备的监测模板。").arg(cards)}});
    if (outputs.isEmpty()) return;
    QHash<QString,int> occurrences;
    const auto key = [](const Output &o) { return o.channel + "/" + (o.adjustment ? "yt/" : "yk/") + o.number; };
    for (const auto &output : outputs) ++occurrences[key(output)];
    int controls = 0, adjustments = 0;
    QSet<QString> equipment;
    QStringList unresolved;
    for (const auto &output : outputs) {
        const auto targets = occurrences.value(key(output)) == 1
            ? match(output,index,channels.value(output.channel)) : QVector<ControlTarget>{};
        if (targets.isEmpty() || projection.importedControls.size()+targets.size() > MaximumDeviceOperationTargets
            || (equipment.size() >= MaximumDeviceOperationEquipment && !equipment.contains(targets.first().equipmentId))) {
            if (unresolved.size() < 20) unresolved << output.sheet+output.number+" "+output.name;
            continue;
        }
        equipment.insert(targets.first().equipmentId);
        projection.importedControls += targets;
        if (output.adjustment) ++adjustments; else ++controls;
    }
    warnings.append(QJsonObject{{"code","AUXILIARY_CONTROL_MATCH"},
        {"message",QStringLiteral("已关联遥控 %1 点、遥调 %2 点，共 %3 个动作，均未启用。命令地址和独立反馈需核对。")
            .arg(controls).arg(adjustments).arg(projection.importedControls.size())}});
    if (!unresolved.isEmpty()) warnings.append(QJsonObject{{"code","AUXILIARY_CONTROL_REVIEW"},
        {"message",QStringLiteral("%1 点未关联，请核对设备、回路及取值说明（最多显示 20 点） %2")
            .arg(outputs.size()-controls-adjustments).arg(unresolved.join("；"))}});
}
}
