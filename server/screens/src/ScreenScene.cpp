#include "powercommscada/screens/ScreenScene.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QHash>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

#include <cmath>

namespace powercommscada::screens {
namespace {
bool fail(QStringView message, QString *error)
{
    if (error) *error = message.toString();
    return false;
}

bool fields(const QJsonObject &object, const QSet<QString> &required,
            const QSet<QString> &optional = {})
{
    for (const auto &key : required)
        if (!object.contains(key)) return false;
    for (auto it = object.begin(); it != object.end(); ++it)
        if (!required.contains(it.key()) && !optional.contains(it.key())) return false;
    return true;
}

bool number(const QJsonValue &value, double minimum, double maximum,
            bool integer = false)
{
    if (!value.isDouble()) return false;
    const double numeric = value.toDouble();
    return std::isfinite(numeric) && numeric >= minimum && numeric <= maximum
        && (!integer || numeric == std::floor(numeric));
}

bool text(const QJsonValue &value, qsizetype maximum, bool nonempty = false)
{
    return value.isString() && value.toString().size() <= maximum
        && (!nonempty || !value.toString().trimmed().isEmpty());
}

bool id(const QJsonValue &value)
{
    return value.isString() && isScreenIdentifier(value.toString());
}

bool color(const QJsonValue &value, bool allowNone = false)
{
    static const QRegularExpression pattern(QStringLiteral("^#[0-9a-fA-F]{6}$"));
    return value.isString() && (pattern.match(value.toString()).hasMatch()
        || (allowNone && value.toString() == QStringLiteral("none")));
}

quint32 bigEndian(const QByteArray &bytes, qsizetype at, qsizetype size)
{
    quint32 value = 0;
    for (qsizetype index = 0; index < size; ++index)
        value = (value << 8) | static_cast<unsigned char>(bytes.at(at + index));
    return value;
}

bool rasterDimensionsValid(const QByteArray &bytes, bool png)
{
    const auto dimensionsAllowed = [](quint32 width, quint32 height) {
        return width > 0 && height > 0 && width <= 4096 && height <= 4096
            && quint64(width) * height <= 16 * 1024 * 1024;
    };
    if (png) {
        if (bytes.size() < 33 || bigEndian(bytes, 8, 4) != 13) return false;
        return dimensionsAllowed(bigEndian(bytes, 16, 4), bigEndian(bytes, 20, 4));
    }
    // JPEG frame headers precede entropy-coded scan data. Walk only bounded
    // header segments; never decompress pixels in the server request worker.
    qsizetype at = 2;
    while (at + 4 <= bytes.size()) {
        if (static_cast<unsigned char>(bytes.at(at++)) != 0xff) return false;
        while (at < bytes.size() && static_cast<unsigned char>(bytes.at(at)) == 0xff) ++at;
        if (at >= bytes.size()) return false;
        const auto marker = static_cast<unsigned char>(bytes.at(at++));
        if (marker == 0xd9 || marker == 0xda || marker == 0x00) return false;
        if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7)) continue;
        if (at + 2 > bytes.size()) return false;
        const auto length = qsizetype(bigEndian(bytes, at, 2));
        if (length < 2 || at + length > bytes.size()) return false;
        if ((marker >= 0xc0 && marker <= 0xc3) || (marker >= 0xc5 && marker <= 0xc7)
            || (marker >= 0xc9 && marker <= 0xcb) || (marker >= 0xcd && marker <= 0xcf)) {
            if (length < 8) return false;
            return dimensionsAllowed(bigEndian(bytes, at + 5, 2), bigEndian(bytes, at + 3, 2));
        }
        at += length;
    }
    return false;
}

