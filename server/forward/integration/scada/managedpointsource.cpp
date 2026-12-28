#include <QJsonArray>
#include "managedpointsource.h"

#include "pointobservationprojector.h"
#include <powercomm/app/runtime/channelmanager.h>

#include <QSet>
#include <QThread>
#include <QScopeGuard>

#include <limits>

namespace PowerCommForwarder::Scada {

using namespace PowerComm::App;

namespace {
bool localChannelInvalidation(const PointStoreEvent &event,const PointBinding &binding,ProjectRuntime *runtime, bool lifecycleProof = false)
{
    if(!runtime||!event.previous||event.current.eventKind!=PointEventKind::CurrentValue
        ||event.propagation.hopCount||event.propagation.originBindingId!=binding.id
        ||event.propagation.originChannelId!=binding.channelId||!event.propagation.originGeneration)return false;
    const auto state=runtime->channelManager()->statistics(binding.channelId);
    if(!lifecycleProof && (!state||state.value().generation!=event.propagation.originGeneration
        ||(state.value().state!=ChannelState::Disconnected&&state.value().state!=ChannelState::Error
            &&state.value().state!=ChannelState::Stopping&&state.value().state!=ChannelState::Stopped)))return false;
    const auto &before=*event.previous;const auto &after=event.current;
    if(before.quality.validity==Validity::Bad&&before.quality.failure&&before.quality.oldData)return false;
    auto quality=before.quality;quality.validity=Validity::Bad;quality.failure=true;quality.oldData=true;
    return before.pointId==after.pointId&&before.eventKind==after.eventKind
        &&valueEquals(before.value,after.value)&&before.sourceTimestamp==after.sourceTimestamp
        &&before.receiveTimestamp==after.receiveTimestamp&&quality==after.quality;
}
}

ManagedPointSource::~ManagedPointSource()
{
    detach();
}

bool ManagedPointSource::setDependencyIsolation(bool enabled)
{
    if (QThread::currentThread() != thread() || (enabled && (!canStream() || m_partitioned || !m_runtime || m_runtime->thread() != thread()))) return false;
    m_dependencyIsolation = enabled;
    m_channelEvidence.clear();
    if (enabled && m_runtime) {
        // Establish initial lifecycle state from the attached owner, not from
        // diagnostic polling. Subsequent changes arrive on its ordered signal.
        for (auto it = m_channelPoints.cbegin(); it != m_channelPoints.cend(); ++it) {
            const auto state = m_runtime->channelManager()->statistics({it.key()});
            if (!state || state.value().state != ChannelState::Running)
                for (const auto &point : it.value()) m_latest.remove(point);
        }
    }
    return true;
}

void ManagedPointSource::drainChannelEvidence()
{
    if (m_deliveringStore) return;
    const auto generation = m_attachmentGeneration;
    const QPointer<ManagedPointSource> self(this);
    while (m_valid && m_dependencyIsolation && !m_channelEvidence.isEmpty()
        && m_channelEvidence.head().throughSequence <= m_lastStoreSequence) {
        const auto evidence = m_channelEvidence.dequeue();
        for (const auto &point : m_channelPoints.value(evidence.channelId)) m_latest.remove(point);
        emit channelUnavailable(evidence.channelId);
        if (!self || generation != m_attachmentGeneration) return;
    }
}

QVector<PowerComm::ForwardWire::PointCoverageBinding> ManagedPointSource::coverageCatalog() const
{
    QVector<PowerComm::ForwardWire::PointCoverageBinding> result;
    result.reserve(m_bindings.size());
    for (const auto &binding : m_bindings) {
        QString protocol, kind; quint8 type = 0;
        if (const auto *address = std::get_if<Iec104Address>(&binding.address)) {
            protocol = QStringLiteral("iec104"); type = address->typeId;
            switch (type) {
            case 1: case 2: case 30: kind = QStringLiteral("singlePoint"); break;
            case 3: case 4: case 31: kind = QStringLiteral("doublePoint"); break;
            case 11: case 12: case 35: case 15: case 37: kind = QStringLiteral("int64"); break;
            case 9: case 10: case 13: case 14: case 34: case 36: kind = QStringLiteral("float64"); break;
            default: return {};
            }
        } else if (const auto *address = std::get_if<Iec61850Address>(&binding.address)) {
            protocol = QStringLiteral("iec61850");
            const auto valueType = m_pointTypes.constFind(binding.pointId.value);
            if (valueType == m_pointTypes.cend()) return {};
            kind = address->doublePoint ? QStringLiteral("doublePoint")
                : *valueType == ValueType::Boolean ? QStringLiteral("singlePoint")
                : *valueType == ValueType::Integer ? QStringLiteral("int64") : QStringLiteral("float64");
        } else return {};
        result.append({binding.pointId.value, binding.id.value, binding.channelId.value, protocol, kind, type});
    }
    return result;
}

bool ManagedPointSource::hasCurrentInputGenerations() const
{
    if (!canStream() || !m_runtime || m_latest.isEmpty() || m_latest.size() != m_bindings.size())
        return false;
    for (auto it = m_channelPoints.cbegin(); it != m_channelPoints.cend(); ++it) {
        const auto state = m_runtime->channelManager()->statistics({it.key()});
        if (!state || state.value().state != ChannelState::Running || !state.value().generation)
            return false;
        for (const auto &id : it.value()) {
            const auto point = m_latest.constFind(id);
            if (point == m_latest.cend() || point->propagation.originGeneration != state.value().generation)
                return false;
        }
    }
    return true;
}

QJsonObject ManagedPointSource::deliveryStatus() const
{
    quint64 received = 0;
    QJsonArray outputs;
    if (m_runtime) for (const auto &channel : m_runtime->project().channels) {
        const auto status = m_runtime->channelManager()->statistics(channel.id);
        if (status) {
            received += status.value().receivedPointCount;
            if(channel.role==ChannelRole::Server||channel.role==ChannelRole::Sender) {
                const auto &v=status.value();
                outputs.append(QJsonObject{{"channelId",channel.id.value},{"submitted",QString::number(v.submittedRequestCount)},
                    {"completed",QString::number(v.completedRequestCount)},{"failed",QString::number(v.failedRequestCount)},
                    {"timedOut",QString::number(v.timedOutRequestCount)},{"cancelled",QString::number(v.cancelledRequestCount)},
                    {"queued",v.queuedRequestCount},{"inFlight",v.inFlightRequestCount}});
            }
        }
    }
    const auto output = m_runtime ? m_runtime->outputDeliveryStatistics() : OutputDeliveryStatistics{};
    const auto input = m_runtime ? m_runtime->inputDeliveryStatistics() : InputDeliveryStatistics{};
    return {{"mode", !m_supported ? QStringLiteral("inactive") :
                (m_subscriptionId ? QStringLiteral("framework_subscription") : QStringLiteral("store_owner_notification"))},
        {"storePendingLimit", PointRuntimeStore::MaximumPendingEvents},
        {"subscriptionPendingLimit", m_subscriptionId ? PointRuntimeStore::MaximumPendingSubscriptionEvents : 0},
        {"receivedProtocolEvents", QString::number(received)},
        {"outputChannels",outputs},
        {"outputPolicies",QJsonObject{{"tracked",output.trackedBindings},{"pendingRequests",output.pendingRequests},
            {"retrying",output.retryingBindings},{"scheduled",output.scheduledBindings}}},
        {"storeSequence", QString::number(m_store ? m_store->sequence() : 0)},
        {"observedStoreSequence", QString::number(m_lastStoreSequence)},
        {"runtimeQueueFullErrors", QString::number(m_queueFullErrors)},
        {"pendingChannelEvidence", m_channelEvidence.size()},
        {"channelEvidenceLimit", PointRuntimeStore::MaximumPendingEvents},
        {"expectedInputPoints", m_bindings.size()}, {"latestInputPoints", m_latest.size()},
        {"missingInputPoints", m_bindings.size() - m_latest.size()},
        {"inputPendingEvents", input.pendingEvents}, {"inputPendingBytes", input.pendingBytes},
        {"inputDeferredEvents", QString::number(input.deferredEvents)},
        {"inputRetriedEvents", QString::number(input.retriedEvents)},
        {"inputDiscardedEvents", QString::number(input.discardedEvents)},
        {"inputOverflows", QString::number(input.overflows)},
        {"inputHighWaterEvents", input.highWaterEvents}, {"inputHighWaterBytes", input.highWaterBytes},
        {"inputPendingLimit", ProjectRuntime::MaximumPendingInputs},
        {"inputPendingByteLimit", ProjectRuntime::MaximumPendingInputBytes}};
}

bool ManagedPointSource::attach(ProjectRuntime *runtime,
                               const PowerComm::ForwardWire::RuntimePartitionPlan *publishedPlan)
{
    detach();
    if (!runtime) return false;
    const ProjectModel &project = runtime->project();
    if (project.points.isEmpty()) return true;
    QSet<QString> pointIds;
    QSet<QString> bindingIds;
    for (const PointDefinition &point : project.points) {
        if (point.id.isEmpty() || pointIds.contains(point.id.value)) return true;
        pointIds.insert(point.id.value);
        m_pointTypes.insert(point.id.value, point.valueType);
    }
    QHash<QString, ChannelDefinition> channels;
    for (const ChannelDefinition &channel : project.channels)
        channels.insert(channel.id.value, channel);
    for (const PointBinding &binding : project.bindings) {
        // A managed model may include outgoing bindings and derived points.
        // They are executed by this same runtime, but do not establish another
        // SCADA input identity or belong to the point snapshot/upstream stream.
        if (!binding.enabled || binding.mode == BindingMode::DataOutput) continue;
        if (binding.mode != BindingMode::DataInput
            || !pointIds.contains(binding.pointId.value)
            || bindingIds.contains(binding.id.value)
            || m_bindings.contains(binding.pointId.value)
            || (!std::holds_alternative<Iec104Address>(binding.address)
                && !std::holds_alternative<Iec61850Address>(binding.address))) {
            m_bindings.clear();
            return true;
        }
        const auto channel = channels.constFind(binding.channelId.value);
        if (channel == channels.cend() || !channel->enabled
            || (channel->protocol != ProtocolKind::Iec104
                && channel->protocol != ProtocolKind::Iec61850)
            || channel->role != ChannelRole::Client) {
            m_bindings.clear();
            return true;
        }
        bindingIds.insert(binding.id.value);
        m_bindings.insert(binding.pointId.value, binding);
        m_channelPoints[binding.channelId.value].append(binding.pointId.value);
    }
    // Every enabled input must be supported; output-only definitions and
    // disabled input intent do not count toward the upstream input set.
    if (publishedPlan) {
        if (!PowerComm::ForwardWire::validateRuntimePartitionPlan(*publishedPlan)) return false;
        qsizetype count = 0;
        for (const auto &partition : publishedPlan->partitions) for (const auto &point : partition.points) {
            const auto binding = m_bindings.constFind(point.pointId);
            if (binding == m_bindings.cend() || binding->id.value != point.bindingId
                || binding->channelId.value != point.channelId) return false;
            ++count;
        }
        if (count != m_bindings.size()) return false;
        m_partitioned = true;
    }
    if (m_bindings.isEmpty() || m_bindings.size() > 200000) {
        m_bindings.clear();
        return true;
    }
    m_store = runtime->pointStore();
    m_runtime = runtime;
    m_storeConnections.append(connect(runtime, &ProjectRuntime::runtimeError, this,
        [this](const AppError &error) {
            if (error.code == AppErrorCode::QueueFull
                && m_queueFullErrors < std::numeric_limits<quint64>::max()) {
                ++m_queueFullErrors;
                // A shared runtime queue can lose input before it receives a
                // Store sequence. No later cursor gap can prove that loss or
                // its scope. Retire the source even if another subscriber has
                // already closed TLS and disabled its coverage mode.
                if (m_valid) { m_valid = false; emit invalidated(); }
            }
        }));
    if(m_attachmentGeneration==std::numeric_limits<quint64>::max()){detach();return false;}
    const auto generation=m_attachmentGeneration;
    m_storeConnections.append(connect(runtime->channelManager(), &ChannelManager::channelStateChanged,
        this, [this, generation](const ChannelStateSnapshot &state) {
            if (!m_valid || !m_dependencyIsolation || generation != m_attachmentGeneration
                || !m_runtime || !m_channelPoints.contains(state.channelId.value)) return;
            const auto current = m_runtime->channelManager()->statistics(state.channelId);
            if (!current || current.value().generation != state.generation
                || current.value().state != state.state) return;
            if (state.state == ChannelState::Running) return; // Recovery requires an actual first value.
            // Lifecycle notifications can precede queued Store callbacks. Bind
            // the range change to that exact Store prefix, without reordering
            // already observed inputs or a rapid subsequent recovery.
            if (m_channelEvidence.size() >= PointRuntimeStore::MaximumPendingEvents) {
                m_valid = false; emit invalidated(); return;
            }
            m_channelEvidence.enqueue({state.channelId.value, state.generation, m_store->sequence()});
            drainChannelEvidence();
        }, Qt::DirectConnection));
    const bool ownerDelivery=m_store->thread()==thread();
    const auto baseline=m_store->sequence();
    const auto deliver=
        [this,runtime=QPointer<ProjectRuntime>(runtime),generation,ownerDelivery,baseline](PointStoreEventKind, const PointStoreEvent &event) {
            if (!m_valid||generation!=m_attachmentGeneration) return;
            const QPointer<ManagedPointSource> self(this);
            // Global signals can include notifications queued before attach;
            // the initial baseline owns those values, not this new observer.
            if(ownerDelivery&&event.sequence<=baseline)return;
            if (m_lastStoreSequence == std::numeric_limits<quint64>::max()
                || event.sequence != m_lastStoreSequence + 1) {
                m_valid = false;
                emit invalidated();
                return;
            }
            m_deliveringStore = true;
            const auto deliveryFinished = qScopeGuard([this, self, generation] {
                if (self && generation == m_attachmentGeneration) {
                    m_deliveringStore = false; drainChannelEvidence();
                }
            });
            m_lastStoreSequence = event.sequence;
            const auto input = m_bindings.constFind(event.current.pointId.value);
            bool lifecycleProof = false;
            if (m_dependencyIsolation && input != m_bindings.cend()) {
                for (const auto &pending : m_channelEvidence) {
                    if (pending.channelId == input->channelId.value
                        && pending.generation == event.propagation.originGeneration
                        && event.sequence <= pending.throughSequence) { lifecycleProof = true; break; }
                }
            }
            if (m_dependencyIsolation && input != m_bindings.cend()
                && localChannelInvalidation(event, *input, runtime, lifecycleProof)) {
                m_latest.remove(event.current.pointId.value);
                emit localInvalidationAdvanced(event.sequence);
                if (self && generation == m_attachmentGeneration) drainChannelEvidence();
                return;
            }
            if (m_dependencyIsolation && input != m_bindings.cend() && !lifecycleProof
                && event.propagation.hopCount == 0 && event.propagation.originBindingId == input->id
                && event.propagation.originChannelId == input->channelId && runtime) {
                const auto channel = runtime->channelManager()->statistics(input->channelId);
                if (!channel || event.propagation.originGeneration > channel.value().generation) {
                    m_valid = false; emit invalidated(); return;
                }
                const auto state = channel.value().state;
                if (event.propagation.originGeneration < channel.value().generation
                    || state == ChannelState::Disconnected || state == ChannelState::Error
                    || state == ChannelState::Stopping || state == ChannelState::Stopped) {
                    // A proven retired generation cannot resurrect a point.
                    emit localInvalidationAdvanced(event.sequence); return;
                }
            }
            if (event.propagation.hopCount == 0
                && m_bindings.contains(event.current.pointId.value)){
                emit rawObserved(event);
                if(!self||generation!=m_attachmentGeneration||!m_valid)return;
            }
            if (event.historicalOnly) {
                // Preserve the shared Store cursor and raw SOE, without feeding
                // a stale current value to monitoring or control feedback.
                ProjectedPointObservation observation;
                observation.m_event = event;
                emit projectedObserved(observation);
                return;
            }
            // A current SOE also carries the latest point state. Project a copy for the
            // current-value stream; the independent SOE subscriber retains the
            // original event and its durable identity.
            PointStoreEvent current = event;
            if (current.current.eventKind == PointEventKind::SequenceOfEvents)
                current.current.eventKind = PointEventKind::CurrentValue;
            const auto binding = m_bindings.constFind(current.current.pointId.value);
            ProjectedPointObservation observation;
            observation.m_event = current;
            if (binding != m_bindings.cend()) {
                if (!PointObservationProjector::projectUpdate(
                        current, *binding, 1, &observation.m_update)) {
                    // The subscription is still contiguous. Drop the affected
                    // current value and invalidate the wire stream, but keep
                    // observing: a device can recover before TLS reconnects.
                    // Clearing/re-subscribing here would lose that fresh value.
                    m_latest.remove(current.current.pointId.value);
                    if (m_partitioned) {
                        // Keep the global sequence visible to the dispatcher;
                        // only this point's published partition loses continuity.
                        emit projectedObserved(observation);
                        return;
                    }
                    m_channelValidityInvalidation=localChannelInvalidation(current,*binding,runtime);
                    emit invalidated();
                    if(self&&generation==m_attachmentGeneration)m_channelValidityInvalidation=false;
                    return;
                }
                m_latest.insert(current.current.pointId.value, current);
            }
            // Keep every store event for the journal's global sequence check.
            // The journal advances the store cursor before ignoring points
            // outside m_bindings; only original inputs get a wire sequence.
            emit projectedObserved(observation);
            if(!self||generation!=m_attachmentGeneration||!m_valid)return;
            emit observed(current);
            if (self && generation == m_attachmentGeneration) drainChannelEvidence();
        };
    if(ownerDelivery){
        // RuntimeHost and this adapter share an owner thread. Consume the
        // Store's already queued, ordered notifications directly after its
        // lock is released, avoiding a second 256-event subscription queue.
        // Framework's 4096-event Store queue and all downstream budgets stay.
        m_storeConnections.append(connect(m_store,&PointRuntimeStore::pointChanged,this,
            [deliver](const PointStoreEvent &e){deliver(PointStoreEventKind::Changed,e);},Qt::DirectConnection));
        m_storeConnections.append(connect(m_store,&PointRuntimeStore::pointMetadataChanged,this,
            [deliver](const PointStoreEvent &e){deliver(PointStoreEventKind::Metadata,e);},Qt::DirectConnection));
        m_storeConnections.append(connect(m_store,&PointRuntimeStore::pointObserved,this,
            [deliver](const PointStoreEvent &e){deliver(PointStoreEventKind::Observed,e);},Qt::DirectConnection));
    }else{
        const auto subscription=m_store->subscribeAll(this,deliver);
        if(!subscription){detach();return false;}
        m_subscriptionId=subscription.value();
    }
    m_lastStoreSequence = m_store->sequence();
    m_supported = true;
    m_valid = true;
    return true;
}

void ManagedPointSource::detach()
{
    m_partitioned = false;
    m_dependencyIsolation = false; m_deliveringStore = false;
    m_channelPoints.clear(); m_pointTypes.clear(); m_channelEvidence.clear();
    m_valid=false;
    if(m_attachmentGeneration<std::numeric_limits<quint64>::max())++m_attachmentGeneration;
    for(const auto &connection:m_storeConnections)disconnect(connection);
    m_storeConnections.clear();
    if (m_store && m_subscriptionId) m_store->unsubscribe(m_subscriptionId);
    m_subscriptionId = 0;
    m_store.clear();
    m_runtime.clear();
    m_queueFullErrors = 0;
    m_bindings.clear();
    m_latest.clear();
    m_lastStoreSequence = 0;
    m_supported = false;
    m_valid = false;
    m_channelValidityInvalidation = false;
}

} // namespace PowerCommForwarder::Scada
