#pragma once

#include "FormalRestartTiming.h"
#include <QElapsedTimer>
#include <QHash>
#include <QMap>
#include <QSet>
#include <memory>

namespace PowerCommForwarder::Scada {
inline void installFormalOutputFailureProbe(QObject *owner, PowerComm::App::ChannelManager &channels, int expected)
{
    using namespace PowerComm::App;
    using formal_restart_timing::record;
    if (qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_OUTPUT_DIAGNOSIS") != 1) return;
    struct Counters {
        QElapsedTimer clock;
        QHash<quint64, qint64> acceptedAt;
        QSet<quint64> submitted;
        QMap<QString, int> groups;
        int completed = 0;
        int failed = 0;
    };
    const auto counters = std::make_shared<Counters>();
    counters->clock.start();
    QObject::connect(&channels, &ChannelManager::requestProgressed, owner, [counters](const RequestProgress &progress) {
        if (progress.control || progress.bindingId.value.isEmpty()) return;
        if (progress.stage == RequestStage::Accepted) counters->acceptedAt.insert(progress.id.value, counters->clock.elapsed());
        if (progress.stage == RequestStage::ProtocolSubmitted) counters->submitted.insert(progress.id.value);
    }, Qt::DirectConnection);
    QObject::connect(&channels, &ChannelManager::requestCompleted, owner, [&channels,counters,expected](const RequestOutcome &outcome) {
        if (outcome.control || outcome.bindingId.value.isEmpty()) return;
        ++counters->completed;
        const auto key = outcome.id.value;
        const bool submitted = counters->submitted.remove(key);
        const auto accepted = counters->acceptedAt.find(key);
        qint64 elapsedMs = -1;
        if (accepted != counters->acceptedAt.end()) {
            elapsedMs = counters->clock.elapsed() - accepted.value();
            counters->acceptedAt.erase(accepted);
        }
        if (outcome.disposition != RequestDisposition::Succeeded) {
            ++counters->failed;
            const auto origin = outcome.propagation.originChannelId;
            const auto source = channels.statistics(origin);
            const int sourceState = source ? int(source.value().state) : -1;
            const bool sameGeneration = source && source.value().generation == outcome.propagation.originGeneration;
            const QString group = QStringLiteral("state=%1 generationMatches=%2 reachedProtocol=%3 disposition=%4 effect=%5 error=%6 %7")
                .arg(sourceState).arg(sameGeneration).arg(submitted).arg(int(outcome.disposition))
                .arg(int(outcome.effect)).arg(int(outcome.error.code)).arg(outcome.error.message);
            int &count = counters->groups[group];
            if (++count <= 3) record("batch_outcome_example", {
                {"group",group}, {"acceptedToFinishMs",elapsedMs}, {"sourceChannel",origin.value},
                {"sourceGeneration",qint64(outcome.propagation.originGeneration)}, {"binding",outcome.bindingId.value}});
        }
        if (counters->completed == expected) {
            QJsonObject groups;
            for (auto it=counters->groups.cbegin(); it!=counters->groups.cend(); ++it) groups.insert(it.key(),it.value());
            record("batch_outcomes_complete", {{"total",expected}, {"failed",counters->failed}, {"groups",groups}});
        }
    },Qt::DirectConnection);
}
}
