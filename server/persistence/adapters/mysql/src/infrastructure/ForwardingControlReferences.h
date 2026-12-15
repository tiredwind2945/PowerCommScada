#pragma once
#include "DeviceControlReferences.h"
#include "powercommscada/project/ForwardingConfiguration.h"
#include "powercommscada/persistence/DbContracts.h"
#include <algorithm>

namespace powercommscada::persistence::mysql {

// Use the same equipment/point/channel reference checks as project control.
// The temporary validation copy is never written or passed to a runtime.
inline DbResult<void> validateForwardingControlReferences(QSqlDatabase &db,
    QStringView projectId, QStringView revisionId, const project::ForwardingConfiguration &configuration,
    const project::LogicalPoint *replacement=nullptr,const project::Channel *replacementChannel=nullptr,
    QStringView deletedPoint={},QStringView deletedChannel={})
{
    if(configuration.controlPoints.isEmpty())return DbResult<void>::success();
    const auto invalid=[](QString code){
        return DbResult<void>::failure({DbErrorCode::InvalidData,
            QStringLiteral("采集控制点的设备、点位、反馈或 IEC 104 通道引用无效"),std::move(code),false});
    };
    for(const auto &target:configuration.controlPoints){
        const auto &protocol=*target.protocolControl;
        const auto feedback=target.feedback?target.feedback->pointId:QString{};
        if((!deletedPoint.isEmpty()&&(target.pointId==deletedPoint||feedback==deletedPoint))
            ||(!deletedChannel.isEmpty()&&protocol.channelId==deletedChannel))
            return invalid(QStringLiteral("FORWARDING_CONTROL_REFERENCE_IN_USE"));
        if(replacement&&(target.pointId==replacement->pointId||feedback==replacement->pointId)){
            const auto binding=target.pointId==replacement->pointId?target.targetBindingId:target.feedback->bindingId;
            const auto only=std::count_if(replacement->iec104Inputs.cbegin(),replacement->iec104Inputs.cend(),
                [](const auto &input){return input.enabled;});
            const auto input=std::find_if(replacement->iec104Inputs.cbegin(),replacement->iec104Inputs.cend(),
                [&](const auto &row){return row.enabled&&row.bindingId==binding&&row.channelId==protocol.channelId;});
            if(only!=1||input==replacement->iec104Inputs.cend()||
                (target.action==control::ControlAction::Setpoint
                    ?replacement->type!=project::LogicalPointType::Analog||replacement->unit!=target.operation->unit
                    :replacement->type!=project::LogicalPointType::SinglePoint))
                return invalid(QStringLiteral("FORWARDING_CONTROL_REFERENCE_IN_USE"));
        }
        if(replacementChannel&&protocol.channelId==replacementChannel->channelId
            &&(!replacementChannel->enabled||replacementChannel->nodeId!=target.nodeId
                ||replacementChannel->protocolId!="iec104"||replacementChannel->role==project::ChannelRole::Forward
                ||!replacementChannel->iec104Client||replacementChannel->iec104Client->commonAddress!=protocol.commonAddress))
            return invalid(QStringLiteral("FORWARDING_CONTROL_REFERENCE_IN_USE"));
    }
    QSqlQuery query(db);
    query.prepare(QStringLiteral("SELECT directory_json FROM project_equipment_directories WHERE revision_id=?"));
    query.addBindValue(revisionId.toString());
    if(!query.exec())return DbResult<void>::failure({DbErrorCode::Unavailable,
        QStringLiteral("无法核对采集控制点引用"),QStringLiteral("FORWARDING_CONTROL_DIRECTORY_READ_FAILED"),true});
    equipment::EquipmentDirectory directory;
    if(!query.next()||!equipment::decodeEquipmentDirectory(query.value(0).toByteArray(),&directory)
        ||directory.projectId!=projectId)return invalid(QStringLiteral("FORWARDING_CONTROL_DIRECTORY_INVALID"));
    query.finish();
    control::ControlTargetSet check;
    check.schemaVersion=2;check.projectId=projectId.toString();check.revisionId=revisionId.toString();
    check.targets=configuration.controlPoints;
    const auto reason=validateDeviceControlReferences(db,check,directory,true);
    if(!reason.isEmpty())return invalid(reason);
    return DbResult<void>::success();
}

}