bool bindingValid(const QJsonObject &binding)
{
    static const QSet<QString> meanings{QStringLiteral("open"), QStringLiteral("closed"),
        QStringLiteral("intermediate"), QStringLiteral("invalid"), QStringLiteral("earthed"),
        QStringLiteral("rackedIn"), QStringLiteral("rackedOut"), QStringLiteral("test"),
        QStringLiteral("active"), QStringLiteral("inactive")};
    if (!fields(binding, {QStringLiteral("pointId"), QStringLiteral("nodeId"),
            QStringLiteral("property"), QStringLiteral("unit"),
            QStringLiteral("decimals"), QStringLiteral("states")})
        || !id(binding.value("pointId")) || !id(binding.value("nodeId"))
        || (binding.value("property") != QStringLiteral("value")
            && binding.value("property") != QStringLiteral("state"))
        || !text(binding.value("unit"), 32)
        || !number(binding.value("decimals"), 0, 6, true)
        || !binding.value("states").isArray()) return false;
    const auto states = binding.value("states").toArray();
    if (states.size() > 32) return false;
    QSet<QString> values;
    for (const auto &value : states) {
        if (!value.isObject()) return false;
        const auto state = value.toObject();
        if (!fields(state, {QStringLiteral("value"), QStringLiteral("color"),
                QStringLiteral("label")}, {QStringLiteral("meaning")})
            || (state.contains("meaning") && (!state.value("meaning").isString()
                || !meanings.contains(state.value("meaning").toString())))
            || !text(state.value("value"), 128)
            || !color(state.value("color")) || !text(state.value("label"), 512)
            || values.contains(state.value("value").toString())) return false;
        values.insert(state.value("value").toString());
    }
    return true;
}

bool statusBindingsValid(const QJsonObject &bindings)
{
    static const QSet<QString> keys{QStringLiteral("racking"), QStringLiteral("earthing"),
        QStringLiteral("trip"), QStringLiteral("storedEnergy"), QStringLiteral("local"),
        QStringLiteral("blocked"), QStringLiteral("maintenance"), QStringLiteral("alarm")};
    if (bindings.size() > 8 || !fields(bindings, {}, keys)) return false;
    for (auto it = bindings.begin(); it != bindings.end(); ++it) {
        if (!it.value().isObject()) return false;
        const auto binding = it.value().toObject();
        if (binding.value("property") != QStringLiteral("state") || !bindingValid(binding)) return false;
    }
    return true;
}

bool bindingSlotValid(const QJsonObject &slot)
{
    return fields(slot, {QStringLiteral("key"), QStringLiteral("label"),
            QStringLiteral("property"), QStringLiteral("unit"), QStringLiteral("decimals")})
        && id(slot.value("key")) && text(slot.value("label"), 128, true)
        && (slot.value("property") == QStringLiteral("value")
            || slot.value("property") == QStringLiteral("state"))
        && text(slot.value("unit"), 32) && number(slot.value("decimals"), 0, 6, true);
}

bool fillGradientValid(const QJsonValue &value)
{
    if (!value.isObject()) return false;
    const auto gradient = value.toObject();
    static const QSet<QString> directions{QStringLiteral("vertical"),
        QStringLiteral("horizontal"), QStringLiteral("diagonal")};
    return fields(gradient, {QStringLiteral("direction"), QStringLiteral("from"), QStringLiteral("to")})
        && gradient.value("direction").isString()
        && directions.contains(gradient.value("direction").toString())
        && color(gradient.value("from")) && color(gradient.value("to"));
}

bool navigationValid(const QJsonValue &value, const QJsonArray &elements, QString *error)
{
    if (!value.isObject()) return fail(u"画面导航必须为对象", error);
    const auto navigation = value.toObject();
    if (!fields(navigation, {QStringLiteral("placement"), QStringLiteral("groupId")})
        || navigation.value("placement") != QStringLiteral("bottom")
        || !id(navigation.value("groupId")))
        return fail(u"画面导航位置、分组标识或字段无效", error);
    const auto groupId = navigation.value("groupId").toString();
    QSet<QString> targets;
    QSet<QString> labeledTargets;
    bool groupFound = false;
    for (const auto &item : elements) {
        const auto element = item.toObject();
        if (element.value("groupId").toString() != groupId) continue;
        groupFound = true;
        const auto kind = element.value("kind").toString();
        if ((kind != QStringLiteral("rectangle") && kind != QStringLiteral("text"))
            || !id(element.value("linkScreenId")) || element.contains("binding")
            || element.contains("statusBindings") || element.contains("bindingSlot"))
            return fail(u"画面导航组只允许带画面跳转且无点位或插槽绑定的矩形与文字", error);
        const auto target = element.value("linkScreenId").toString();
        targets.insert(target);
        if (targets.size() > 32) return fail(u"画面导航目标超过 32 个上限", error);
        if (kind == QStringLiteral("text")) {
            if (!text(element.value("text"), 64, true) || labeledTargets.contains(target))
                return fail(u"每个画面导航目标必须有唯一的 1～64 字符文字标签", error);
            labeledTargets.insert(target);
        }
    }
    if (!groupFound || targets != labeledTargets)
        return fail(u"画面导航组不存在或目标缺少文字标签", error);
    return true;
}

