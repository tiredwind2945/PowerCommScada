#pragma once

// Compiled into a temporary diagnostic Forward by the restart profiler only.
// All callbacks are passive. The receiver independently validates every wire point.
#include "FormalRestartTiming.h"
#include "FormalOutputFailureProbe.h"
#include <QSet>
#include <memory>

namespace PowerCommForwarder::Scada {
inline void installFormalRestartProbe(QObject *owner, ManagedPointSource &source,
                                      PowerComm::App::ProjectRuntime &runtime) {
    using namespace PowerComm::App;
    using formal_restart_timing::record;
    if (formal_restart_timing::path().isEmpty()) return;
    const auto expected = qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_RESTART_POINTS");
    if (expected <= 0) qFatal("Missing formal restart point count");
    installFormalOutputFailureProbe(owner,*runtime.channelManager(),expected);
    struct Counters { qsizetype nextInput = 1; QSet<QString> modeled; };
    const auto state = std::make_shared<Counters>();
    state->modeled.reserve(expected);
    record("forward_probe_started");
    QObject::connect(&source, &ManagedPointSource::projectedObserved, owner,
        [&source,state,expected](const ProjectedPointObservation &) {
            const qsizetype count=source.latest().size();
            if (count != state->nextInput) return;
            state->nextInput = count == 1 ? expected / 2 : count == expected ? expected + 1 : expected;
            record("input_observed", {{"unique",count}, {"expected",expected}});
            if (count==expected) record("input_delivery_counters",source.deliveryStatus());
        }, Qt::DirectConnection);
    QObject::connect(runtime.channelManager(), &ChannelManager::requestCompleted, owner,
        [&source,state,expected](const RequestOutcome &outcome) {
            if (outcome.control || outcome.bindingId.value.isEmpty()
                || outcome.disposition != RequestDisposition::Succeeded
                || outcome.effect != EffectCertainty::EffectObserved
                || outcome.evidence != CompletionEvidence::LocalModelUpdated) return;
            const auto previous = state->modeled.size();
            state->modeled.insert(outcome.bindingId.value);
            const auto count = state->modeled.size();
            if (count==previous || (count!=1 && count!=expected/2 && count!=expected)) return;
            record("output_modeled", {{"unique",count}, {"expected",expected}});
            if (count==expected) record("output_delivery_counters", source.deliveryStatus());
        }, Qt::DirectConnection);
}
}
