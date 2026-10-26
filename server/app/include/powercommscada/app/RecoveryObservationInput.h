#pragma once
#include "powercommscada/alarm/IRecoveryObservationRepository.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <functional>
#include <optional>
#include <utility>
namespace powercommscada::app {
// A deferral is never a persistence receipt. It keeps original node bytes and
// lets other captures/configuration proceed without trusting unpublished input.
struct RecoveryObservationInputResult {
    std::optional<alarm::RecoveryObservationReceipt> receipt;
    bool publishedSourceUnavailable=false;
    RecoveryObservationInputResult()=default;
    RecoveryObservationInputResult(std::nullopt_t){}
    RecoveryObservationInputResult(std::optional<alarm::RecoveryObservationReceipt> value):receipt(std::move(value)){}
    RecoveryObservationInputResult(alarm::RecoveryObservationReceipt value):receipt(std::move(value)){}
    static RecoveryObservationInputResult deferPublishedSource(){RecoveryObservationInputResult r;r.publishedSourceUnavailable=true;return r;}
    explicit operator bool()const{return receipt.has_value();}
    bool has_value()const{return receipt.has_value();}
    const alarm::RecoveryObservationReceipt *operator->()const{return &receipt.value();}
    const alarm::RecoveryObservationReceipt &value()const{return receipt.value();}
};
using ValidatedRecoveryObservationPersister=std::function<RecoveryObservationInputResult(
    const PowerComm::ForwardWire::Recovery::ValidatedBatch &)>;
using ValidatedRecoveryObservationGroupPersister=std::function<RecoveryObservationInputResult(
    const PowerComm::ForwardWire::Recovery::ValidatedGroup &)>;
}