bool displayRangeValid(const QJsonObject &range)
{
    return fields(range, {QStringLiteral("minimum"), QStringLiteral("maximum")})
        && number(range.value("minimum"), -1e12, 1e12)
        && number(range.value("maximum"), -1e12, 1e12)
        && range.value("minimum").toDouble() < range.value("maximum").toDouble();
}

bool flowValid(const QJsonObject &flow)
{
    static const QSet<QString> modes{QStringLiteral("forward"), QStringLiteral("reverse"),
        QStringLiteral("both"), QStringLiteral("value")};
    return fields(flow, {QStringLiteral("mode"), QStringLiteral("animated")})
        && flow.value("mode").isString() && modes.contains(flow.value("mode").toString())
        && flow.value("animated").isBool();
}

bool arcValid(const QJsonObject &arc)
{
    return fields(arc, {QStringLiteral("startAngle"), QStringLiteral("spanAngle")})
        && number(arc.value("startAngle"), 0, 360)
        && number(arc.value("spanAngle"), -360, 360)
        && arc.value("spanAngle").toDouble() != 0;
}

bool displayZonesValid(const QJsonObject &zones, const QJsonObject &range)
{
    return fields(zones, {QStringLiteral("warning"), QStringLiteral("danger")})
        && number(zones.value("warning"), -1e12, 1e12)
        && number(zones.value("danger"), -1e12, 1e12)
        && range.value("minimum").toDouble() <= zones.value("warning").toDouble()
        && zones.value("warning").toDouble() < zones.value("danger").toDouble()
        && zones.value("danger").toDouble() <= range.value("maximum").toDouble();
}

bool resourcesValid(const QJsonArray &resources, QSet<QString> *resourceIds,
                    qsizetype *resourceBytes, QString *error)
{
    if (resources.size() > 16) return fail(u"画面资源超过 16 个上限", error);
    resourceIds->clear();
    static const QRegularExpression digestPattern(QStringLiteral("^[0-9a-f]{64}$"));
    for (const auto &value : resources) {
        if (!value.isObject()) return fail(u"资源必须为对象", error);
        const auto resource = value.toObject();
        const auto resourceId = resource.value("id").toString();
        if (!fields(resource, {QStringLiteral("id"), QStringLiteral("mediaType"),
                QStringLiteral("sha256"), QStringLiteral("dataBase64")})
            || !id(resource.value("id")) || resourceIds->contains(resourceId)
            || !resource.value("sha256").isString()
            || !digestPattern.match(resource.value("sha256").toString()).hasMatch()
            || !text(resource.value("dataBase64"), 699052, true)
            || (resource.value("mediaType") != QStringLiteral("image/png")
                && resource.value("mediaType") != QStringLiteral("image/jpeg")))
            return fail(u"资源字段、标识或媒体类型无效", error);
        const auto encoded = resource.value("dataBase64").toString().toLatin1();
        const auto bytes = QByteArray::fromBase64(encoded, QByteArray::AbortOnBase64DecodingErrors);
        if (bytes.isEmpty() || bytes.size() > MaximumScreenResourceBytes
            || bytes.toBase64() != encoded
            || QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex())
                != resource.value("sha256").toString())
            return fail(u"资源内容、大小或 SHA-256 摘要无效", error);
        const bool png = resource.value("mediaType") == QStringLiteral("image/png");
        if ((png && (bytes.size() < 24 || !bytes.startsWith(QByteArray::fromHex("89504e470d0a1a0a"))
                    || bytes.mid(12, 4) != QByteArrayLiteral("IHDR")))
            || (!png && (bytes.size() < 4 || !bytes.startsWith(QByteArray::fromHex("ffd8ff"))
                         || !bytes.endsWith(QByteArray::fromHex("ffd9")))))
            return fail(u"资源文件标识与 PNG/JPEG 媒体类型不一致", error);
        if (!rasterDimensionsValid(bytes, png))
            return fail(u"位图头部无效或尺寸超过 4096 × 4096 上限", error);
        *resourceBytes += bytes.size();
        if (*resourceBytes > MaximumScreenSceneBytes)
            return fail(u"画面及组件的资源合计超过 2 MiB 上限", error);
        resourceIds->insert(resourceId);
    }
    return true;
}

