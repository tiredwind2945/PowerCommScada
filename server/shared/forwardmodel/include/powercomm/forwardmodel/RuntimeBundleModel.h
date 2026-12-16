#pragma once

#include <powercomm/forwardwire/RuntimeBundle.h>
#include <QJsonArray>
#include <QJsonObject>
#include <powercomm/app/model/projectmodel.h>

namespace PowerComm::ForwardModel {
// Same stable channel identity used by the producer's Forwarding projection.
QString runtimeForwardingChannelId(QStringView project, QStringView destination);

struct DecodedRuntimeBundle {
    ForwardWire::RuntimePartitionPlan plan;
    App::ProjectModel model;
    QJsonArray mmsResources;
    QJsonObject iec104ControlInventory;
};

// Independently checks every block, ownership, source uniqueness and canonical
// Framework bytes before exposing the assembled typed model. Does not start it.
std::optional<DecodedRuntimeBundle> decodeRuntimeBundleModel(
    const ForwardWire::RuntimeBundle &, QString *error = nullptr);
} // namespace PowerComm::ForwardModel
