#pragma once
#include <powercomm/forwardwire/RuntimeBundle.h>
#include <powercomm/forwardwire/RuntimeBundleBudget.h>
namespace powercommscada::project {
struct RuntimeBundleArtifact {
    PowerComm::ForwardWire::RuntimeBundle bundle;
    PowerComm::ForwardWire::RuntimePartitionPlan plan;
    quint64 rowVersion = 0;
    // Retained by all copies made during authorization, dispatch and transfer.
    // An artifact loaded outside a bounded publication path has no lease.
    std::shared_ptr<const PowerComm::ForwardWire::RuntimeBundleLease> publicationLease;
};
}
