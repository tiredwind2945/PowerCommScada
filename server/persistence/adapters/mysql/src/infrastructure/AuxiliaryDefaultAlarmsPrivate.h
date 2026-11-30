#pragma once

#include "AlarmRuleStoragePrivate.h"
#include "MmsPartitionInputsPrivate.h"
#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/project/Channel.h"
#include "powercommscada/project/LogicalPoint.h"

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QMap>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>

namespace powercommscada::persistence::mysql::auxiliary_default_alarms {

using Kind = alarm::AlarmConditionKind;
inline const QString RuleVersion = QStringLiteral("aux-default-v1");

inline QString key(const alarm::AlarmRule &rule)
{
    if (rule.kind == Kind::BooleanEquals && !rule.calculation) return QStringLiteral("signal:") + rule.pointId;
    if (rule.kind == Kind::ChannelConnectionLost) return QStringLiteral("channel:") + rule.channelId;
    if (rule.kind == Kind::NodeConnectionLost) return QStringLiteral("node:") + rule.nodeId;
    return {};
}

inline QString ruleId(const QString &key)
{
    return QStringLiteral("aux-default-") + QString::fromLatin1(
        QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha256).toHex().left(48));
}

struct Signal {
    bool activeValue;
    bool major;
};

inline QHash<QString, std::optional<Signal>> boundSignals(const equipment::EquipmentDirectory &directory)
{
    static const QSet<QString> majorRoles{QStringLiteral("fire"), QStringLiteral("high"), QStringLiteral("intrusion")};
    static const QSet<QString> warningRoles{QStringLiteral("alarm"), QStringLiteral("low"), QStringLiteral("fault"),
        QStringLiteral("communicationFault"), QStringLiteral("tamper"), QStringLiteral("powerFault"),
        QStringLiteral("mainPowerFault"), QStringLiteral("backupPowerFault"), QStringLiteral("groundFault"),
        QStringLiteral("acLoss")};
    QHash<QString, std::optional<Signal>> result;
    for (const auto &device : directory.equipment) {
        if (!device.cardTemplate && !device.auxiliaryMonitoring) continue;
        QHash<QString, QString> points;
        for (const auto &binding : device.pointBindings) points.insert(binding.slotId, binding.pointId);
        const auto add = [&](const QString &role, const QString &slot, std::optional<bool> active) {
            const auto point = points.value(slot);
            if (point.isEmpty() || !active.has_value()) return;
            const auto major = majorRoles.contains(role) || (role == u"alarm" && device.cardTemplate
                && (device.cardTemplate->templateId == u"smoke" || device.cardTemplate->templateId == u"manual"));
            if (!major && !warningRoles.contains(role)) return;
            const auto prior = result.find(point);
            if (prior == result.end()) result.insert(point, Signal{*active, major});
            else if (*prior && (*prior)->activeValue != *active) prior->reset();
            else if (*prior) (*prior)->major |= major;
        };
        if (device.cardTemplate)
            for (const auto &role : device.cardTemplate->roles) add(role.roleId, role.slotId, role.activeValue);
        if (device.auxiliaryMonitoring)
            for (const auto &role : device.auxiliaryMonitoring->signalBindings) add(role.role, role.slotId, role.activeValue);
    }
    return result;
}

inline std::optional<Signal> confirmedPointSignal(QByteArrayView bytes)
{
    project::SinglePointStateSemantics semantics;
    if (!project::decodeSinglePointStateSemantics(bytes, &semantics) || semantics.origin != u"manual") return {};
    static const QSet<QString> abnormal{QStringLiteral("告警"), QStringLiteral("报警"), QStringLiteral("故障"), QStringLiteral("断线")};
    if (semantics.falseText == u"正常" && abnormal.contains(semantics.trueText)) return Signal{true, false};
    if (semantics.trueText == u"正常" && abnormal.contains(semantics.falseText)) return Signal{false, false};
    return {};
}

