#include "ControlConfigurationStorage.h"
#include "DeviceControlReferences.h"
#pragma once

#include "powercommscada/control/Control.h"
#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/persistence/DbContracts.h"
#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/project/Channel.h"

#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>

namespace powercommscada::persistence::mysql {
// Caller holds the engineering revision lock in its thread-bound transaction.
inline DbResult<void> validateControlReferences(QSqlDatabase &database,
    const control::ControlTargetSet &set)
{
    const auto invalid = [](QString diagnostic) {
        return DbResult<void>::failure({DbErrorCode::InvalidData,
            QStringLiteral("控制目标与工程点位、节点或设备绑定不一致"), std::move(diagnostic), false});
    };
    if (!control::validateControlTargetSet(set)) return invalid(QStringLiteral("CONTROL_TARGETS_INVALID"));
    QSqlQuery equipmentQuery(database);
    equipmentQuery.prepare(QStringLiteral("SELECT directory_json FROM project_equipment_directories WHERE revision_id=?"));
    equipmentQuery.addBindValue(set.revisionId);
    if (!equipmentQuery.exec()) return invalid(QStringLiteral("CONTROL_EQUIPMENT_READ_FAILED"));
    equipment::EquipmentDirectory directory;
    const bool hasDirectory = equipmentQuery.next();
    if (hasDirectory && (!equipment::decodeEquipmentDirectory(equipmentQuery.value(0).toByteArray(), &directory)
        || directory.projectId != set.projectId)) return invalid(QStringLiteral("CONTROL_EQUIPMENT_INVALID"));
    equipmentQuery.finish();
    if (set.schemaVersion == 2) {
        const auto reason = validateDeviceControlReferences(database,set,directory);
        if (!reason.isEmpty()) return invalid(reason);
    }
    for (const auto &target : set.targets) {
        if (target.operation) continue;
        if (!target.enabled) continue;
        if (target.configRevision != set.revisionId) return invalid(QStringLiteral("CONTROL_TARGET_REVISION_MISMATCH"));
        for(const auto &condition:target.permissives){
            control::ControlTargetSet inputs;inputs.projectId=set.projectId;inputs.revisionId=set.revisionId;
            auto input=target;input.permissives.clear();input.protocolControl.reset();input.feedback.reset();input.pointId=condition.pointId;
            input.targetBindingId=condition.bindingId;input.sourceGeneration=condition.sourceGeneration;
            inputs.targets.append(input);
            const auto checked=validateControlReferences(database,inputs);if(!checked)return checked;
            QSqlQuery type(database);type.prepare(QStringLiteral("SELECT point_type FROM logical_points WHERE revision_id=? AND point_id=?"));
            type.addBindValue(set.revisionId);type.addBindValue(condition.pointId);
            if(!type.exec()||!type.next()||type.value(0).toString()!=u"single_point")
                return invalid(QStringLiteral("CONTROL_PERMISSIVE_POINT_TYPE_INVALID"));
        }

        if(target.feedback){const auto &f=*target.feedback;
            auto input=target;input.protocolControl.reset();input.feedback.reset();input.permissives.clear();input.pointId=f.pointId;input.targetBindingId=f.bindingId;input.sourceGeneration=f.sourceGeneration;
            control::ControlTargetSet sources;sources.projectId=set.projectId;sources.revisionId=set.revisionId;sources.targets={input};
            const auto checked=validateControlReferences(database,sources);if(!checked)return checked;
            QSqlQuery type(database);type.prepare(QStringLiteral("SELECT point_type FROM logical_points WHERE revision_id=? AND point_id=?"));type.addBindValue(set.revisionId);type.addBindValue(f.pointId);
            if(!type.exec()||!type.next()||type.value(0).toString()!=u"single_point")return invalid(QStringLiteral("CONTROL_FEEDBACK_POINT_TYPE_INVALID"));
        }
        bool equipmentFound = false;
        for (const auto &item : directory.equipment) {
            if (item.equipmentId != target.equipmentId) continue;
            for (const auto &binding : item.pointBindings)
                if (binding.pointId == target.pointId) equipmentFound = true;
        }
        if (!target.equipmentId.isEmpty() && (!hasDirectory || !equipmentFound))
            return invalid(QStringLiteral("CONTROL_EQUIPMENT_POINT_MISMATCH"));
        QSqlQuery pointQuery(database);
        pointQuery.prepare(QStringLiteral("SELECT iec104_inputs FROM logical_points WHERE revision_id=? AND point_id=?"));
        pointQuery.addBindValue(set.revisionId); pointQuery.addBindValue(target.pointId);
        if (!pointQuery.exec() || !pointQuery.next()) return invalid(QStringLiteral("CONTROL_POINT_NOT_FOUND"));
        QVector<project::Iec104InputBinding> inputs;
        if (!project::decodeIec104InputBindings(pointQuery.value(0).toByteArray(), &inputs))
            return invalid(QStringLiteral("CONTROL_POINT_BINDINGS_INVALID"));
        pointQuery.finish();
        const project::Iec104InputBinding *source = nullptr;
        for (const auto &input : inputs) {
            if (!input.enabled) continue;
            if (source) return invalid(QStringLiteral("CONTROL_POINT_MULTIPLE_SOURCES"));
            source = &input;
        }
        if (!source || source->bindingId != target.targetBindingId)
            return invalid(QStringLiteral("CONTROL_TARGET_BINDING_MISMATCH"));
        QSqlQuery channelQuery(database);
        channelQuery.prepare(QStringLiteral("SELECT node_id,enabled,channel_role,protocol_id,protocol_config FROM project_channels WHERE revision_id=? AND channel_id=?"));
        channelQuery.addBindValue(set.revisionId); channelQuery.addBindValue(source->channelId);
        if (!channelQuery.exec() || !channelQuery.next() || channelQuery.value(0).toString() != target.nodeId
            || channelQuery.value(1).toInt() != 1 || channelQuery.value(2).toString() == u"forward"
            || channelQuery.value(3).toString() != u"iec104")
            return invalid(QStringLiteral("CONTROL_TARGET_NODE_MISMATCH"));
        if(target.protocolControl){const auto &p=*target.protocolControl;project::Iec104ClientSettings settings;
            if(p.channelId!=source->channelId||!project::decodeIec104ClientSettings(channelQuery.value(4).toByteArray(),&settings)
                ||settings.commonAddress!=p.commonAddress)return invalid(QStringLiteral("CONTROL_PROTOCOL_CHANNEL_MISMATCH"));
        }
    }
    for(const auto &scene:set.scenes){
        if(!scene.enabled||!scene.trigger)continue;
        const auto &t=*scene.trigger;
        control::ControlTargetSet sourceSet;sourceSet.projectId=set.projectId;sourceSet.revisionId=set.revisionId;
        control::ControlTarget source;source.targetId="trigger";source.pointId=t.pointId;source.targetBindingId=t.bindingId;
        source.nodeId=t.nodeId;source.configRevision=set.revisionId;source.sourceGeneration="1";source.enabled=true;
        sourceSet.targets.push_back(source);
        const auto sourceValid=validateControlReferences(database,sourceSet);if(!sourceValid)return sourceValid;
        if(t.kind!="alarmActivated"){
            QSqlQuery type(database);type.prepare(QStringLiteral("SELECT point_type FROM logical_points WHERE revision_id=? AND point_id=?"));
            type.addBindValue(set.revisionId);type.addBindValue(t.pointId);
            if(!type.exec()||!type.next()||(t.kind=="pointBoolean"?type.value(0).toString()!=u"single_point":type.value(0).toString()!=u"analog"&&type.value(0).toString()!=u"counter"))
                return invalid(QStringLiteral("CONTROL_SCENE_POINT_TYPE_INVALID"));
        }
        QSqlQuery subject(database);subject.prepare(QStringLiteral("SELECT system_id FROM iam_system_subjects WHERE system_id=? AND project_id=? AND enabled=1 AND trust_mode='internal_rules' AND peer_identity='scada.rules' AND node_id='' AND channel_id=''"));
        subject.addBindValue(t.systemId);subject.addBindValue(set.projectId);
        if(!subject.exec()||!subject.next())return invalid(QStringLiteral("CONTROL_SCENE_SYSTEM_INVALID"));
        if(t.kind=="alarmActivated"){
            QSqlQuery rule(database);rule.prepare(QStringLiteral("SELECT node_id,point_id,binding_id,conditions_json FROM project_alarm_rules WHERE revision_id=? AND rule_id=? AND enabled=1"));
            rule.addBindValue(set.revisionId);rule.addBindValue(t.ruleId);
            if(!rule.exec()||!rule.next())return invalid(QStringLiteral("CONTROL_SCENE_ALARM_MISSING"));
            if(QStringList{"crossPoint","nodeConnectionLost","channelConnectionLost"}.contains(QJsonDocument::fromJson(rule.value(3).toByteArray()).object()["kind"].toString()))return invalid(QStringLiteral("CONTROL_SCENE_ALARM_KIND_UNSUPPORTED"));
            if(rule.value(0).toString()!=t.nodeId||rule.value(1).toString()!=t.pointId||rule.value(2).toString()!=t.bindingId)
                return invalid(QStringLiteral("CONTROL_SCENE_ALARM_MISMATCH"));
        }
    }
    return DbResult<void>::success();
}

inline DbResult<void> validateControlReferences(QSqlDatabase &database,
    QStringView projectId, QStringView revisionId)
{
    QSqlQuery query(database);
    query.prepare(QStringLiteral("SELECT targets_json FROM project_control_targets WHERE revision_id=?"));
    query.addBindValue(revisionId.toString());
    if (!query.exec()) return DbResult<void>::failure({DbErrorCode::Unavailable,
        QStringLiteral("无法读取控制目标"), QStringLiteral("CONTROL_TARGETS_READ_FAILED"), true});
    if (!query.next()) return DbResult<void>::success();
    control::ControlTargetSet set;
    if (!decodeStoredControlTargets(database, query.value(0).toByteArray(), &set)
        || set.projectId != projectId || set.revisionId != revisionId)
        return DbResult<void>::failure({DbErrorCode::InvalidData,
            QStringLiteral("控制目标修订或工程无效"), QStringLiteral("CONTROL_TARGETS_RECORD_INVALID"), false});
    query.finish();
    return validateControlReferences(database, set);
}
} // namespace powercommscada::persistence::mysql
