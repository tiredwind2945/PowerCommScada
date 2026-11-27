#include "powercommscada/project/PointNameRecognition.h"
#include "PointNameVocabulary.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QRegularExpression>
#include <QVector>
#include <algorithm>

namespace powercommscada::project {
namespace {
struct Rule { QJsonObject data; QRegularExpression pattern; };
QRegularExpression regex(QString pattern, const QString &flags = {}) {
    pattern.replace("\\p{Script=Han}", "\\p{Han}");
    return QRegularExpression(pattern, flags.contains('i') ? QRegularExpression::CaseInsensitiveOption : QRegularExpression::NoPatternOption);
}
const QJsonObject &vocabulary() {
    static const auto value = QJsonDocument::fromJson(QByteArray(PointNameVocabulary)).object();
    return value;
}
const QVector<Rule> &rules(const QString &kind) {
    static const auto compiled = [] {
        QMap<QString, QVector<Rule>> result;
        for (const auto &key : {"deviceRules", "signalRules", "normalization", "prefixRules", "structureRules"})
            for (const auto &value : vocabulary()[key].toArray()) {
                const auto data = value.toObject();
                result[key].append({data, regex(data["pattern"].toString(), data["flags"].toString())});
            }
        return result;
    }();
    return compiled.constFind(kind).value();
}
QJsonArray matches(const QString &text, const QString &kind) {
    QJsonArray result;
    for (const auto &rule : rules(kind)) {
        const auto hit = rule.pattern.match(text);
        if (!hit.hasMatch()) continue;
        QJsonObject candidate;
        for (const auto &key : {"id", "label", "module", "typeHint", "unitHint", "priority", "ruleId"})
            if (rule.data.contains(key)) candidate[key] = rule.data[key];
        candidate["matched"] = hit.captured(); candidate["index"] = hit.capturedStart(); result.append(candidate);
    }
    return result;
}
QJsonObject decide(const QJsonArray &candidates) {
    if (candidates.isEmpty()) return {{"status", "unmatched"}, {"candidates", QJsonArray{}}};
    int priority = 0; for (const auto &c : candidates) priority = qMax(priority, c.toObject()["priority"].toInt());
    QJsonArray best, context;
    for (const auto &c : candidates) (c.toObject()["priority"].toInt() == priority ? best : context).append(c);
    auto result = best.size() == 1 ? best.first().toObject() : QJsonObject{};
    result["status"] = best.size() == 1 ? "matched" : "ambiguous";
    result["candidates"] = best; result["context"] = context; return result;
}
bool sf6HostOnly(const QString &text) {
    for (const auto &candidate : matches(text, "deviceRules")) {
        const auto c = candidate.toObject();
        if (c["priority"].toInt() >= 100 && c["id"] != "sf6") return false;
    }
    return true;
}
struct Subject { QString text; QJsonArray prefixes; };
Subject subjectOf(QString text) {
    Subject result{text, {}};
    auto remove = [&](const QString &id, const QString &prefix, const QString &remaining) {
        result.prefixes.append(QJsonObject{{"ruleId", id}, {"text", prefix}}); result.text = remaining;
    };
    for (const auto &rule : rules("prefixRules")) {
        const auto match = rule.pattern.match(result.text);
        if (match.hasMatch()) remove(rule.data["ruleId"].toString(), match.captured(), result.text.mid(match.capturedLength()));
    }
    static const auto sf6 = regex("^([^#]*(?:SF\\s*6|六氟化硫)[^#]*)#(.+)$", "i");
    const auto host = sf6.match(result.text);
    if (host.hasMatch() && sf6HostOnly(host.captured(1))) {
        bool terminal = false;
        for (const auto &c : matches(host.captured(2), "deviceRules")) terminal |= c.toObject()["priority"].toInt() >= 100;
        if (terminal) remove("prefix.sf6Host", host.captured(1) + '#', host.captured(2));
    }
    static const auto fan = regex("^([^#]*(?:SF\\s*6|六氟化硫)[^#]*?)(风机(?:运行状态|状态|控制|开关)\\d*)$", "i");
    static const auto compound = regex("[与及和、+]");
    const auto fanHost = fan.match(result.text);
    if (fanHost.hasMatch() && !compound.match(fanHost.captured(1)).hasMatch() && sf6HostOnly(fanHost.captured(1)))
        remove("prefix.sf6FanHost", fanHost.captured(1), fanHost.captured(2));
    return result;
}
bool hasDevice(const QString &text, const QString &id) {
    for (const auto &candidate : matches(text, "deviceRules")) if (candidate.toObject()["id"] == id) return true;
    return false;
}
}
QString pointNameRuleVersion() { return vocabulary()["ruleVersion"].toString(); }
bool pointUnitReviewVersionCompatible(const QString &version) {
    return version == pointNameRuleVersion() || vocabulary()["compatibleUnitReviewVersions"].toArray().contains(version);
}
QString normalizePointName(QString text) {
    text = text.normalized(QString::NormalizationForm_KC).trimmed();
    for (const auto &rule : rules("normalization")) {
        auto replacement = rule.data["replacement"].toString();
        replacement.replace("$1", "\\1"); text.replace(rule.pattern, replacement);
    }
    return text;
}
QJsonObject recognizePointName(const QString &name, const QString &sheet, const QString &contextName) {
    // Keep fixed expressions compiled across rows and requests. Rebuilding
    // these for every point makes a large file pay the regex/JIT cost per row.
    static const auto outputSheet = regex("遥控|遥调"), inputSheet = regex("遥信|遥测");
    static const auto reserved = regex("^(?:备用|预留)\\s*\\d*$"), system = regex("^触发标志逻辑节点");
    const bool oversized = name.size() > 512 || sheet.size() > 512 || contextName.size() > 512;
    const auto normalized = oversized ? QString{} : normalizePointName(name);
    const auto direction = oversized ? "unknown" : outputSheet.match(sheet).hasMatch() ? "output" : inputSheet.match(sheet).hasMatch() ? "input" : "unknown";
    QJsonObject result{{"schemaVersion", 1}, {"ruleVersion", pointNameRuleVersion()}, {"originalName", name.left(512)},
        {"normalizedName", normalized}, {"direction", direction}, {"bindingEligible", false}, {"prefixes", QJsonArray{}},
        {"device", decide({})}, {"signal", decide({})}};
    if (oversized || normalized.isEmpty()) {
        result["status"] = "invalid"; result["reason"] = oversized ? "名称或上下文超过512字符" : "名称为空";
        if (oversized) result["originalNameTruncated"] = name.size() > 512;
        return result;
    }
    if (reserved.match(normalized).hasMatch()) { result["status"] = "reserved"; return result; }
    if (system.match(normalized).hasMatch()) { result["status"] = "system"; return result; }
    const auto subject = subjectOf(normalized);
    auto device = decide(matches(subject.text, "deviceRules")), signal = decide(matches(subject.text, "signalRules"));
    if (signal.value("id") == "switch") {
        const QJsonArray candidates{
            QJsonObject{{"id", "state"}, {"label", "开关状态"}, {"typeHint", "discrete"}, {"ruleId", "signal.switchInput"}, {"matched", signal["matched"]}},
            QJsonObject{{"id", "control"}, {"label", "开关控制资料"}, {"typeHint", "command"}, {"ruleId", "signal.switchOutput"}, {"matched", signal["matched"]}}};
        if (result["direction"] == "unknown") {
            signal.remove("id"); signal.remove("label"); signal.remove("typeHint"); signal["status"] = "ambiguous"; signal["candidates"] = candidates;
        } else {
            const auto selected = candidates[result["direction"] == "output" ? 1 : 0].toObject();
            for (auto it = selected.begin(); it != selected.end(); ++it) signal[it.key()] = it.value();
            signal["candidates"] = QJsonArray{selected}; signal["source"] = "sheet";
        }
    }
    if (signal["status"] == "unmatched" && result["direction"] == "output") {
        const QJsonObject candidate{{"id", "control"}, {"label", "控制／调节资料"}, {"typeHint", "command"}, {"ruleId", "signal.outputSheet"}, {"matched", sheet}};
        for (auto it = candidate.begin(); it != candidate.end(); ++it) signal[it.key()] = it.value();
        signal["status"] = "matched"; signal["candidates"] = QJsonArray{candidate}; signal["source"] = "sheet";
    }
    if (device["status"] == "unmatched" && !contextName.isEmpty()) {
        const auto context = decide(matches(subjectOf(normalizePointName(contextName)).text, "deviceRules"));
        if (context["status"] != "unmatched") { device = context; device["source"] = "context"; }
    }
    result["subject"] = subject.text; result["prefixes"] = subject.prefixes; result["device"] = device; result["signal"] = signal;
    result["status"] = device["status"] == "ambiguous" || signal["status"] == "ambiguous" ? "ambiguous"
        : device["status"] == "matched" && signal["status"] == "matched" ? "matched"
        : device["status"] == "matched" || signal["status"] == "matched" ? "partial" : "unmatched";
    return result;
}
QJsonObject pointNameStructure(const QJsonObject &recognition, const QString &contextName) {
    const auto device = recognition["device"].toObject(), signal = recognition["signal"].toObject();
    const auto name = recognition["normalizedName"].toString(), subject = recognition["subject"].toString();
    if (device["status"] != "matched" || QStringList{"invalid", "reserved", "system"}.contains(recognition["status"].toString()))
        return {{"automatic", false}, {"module", "general"}, {"groupName", name}, {"ruleId", "structure.separate"}};
    auto group = name;
    for (const auto &rule : rules("structureRules")) {
        if (!rule.data["deviceIds"].toArray().contains(device["id"])) continue;
        const auto match = rule.pattern.match(name);
        if (match.hasMatch() && (!rule.data["requireDeviceInGroup"].toBool()
            || decide(matches(subjectOf(match.captured(1)).text, "deviceRules"))["id"] == device["id"]))
            return {{"automatic", true}, {"module", device["module"]}, {"deviceId", device["id"]}, {"groupName", match.captured(1)}, {"ruleId", rule.data["ruleId"]}};
    }
    if (signal["status"] == "matched" && signal.contains("index")) {
        static const auto trailingSeparator = regex("[\\s#_:、-]+$");
        auto head = name.left(name.size() - subject.size() + signal["index"].toInt());
        head.remove(trailingSeparator);
        if (hasDevice(head, device["id"].toString())) group = head;
    }
    const auto divider = group.indexOf("##");
    if (divider > 0 && decide(matches(group.left(divider), "deviceRules"))["id"] == device["id"]) group = group.left(divider);
    if (device["source"] == "context") group = normalizePointName(contextName) + '#' + group;
    return {{"automatic", true}, {"module", device["module"]}, {"deviceId", device["id"]}, {"groupName", group.isEmpty() ? name : group}, {"ruleId", "structure.deviceSignal"}};
}
}
