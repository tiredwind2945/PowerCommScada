#pragma once

#include "powercommscada/control/Control.h"
#include "powercommscada/equipment/EquipmentDirectory.h"
#include "powercommscada/project/LogicalPoint.h"
#include "powercommscada/project/Channel.h"
#include <QHash>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlQuery>

namespace powercommscada::persistence::mysql {
inline bool controlPredicateAcceptsPointType(const control::ControlPredicate &predicate, QStringView type)
{
    return predicate.kind == "boolean" ? type == u"single_point"
        : predicate.kind == "doublePoint" ? type == u"double_point"
        : predicate.kind == "enum" ? type == u"enumeration"
        : predicate.kind == "range" && (type == u"analog" || type == u"counter");
}

// Used only for v2 targets. Scene trigger checks remain in the existing shared
// validator. Caches are private to this locked revision validation, never reused
// across edits or authorization changes.
inline QString validateDeviceControlReferences(QSqlDatabase &db,
    const control::ControlTargetSet &set, const equipment::EquipmentDirectory &directory, bool forwardingMetadataOnly=false)
{
    QHash<QString,QSet<QString>> devicePoints;
    for (const auto &device : directory.equipment)
        for (const auto &binding : device.pointBindings) devicePoints[device.equipmentId].insert(binding.pointId);
    struct Source { QString type, nodeId, bindingId, channelId, unit; };
    struct Channel { QString nodeId; project::Iec104ClientSettings settings; };
    QHash<QString,Source> sources;
    QHash<QString,Channel> channels;
    QString reason;
    const auto channel = [&](const QString &id) -> std::optional<Channel> {
        if (channels.contains(id)) return channels.value(id);
        QSqlQuery q(db);
        q.prepare("SELECT node_id,enabled,channel_role,protocol_id,protocol_config FROM project_channels WHERE revision_id=? AND channel_id=?");
        q.addBindValue(set.revisionId); q.addBindValue(id);
        Channel result;
        if (!q.exec() || !q.next() || !q.value(1).toBool() || q.value(2).toString() == "forward"
            || q.value(3).toString() != "iec104" || !project::decodeIec104ClientSettings(q.value(4).toByteArray(), &result.settings)) return {};
        result.nodeId = q.value(0).toString();
        if (channels.size() < 16384) channels.insert(id,result);
        return result;
    };
    const auto source = [&](const QString &pointId, const QString &bindingId, const QString &nodeId) -> std::optional<Source> {
        auto cached = sources.constFind(pointId);
        Source result;
        if (cached == sources.cend()) {
            QSqlQuery q(db);
            q.prepare("SELECT point_type,iec104_inputs,unit FROM logical_points WHERE revision_id=? AND point_id=?");
            q.addBindValue(set.revisionId); q.addBindValue(pointId);
            QVector<project::Iec104InputBinding> inputs;
            if (!q.exec() || !q.next() || !project::decodeIec104InputBindings(q.value(1).toByteArray(), &inputs)) {
                reason = "CONTROL_POINT_NOT_FOUND"; return {};
            }
            result.type = q.value(0).toString();result.unit=q.value(2).toString();
            for (const auto &input : inputs) if (input.enabled) {
                if (!result.bindingId.isEmpty()) { reason = "CONTROL_POINT_MULTIPLE_SOURCES"; return {}; }
                result.bindingId = input.bindingId; result.channelId = input.channelId;
            }
            const auto c = channel(result.channelId);
            if (!c) { reason = "CONTROL_TARGET_NODE_MISMATCH"; return {}; }
            result.nodeId = c->nodeId;
            if (sources.size() < 16384) sources.insert(pointId,result);
        } else result = *cached;
        if (result.bindingId != bindingId || result.bindingId.isEmpty()) { reason = "CONTROL_TARGET_BINDING_MISMATCH"; return {}; }
        if (result.nodeId != nodeId) { reason = "CONTROL_TARGET_NODE_MISMATCH"; return {}; }
        return result;
    };
    for (const auto &target : set.targets) {
        if (!target.operation || (!target.enabled&&!forwardingMetadataOnly)) continue;
        if (!devicePoints.value(target.equipmentId).contains(target.pointId)) return "CONTROL_EQUIPMENT_POINT_MISMATCH";
        const auto anchor=source(target.pointId,target.targetBindingId,target.nodeId);
        if (!anchor) return reason;
        if(forwardingMetadataOnly&&(!target.protocolControl||anchor->channelId!=target.protocolControl->channelId
            ||(target.action==control::ControlAction::Setpoint?(anchor->type!="analog"||anchor->unit!=target.operation->unit):
                anchor->type!="single_point")))return "FORWARDING_CONTROL_ANCHOR_MISMATCH";
        // The opt-in human TI50 path requires engineering values and their
        // independent analog feedback to use the same published unit. Retain
        // existing simulation and discrete-control validation unchanged.
        const bool managedFloat=!forwardingMetadataOnly&&target.enabled&&target.approvalRequired
            &&target.executionMode=="protocol"&&target.action==control::ControlAction::Setpoint
            &&target.protocolControl&&target.protocolControl->encoding
            &&target.protocolControl->encoding->typeId==50;
        if(managedFloat&&(anchor->type!="analog"||anchor->unit!=target.operation->unit
            ||target.operation->unit.trimmed().isEmpty()||anchor->channelId!=target.protocolControl->channelId))
            return "CONTROL_SETPOINT_ANCHOR_UNIT_OR_CHANNEL_MISMATCH";
        for (const auto &permit : target.permissives) {
            const auto input = source(permit.pointId,permit.bindingId,permit.nodeId);
            if (!input) return reason;
            if (!permit.predicate || !controlPredicateAcceptsPointType(*permit.predicate,input->type)) return "CONTROL_PERMISSIVE_POINT_TYPE_INVALID";
        }
        if (target.feedback) {
            const auto &feedback = *target.feedback;
            const auto input = source(feedback.pointId,feedback.bindingId,target.nodeId);
            if (!input) return reason;
            if(forwardingMetadataOnly&&(input->channelId!=anchor->channelId||input->type!="analog"
                ||input->unit!=anchor->unit))return "FORWARDING_CONTROL_FEEDBACK_MISMATCH";
            if(managedFloat&&(input->type!="analog"||input->unit!=target.operation->unit||input->channelId!=anchor->channelId||input->channelId!=anchor->channelId
                ||feedback.pointId==target.pointId||feedback.bindingId==target.targetBindingId||!feedback.parameterRelative))
                return "CONTROL_SETPOINT_FEEDBACK_UNIT_OR_BINDING_MISMATCH";
            if (!devicePoints.value(target.equipmentId).contains(feedback.pointId)) return "CONTROL_FEEDBACK_EQUIPMENT_MISMATCH";
            if (!feedback.predicate || !controlPredicateAcceptsPointType(*feedback.predicate,input->type)) return "CONTROL_FEEDBACK_POINT_TYPE_INVALID";
        }
        if (target.protocolControl) {
            const auto &protocol = *target.protocolControl;
            const auto c = channel(protocol.channelId);
            if (!c || c->nodeId != target.nodeId || c->settings.commonAddress != protocol.commonAddress) return "CONTROL_PROTOCOL_CHANNEL_MISMATCH";
        }
    }
    return {};
}
}