// Project and draft locks are held by the caller. Use the same transaction and
// revision increment as the bound device/point changes that produced the rules.
inline DbResult<qsizetype> sync(QSqlDatabase &db, const QString &revisionId,
    const equipment::EquipmentDirectory &directory, QDeadlineTimer budget)
{
    using Result = DbResult<qsizetype>;
    const auto fail = [](DbErrorCode code, const QString &message) {
        return Result::failure({code, message, QStringLiteral("MYSQL_AUXILIARY_DEFAULT_ALARMS"), code == DbErrorCode::Timeout});
    };
    const auto storageFailure = [&] { return fail(DbErrorCode::Internal, QStringLiteral("无法保存辅控建站默认告警")); };
    const auto timeout = [&] { return fail(DbErrorCode::Timeout, QStringLiteral("辅控默认告警生成超时")); };
    const auto signalPolicies = boundSignals(directory);
    QSet<QString> boundPoints;
    for (const auto &reference : equipment::equipmentPointReferences(directory)) boundPoints.insert(reference.pointId);
    auto pointIds = boundPoints.values();
    pointIds.sort(Qt::CaseSensitive);

    QHash<QString, QString> iec104Channels, mmsChannels;
    QSqlQuery channels(db);
    channels.prepare(QStringLiteral("SELECT channel_id,node_id,protocol_id,protocol_config FROM project_channels "
        "WHERE revision_id=? AND enabled=1 AND node_id<>'unassigned' AND channel_role IN ('acquisition','bidirectional')"));
    channels.addBindValue(revisionId);
    if (!channels.exec()) return storageFailure();
    while (channels.next()) {
        const auto protocol = channels.value(2).toString();
        if (protocol == u"iec61850") mmsChannels.insert(channels.value(0).toString(), channels.value(1).toString());
        if (protocol == u"iec104") {
            project::Iec104ClientSettings settings;
            if (project::decodeIec104ClientSettings(channels.value(3).toByteArray(), &settings))
                iec104Channels.insert(channels.value(0).toString(), channels.value(1).toString());
        }
    }
    if (channels.lastError().isValid()) return storageFailure();
    channels.finish();
    QJsonObject mmsOrigins;
    if (!mmsChannels.isEmpty() && !pointIds.isEmpty() && !loadMmsEngineeringOrigins(db, revisionId, mmsOrigins))
        return storageFailure();

    QMap<QString, alarm::AlarmRule> desired;
    const auto addRule = [&](alarm::AlarmRule rule) {
        const auto scope = key(rule);
        if (desired.contains(scope)) return;
        rule.ruleId = ruleId(scope);
        if (alarm::validateAlarmRule(rule)) desired.insert(scope, std::move(rule));
    };
    constexpr qsizetype batchSize = 256;
    for (qsizetype offset = 0; offset < pointIds.size(); offset += batchSize) {
        if (budget.hasExpired()) return timeout();
        const auto count = qMin(batchSize, pointIds.size() - offset);
        QStringList marks;
        for (qsizetype i = 0; i < count; ++i) marks.append(QStringLiteral("?"));
        QSqlQuery points(db);
        points.prepare(QStringLiteral("SELECT point_id,point_type,iec104_inputs,state_semantics FROM logical_points "
            "WHERE revision_id=? AND point_id IN (") + marks.join(u',') + QStringLiteral(") ORDER BY point_id"));
        points.addBindValue(revisionId);
        for (qsizetype i = 0; i < count; ++i) points.addBindValue(pointIds[offset + i]);
        if (!points.exec()) return storageFailure();
        while (points.next()) {
            const auto pointId = points.value(0).toString();
            const auto type = points.value(1).toString();
            QVector<project::Iec104InputBinding> inputs;
            if (!project::decodeIec104InputBindings(points.value(2).toByteArray(), &inputs)) continue;
            inputs.removeIf([](const auto &input) { return !input.enabled; });
            alarm::AlarmRule rule;
            rule.projectId = directory.projectId;
            rule.configRevision = revisionId;
            rule.ruleVersion = RuleVersion;
            rule.pointId = pointId;
            bool single = type == u"single_point";
            if (inputs.size() == 1 && !mmsOrigins.contains(pointId)) {
                const auto &input = inputs.front();
                rule.nodeId = iec104Channels.value(input.channelId);
                rule.channelId = input.channelId;
                rule.bindingId = input.bindingId;
                single &= input.typeId == 1 || input.typeId == 2 || input.typeId == 30;
            } else if (inputs.isEmpty()) {
                const auto source = mmsPartitionInput(pointId, mmsOrigins.value(pointId).toObject());
                if (!source) continue;
                rule.nodeId = mmsChannels.value(source->channelId);
                rule.channelId = source->channelId;
                rule.bindingId = source->bindingId;
                single &= source->valueKind == u"singlePoint";
            } else continue;
            if (rule.nodeId.isEmpty()) continue;
            rule.severity = QStringLiteral("warning");
            const auto signal = signalPolicies.contains(pointId) ? signalPolicies.value(pointId)
                : confirmedPointSignal(points.value(3).toByteArray());
            if (single && signal) {
                rule.booleanValue = signal->activeValue;
                if (signal->major) rule.severity = QStringLiteral("major");
                addRule(rule);
            }
            rule.booleanValue = true;
            rule.severity = QStringLiteral("warning");
            rule.activationDelayMillis = 10000;
            rule.kind = Kind::ChannelConnectionLost;
            addRule(rule);
            rule.kind = Kind::NodeConnectionLost;
            addRule(rule);
        }
        if (points.lastError().isValid()) return storageFailure();
    }

    QSqlQuery list(db);
    list.prepare(alarm_storage::selectRule + QStringLiteral("WHERE a.revision_id=? ORDER BY a.rule_id LIMIT %1")
        .arg(alarm::MaximumRevisionAlarmRules + 1));
    list.addBindValue(revisionId);
    if (!list.exec()) return storageFailure();
    QList<alarm::AlarmRuleRecord> existing;
    QSet<QString> referenced, reserved, occupiedIds;
    while (list.next()) {
        auto record = alarm_storage::readRule(alarm_storage::readRow(list));
        if (!record) return Result::failure(record.error());
        if (existing.size() >= alarm::MaximumRevisionAlarmRules)
            return fail(DbErrorCode::CapacityExceeded, QStringLiteral("草稿告警规则超过容量"));
        for (const auto &ref : alarm::alarmRuleReferences(record.value().rule)) referenced.insert(ref.ruleId);
        existing.append(record.takeValue());
    }
    if (list.lastError().isValid()) return storageFailure();
    list.finish();
    const auto managed = [&](const alarm::AlarmRuleRecord &record) {
        const auto scope = key(record.rule);
        return record.enabled && record.rowVersion == 1 && record.rule.ruleVersion == RuleVersion && !scope.isEmpty()
            && record.rule.ruleId == ruleId(scope) && !referenced.contains(record.rule.ruleId);
    };
    for (const auto &record : existing) {
        occupiedIds.insert(record.rule.ruleId);
        if (!managed(record)) reserved.insert(key(record.rule));
    }

    QSqlQuery remove(db);
    remove.prepare(QStringLiteral("DELETE FROM project_alarm_rules WHERE revision_id=? AND rule_id=? AND row_version=1"));
    qsizetype changed = 0, total = existing.size();
    for (const auto &record : existing) {
        if (!managed(record)) continue;
        if (budget.hasExpired()) return timeout();
        const auto scope = key(record.rule);
        const auto next = desired.constFind(scope);
        if (!reserved.contains(scope) && next != desired.cend()
            && alarm::alarmRuleFingerprint(*next) == alarm::alarmRuleFingerprint(record.rule)) {
            reserved.insert(scope);
            continue;
        }
        remove.bindValue(0, revisionId);
        remove.bindValue(1, record.rule.ruleId);
        if (!remove.exec() || remove.numRowsAffected() != 1) return storageFailure();
        occupiedIds.remove(record.rule.ruleId);
        ++changed;
        --total;
    }

    QSqlQuery insert(db);
    insert.prepare(QStringLiteral("INSERT INTO project_alarm_rules "
        "(revision_id,rule_id,node_id,rule_version,point_id,binding_id,channel_id,enabled,row_version,conditions_json) "
        "VALUES (?,?,?,?,?,?,?,1,1,?)"));
    for (auto it = desired.cbegin(); it != desired.cend() && total < alarm::MaximumRevisionAlarmRules; ++it) {
        if (reserved.contains(it.key()) || occupiedIds.contains(it.value().ruleId)) continue;
        if (budget.hasExpired()) return timeout();
        const auto &rule = it.value();
        insert.bindValue(0, revisionId);
        insert.bindValue(1, rule.ruleId);
        insert.bindValue(2, rule.nodeId);
        insert.bindValue(3, rule.ruleVersion);
        insert.bindValue(4, rule.pointId);
        insert.bindValue(5, rule.bindingId);
        insert.bindValue(6, rule.channelId);
        insert.bindValue(7, alarm_storage::encodeConditions(rule));
        if (!insert.exec()) return storageFailure();
        ++changed;
        ++total;
    }
    return Result::success(changed);
}

} // namespace powercommscada::persistence::mysql::auxiliary_default_alarms