bool elementsValid(const QJsonArray &elements, const QSet<QString> &resourceIds,
                   qsizetype maximumElements, bool component, QString *error)
{
    if (elements.size() > maximumElements || (component && elements.isEmpty()))
        return fail(u"画面或组件图元数量超过限制，组件至少包含一个图元", error);
    static const QSet<QString> kinds{QStringLiteral("rectangle"), QStringLiteral("ellipse"),
        QStringLiteral("text"), QStringLiteral("value"), QStringLiteral("breaker"),
        QStringLiteral("disconnector"), QStringLiteral("transformer"), QStringLiteral("busbar"),
        QStringLiteral("ground"), QStringLiteral("generator"), QStringLiteral("motor"),
        QStringLiteral("earthingSwitch"), QStringLiteral("loadSwitch"), QStringLiteral("fuse"),
        QStringLiteral("currentTransformer"), QStringLiteral("voltageTransformer"),
        QStringLiteral("threeWindingTransformer"), QStringLiteral("capacitor"),
        QStringLiteral("reactor"), QStringLiteral("surgeArrester"), QStringLiteral("battery"),
        QStringLiteral("acSource"), QStringLiteral("dcSource"), QStringLiteral("relay"),
        QStringLiteral("terminal"),
        QStringLiteral("drawiconSwitch"), QStringLiteral("drawiconDisconnector"),
        QStringLiteral("drawiconEarthSwitch"), QStringLiteral("drawiconTruckSwitch"),
        QStringLiteral("drawiconBusTieSwitch"), QStringLiteral("drawiconYY"),
        QStringLiteral("drawiconYD"), QStringLiteral("drawiconDD"), QStringLiteral("drawiconYYD"),
        QStringLiteral("drawiconAutotransformer"), QStringLiteral("drawiconPT1"),
        QStringLiteral("drawiconPT5"), QStringLiteral("drawiconCapacitorStar"),
        QStringLiteral("drawiconCapacitorDelta"), QStringLiteral("drawiconSeriesCapacitor"),
        QStringLiteral("drawiconSeriesReactor"), QStringLiteral("drawiconArcSuppressionCoil"),
        QStringLiteral("drawiconLoad"),
        QStringLiteral("isoPowerTransformer"), QStringLiteral("isoDryTransformer"),
        QStringLiteral("isoStationTransformer"), QStringLiteral("isoCircuitBreaker"),
        QStringLiteral("isoDisconnector"), QStringLiteral("isoEarthingSwitch"),
        QStringLiteral("isoCurrentTransformer"), QStringLiteral("isoVoltageTransformer"),
        QStringLiteral("isoCvt"), QStringLiteral("isoSurgeArrester"),
        QStringLiteral("isoInsulator"), QStringLiteral("isoCapacitorBank"),
        QStringLiteral("isoReactor"), QStringLiteral("isoArcSuppressionCoil"),
        QStringLiteral("isoGisBay"), QStringLiteral("isoBusDuct"),
        QStringLiteral("isoSwitchgear"), QStringLiteral("isoRingMainUnit"),
        QStringLiteral("isoLowVoltageCabinet"), QStringLiteral("isoProtectionPanel"),
        QStringLiteral("isoControlPanel"), QStringLiteral("isoDcCharger"),
        QStringLiteral("isoBatteryBank"), QStringLiteral("isoUps"),
        QStringLiteral("isoCommunicationCabinet"), QStringLiteral("isoCoolingFan"),
        QStringLiteral("isoWaterPump"), QStringLiteral("isoAirConditioner"),
        QStringLiteral("isoDieselGenerator"), QStringLiteral("isoWaterTank"),
        QStringLiteral("isoValve"), QStringLiteral("isoCamera"),
        QStringLiteral("isoFireCabinet"), QStringLiteral("isoLightingPole"),
        QStringLiteral("isoDoor"), QStringLiteral("isoBuilding"),
        QStringLiteral("isoFence"), QStringLiteral("isoCableTrench"),
        QStringLiteral("isoGantry"), QStringLiteral("isoOilPit"),
        QStringLiteral("indicator"), QStringLiteral("wire"), QStringLiteral("image"),
        QStringLiteral("bar"), QStringLiteral("gauge"), QStringLiteral("trend"),
        QStringLiteral("arrowLine"), QStringLiteral("flowLine"),
        QStringLiteral("tagMaintenance"), QStringLiteral("tagGrounded"),
        QStringLiteral("tagBlocked"), QStringLiteral("tagLocal"),
        QStringLiteral("tagRemote"), QStringLiteral("tagWarning"),
        QStringLiteral("thermometer"), QStringLiteral("liquidLevel"),
        QStringLiteral("dialGauge"), QStringLiteral("comparisonColumn"),
        QStringLiteral("feederLine"), QStringLiteral("tieLine"),
        QStringLiteral("stationNode"), QStringLiteral("deviceNode"),
        QStringLiteral("bayNode"), QStringLiteral("polygon"),
        QStringLiteral("arc"), QStringLiteral("roundRectangle"),
        QStringLiteral("scClimateSensor"), QStringLiteral("scWaterLeak"), QStringLiteral("scSf6Sensor"),
        QStringLiteral("scOxygenSensor"), QStringLiteral("scHydrogenSensor"), QStringLiteral("scWindSensor"),
        QStringLiteral("scRainSensor"), QStringLiteral("scOilLeak"), QStringLiteral("scPressureSensor"),
        QStringLiteral("scSmokeDetector"), QStringLiteral("scHeatDetector"), QStringLiteral("scFlameDetector"),
        QStringLiteral("scAspiratingDetector"), QStringLiteral("scManualCallPoint"), QStringLiteral("scSounderBeacon"),
        QStringLiteral("scFirePanel"), QStringLiteral("scFireZone"), QStringLiteral("scDoorContact"),
        QStringLiteral("scCardReader"), QStringLiteral("scInfraredBeam"), QStringLiteral("scMotionDetector"),
        QStringLiteral("scFenceDetector"), QStringLiteral("scPanicButton"), QStringLiteral("scCamera"),
        QStringLiteral("scWithdrawableBreaker"), QStringLiteral("scThreePositionSwitch"), QStringLiteral("scTapChanger"),
        QStringLiteral("scBatteryCell"), QStringLiteral("scRectifier"), QStringLiteral("scInverter"),
        QStringLiteral("scStaticBypass"), QStringLiteral("scAts"), QStringLiteral("scSts"),
        QStringLiteral("scInsulationMonitor"), QStringLiteral("scDcBranchMonitor"), QStringLiteral("scGasRelay"),
        QStringLiteral("scPressureRelief"), QStringLiteral("scCoolingGroup"), QStringLiteral("scDgaMonitor"),
        QStringLiteral("scPartialDischarge"), QStringLiteral("scBushingMonitor"), QStringLiteral("scCoreGroundMonitor"),
        QStringLiteral("scSurgeCounter"), QStringLiteral("scProtectionIed"), QStringLiteral("scMergingUnit"),
        QStringLiteral("scSmartTerminal"), QStringLiteral("scProcessSwitch"), QStringLiteral("scTimeClock"),
        QStringLiteral("scGateway"), QStringLiteral("scServer"), QStringLiteral("scPmu"),
        QStringLiteral("scSoftPlate"), QStringLiteral("scFiberPort"), QStringLiteral("scPump"),
        QStringLiteral("scFan"), QStringLiteral("scValve"), QStringLiteral("scDamper"),
        QStringLiteral("scAirFilter"), QStringLiteral("scDehumidifier"), QStringLiteral("scHeater"),
        QStringLiteral("scHeatExchanger")};
    QSet<QString> elementIds;
    QHash<QString, QJsonObject> slotMetadata;
    for (const auto &value : elements) {
        if (!value.isObject()) return fail(u"图元必须为对象", error);
        const auto element = value.toObject();
        const auto elementId = element.value("id").toString();
        const auto kind = element.value("kind").toString();
        if (component && (element.contains("binding") || element.contains("statusBindings")
                || element.contains("linkScreenId") || element.contains("equipmentId")))
            return fail(u"组件模板不得包含实际点位绑定或画面跳转", error);
        if (!fields(element, {QStringLiteral("id"), QStringLiteral("kind"), QStringLiteral("x"),
                QStringLiteral("y"), QStringLiteral("width"), QStringLiteral("height"),
                QStringLiteral("rotation"), QStringLiteral("layer"), QStringLiteral("templateVersion"),
                QStringLiteral("stroke"), QStringLiteral("fill"), QStringLiteral("strokeWidth"),
                QStringLiteral("text")}, {QStringLiteral("groupId"), QStringLiteral("linkScreenId"),
                QStringLiteral("binding"), QStringLiteral("statusBindings"), QStringLiteral("points"), QStringLiteral("resourceId"),
                QStringLiteral("bindingSlot"), QStringLiteral("range"),
                QStringLiteral("flow"), QStringLiteral("zones"), QStringLiteral("arc"),
                QStringLiteral("cornerRadius"), QStringLiteral("fillGradient"), QStringLiteral("equipmentId"), QStringLiteral("placementStatus")})
            || !id(element.value("id")) || elementIds.contains(elementId)
            || !element.value("kind").isString() || !kinds.contains(kind)
            || !number(element.value("x"), -100000, 100000)
            || !number(element.value("y"), -100000, 100000)
            || !number(element.value("width"), 1, 10000)
            || !number(element.value("height"), 1, 10000)
            || !number(element.value("rotation"), -360, 360)
            || !number(element.value("layer"), -10000, 10000, true)
            || !number(element.value("templateVersion"), 1, 1, true)
            || !color(element.value("stroke"), true) || !color(element.value("fill"), true)
            || !number(element.value("strokeWidth"), 0, 20)
            || !text(element.value("text"), 512)
            || (element.contains("equipmentId") && !id(element.value("equipmentId")))
            || (element.contains("placementStatus") && (!element.contains("equipmentId")
                || !QSet<QString>{QStringLiteral("provisional"),QStringLiteral("automatic"),QStringLiteral("manual")}.contains(element.value("placementStatus").toString())))
            || (element.contains("groupId") && !id(element.value("groupId")))
            || (element.contains("linkScreenId") && !id(element.value("linkScreenId")))
            || (element.contains("bindingSlot") && (!element.value("bindingSlot").isObject()
                || !bindingSlotValid(element.value("bindingSlot").toObject())))
            || (element.contains("binding") && (!element.value("binding").isObject()
                || !bindingValid(element.value("binding").toObject())))
            || (element.contains("statusBindings") && (!element.value("statusBindings").isObject()
                || !statusBindingsValid(element.value("statusBindings").toObject()))))
            return fail(u"图元字段、模板版本、样式或点位绑定无效", error);
        if (element.contains("fillGradient")
            && ((kind != QStringLiteral("rectangle") && kind != QStringLiteral("roundRectangle")
                    && kind != QStringLiteral("polygon") && kind != QStringLiteral("ellipse"))
                || !fillGradientValid(element.value("fillGradient"))))
            return fail(u"只有矩形、圆角矩形、多边形与椭圆允许固定方向及两种六位十六进制颜色的填充渐变", error);
        const bool zoned = kind == QStringLiteral("thermometer") || kind == QStringLiteral("liquidLevel")
            || kind == QStringLiteral("dialGauge");
        const bool ranged = zoned || kind == QStringLiteral("bar") || kind == QStringLiteral("gauge")
            || kind == QStringLiteral("comparisonColumn");
        if ((ranged && (!element.value("range").isObject()
                || !displayRangeValid(element.value("range").toObject())))
            || (!ranged && element.contains("range")))
            return fail(u"只有量程条、环形/指针仪表、温度计、液位和对比柱允许且必须提供有效的递增显示范围", error);
        if (element.contains("zones") && (!zoned || !element.value("zones").isObject()
                || !displayZonesValid(element.value("zones").toObject(), element.value("range").toObject())))
            return fail(u"只有温度计、液位和指针仪表允许警戒区间，必须在显示量程内且警戒值小于危险值", error);
        if ((kind == QStringLiteral("flowLine") && (!element.value("flow").isObject()
                || !flowValid(element.value("flow").toObject())))
            || (kind != QStringLiteral("flowLine") && element.contains("flow")))
            return fail(u"只有动态流向线允许且必须提供固定模式与布尔动画设置", error);
        if ((kind == QStringLiteral("arc") && (!element.value("arc").isObject()
                || !arcValid(element.value("arc").toObject())))
            || (kind != QStringLiteral("arc") && element.contains("arc")))
            return fail(u"只有圆弧图元允许且必须提供有效的起始角与非零跨度", error);
        if ((kind == QStringLiteral("roundRectangle") && !number(element.value("cornerRadius"), 0, 50))
            || (kind != QStringLiteral("roundRectangle") && element.contains("cornerRadius")))
            return fail(u"只有圆角矩形允许且必须提供 0 至 50 的圆角百分比", error);
        if (kind == QStringLiteral("image")) {
            if (!id(element.value("resourceId"))
                || !resourceIds.contains(element.value("resourceId").toString()))
                return fail(u"图像图元引用的资源不存在", error);
        } else if (element.contains("resourceId"))
            return fail(u"只有图像图元允许资源引用", error);
        if (kind == QStringLiteral("wire") || kind == QStringLiteral("polygon")) {
            const bool polygon = kind == QStringLiteral("polygon");
            if (!element.value("points").isArray()) return fail(u"连线或多边形图元缺少坐标点", error);
            const auto points = element.value("points").toArray();
            if (points.size() < (polygon ? 3 : 2) || points.size() > (polygon ? 64 : 128))
                return fail(u"连线点数必须为 2 至 128，多边形点数必须为 3 至 64", error);
            for (const auto &point : points) {
                if (!point.isObject() || !fields(point.toObject(), {QStringLiteral("x"), QStringLiteral("y")})
                    || !number(point.toObject().value("x"), polygon ? 0 : -100000,
                        polygon ? element.value("width").toDouble() : 100000)
                    || !number(point.toObject().value("y"), polygon ? 0 : -100000,
                        polygon ? element.value("height").toDouble() : 100000))
                    return fail(u"连线或多边形坐标无效，多边形相对坐标须位于图元宽高内", error);
            }
        } else if (element.contains("points")) return fail(u"只有接线和多边形图元允许坐标点", error);
        if (component && element.contains("bindingSlot")) {
            const auto slot = element.value("bindingSlot").toObject();
            const auto key = slot.value("key").toString();
            if (slotMetadata.contains(key) && slotMetadata.value(key) != slot)
                return fail(u"同一组件内相同插槽键的元数据必须一致", error);
            slotMetadata.insert(key, slot);
        }
        elementIds.insert(elementId);
    }
    return true;
}
}

