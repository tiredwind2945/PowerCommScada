#pragma once

#include <powercomm/forwardwire/RuntimeBundle.h>
#include <powercomm/app/model/projectmodel.h>

namespace PowerComm::ForwardModel {
struct DecodedRuntimeBundle {
    ForwardWire::RuntimePartitionPlan plan;
    App::ProjectModel model;
};

// Independently checks every block, ownership, source uniqueness and canonical
// Framework bytes before exposing the assembled typed model. Does not start it.
std::optional<DecodedRuntimeBundle> decodeRuntimeBundleModel(
    const ForwardWire::RuntimeBundle &, QString *error = nullptr);
} // namespace PowerComm::ForwardModel