bool isScreenIdentifier(QStringView value)
{
    static const QRegularExpression pattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.matchView(value).hasMatch();
}

bool decodeScreenScene(QByteArrayView payload, QJsonObject *scene, QString *error)
{
    if (!scene || payload.isEmpty() || payload.size() > MaximumScreenSceneBytes)
        return fail(u"画面数据为空或超过 2 MiB 上限", error);
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(payload.toByteArray(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        return fail(u"画面必须为有效 JSON 对象", error);
    const auto object = document.object();
    if (!fields(object, {QStringLiteral("schemaVersion"), QStringLiteral("projectId"),
            QStringLiteral("screenId"), QStringLiteral("name"), QStringLiteral("width"),
            QStringLiteral("height"), QStringLiteral("background"),
            QStringLiteral("gridSize"), QStringLiteral("elements"),
            QStringLiteral("resources")}, {QStringLiteral("componentTemplates"), QStringLiteral("navigation"), QStringLiteral("cadBackground"), QStringLiteral("collector")})
        || !number(object.value("schemaVersion"), 1, 1, true)
        || !id(object.value("projectId")) || !id(object.value("screenId"))
        || !text(object.value("name"), 128, true)
        || !number(object.value("width"), 100, 10000)
        || !number(object.value("height"), 100, 10000)
        || !color(object.value("background"))
        || !number(object.value("gridSize"), 1, 100, true)
        || !object.value("elements").isArray() || !object.value("resources").isArray())
        return fail(u"画面字段、版本或画布参数无效", error);
    if (object.contains("cadBackground") && !validateCadBackground(object.value("cadBackground"), error)) return false;
    qsizetype resourceBytes = 0;
    QSet<QString> resourceIds;
    if (!resourcesValid(object.value("resources").toArray(), &resourceIds, &resourceBytes, error)
        || !elementsValid(object.value("elements").toArray(), resourceIds, MaximumScreenElements, false, error))
        return false;
    if (object.contains("navigation")
        && !navigationValid(object.value("navigation"), object.value("elements").toArray(), error))
        return false;
    if (object.contains("componentTemplates")) {
        if (!object.value("componentTemplates").isArray())
            return fail(u"组件模板必须为数组", error);
        const auto templates = object.value("componentTemplates").toArray();
        if (templates.size() > MaximumScreenComponentTemplates)
            return fail(u"画面组件模板超过 32 个上限", error);
        QSet<QString> templateIds;
        qsizetype templateElements = 0;
        for (const auto &value : templates) {
            if (!value.isObject()) return fail(u"组件模板必须为对象", error);
            const auto component = value.toObject();
            const auto componentId = component.value("id").toString();
            if (!fields(component, {QStringLiteral("schemaVersion"), QStringLiteral("id"),
                    QStringLiteral("name"), QStringLiteral("width"), QStringLiteral("height"),
                    QStringLiteral("elements"), QStringLiteral("resources")})
                || !number(component.value("schemaVersion"), 1, 1, true)
                || !id(component.value("id")) || templateIds.contains(componentId)
                || !text(component.value("name"), 128, true)
                || !number(component.value("width"), 1, 10000)
                || !number(component.value("height"), 1, 10000)
                || !component.value("elements").isArray() || !component.value("resources").isArray())
                return fail(u"组件模板标识、版本、尺寸或字段无效", error);
            const auto elements = component.value("elements").toArray();
            templateElements += elements.size();
            if (templateElements > MaximumScreenElements)
                return fail(u"所有组件模板的图元合计超过 2000 个上限", error);
            QSet<QString> componentResourceIds;
            if (!resourcesValid(component.value("resources").toArray(), &componentResourceIds, &resourceBytes, error)
                || !elementsValid(elements, componentResourceIds, MaximumScreenComponentElements, true, error))
                return false;
            templateIds.insert(componentId);
        }
    }
    if (!validateCollectorScene(object, error)) return false;
    if (screenPointReferences(object).size() > (object.contains("collector") ? 1280 : 32))
        return fail(u"画面主状态与附加状态绑定的不同来源合计超过 32 个上限", error);
    *scene = object;
    if (error) error->clear();
    return true;
}

bool validateScreenSceneRecord(const ScreenSceneRecord &record, QString *error)
{
    QJsonObject scene;
    if (!isScreenIdentifier(record.projectId) || !isScreenIdentifier(record.revisionId)
        || !isScreenIdentifier(record.screenId) || record.rowVersion == 0)
        return fail(u"画面记录标识或行版本无效", error);
    if (!decodeScreenScene(record.sceneJson, &scene, error)) return false;
    if (scene.value("projectId").toString() != record.projectId
        || scene.value("screenId").toString() != record.screenId)
        return fail(u"画面内容与工程/画面记录标识不一致", error);
    return true;
}

QVector<ScreenPointReference> screenPointReferences(const QJsonObject &scene)
{
    QVector<ScreenPointReference> references;
    QSet<QString> seen;
    const auto append = [&references, &seen](const QJsonObject &binding) {
        if (binding.isEmpty()) return;
        const auto pointId = binding.value("pointId").toString();
        const auto nodeId = binding.value("nodeId").toString();
        const auto key = pointId + QChar(u'/') + nodeId;
        if (!seen.contains(key)) references.append({pointId, nodeId});
        seen.insert(key);
    };
    for (const auto &value : scene.value("elements").toArray()) {
        const auto element = value.toObject();
        append(element.value("binding").toObject());
        const auto statuses = element.value("statusBindings").toObject();
        for (auto it = statuses.begin(); it != statuses.end(); ++it) append(it.value().toObject());
    }
    return references;
}

bool screenPointUsage(const QVector<ScreenSceneRecord> &records,
                      QStringView projectId, QStringView revisionId,
                      QMap<QString, QStringList> *usage, QString *error)
{
    if (!usage || !isScreenIdentifier(projectId) || !isScreenIdentifier(revisionId)
        || records.size() > MaximumRevisionScreens)
        return fail(u"画面点位使用范围无效或超过画面数量上限", error);

    QMap<QString, QSet<QString>> collected;
    QSet<QString> screenIds;
    qsizetype bytes = 0;
    for (const auto &record : records) {
        if (record.projectId != projectId || record.revisionId != revisionId
            || screenIds.contains(record.screenId)
            || record.sceneJson.size() > MaximumScreenListBytes - bytes)
            return fail(u"画面点位使用范围不一致或超过容量上限", error);
        bytes += record.sceneJson.size();
        if (!validateScreenSceneRecord(record, error)) return false;
        screenIds.insert(record.screenId);
        QJsonObject scene;
        if (!decodeScreenScene(record.sceneJson, &scene, error)) return false;
        for (const auto &reference : screenPointReferences(scene))
            collected[reference.pointId].insert(record.screenId);
    }

    QMap<QString, QStringList> result;
    for (auto it = collected.cbegin(); it != collected.cend(); ++it) {
        auto screens = it.value().values();
        screens.sort();
        result.insert(it.key(), std::move(screens));
    }
    *usage = std::move(result);
    if (error) error->clear();
    return true;
}
}  // namespace powercommscada::screens
