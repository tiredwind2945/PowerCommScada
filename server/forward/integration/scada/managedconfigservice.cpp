#include "managedconfigservice.h"
#include <powercomm/forwardmodel/RuntimeBundleModel.h>
#include <QDir>
#include <QFileInfo>
#include "pointobservationprojector.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QUuid>
#include <algorithm>
#include <limits>
#include <powercomm/forwardwire/RecoveryObservation.h>
#include <powercomm/app/runtime/channelmanager.h>
#include <QDateTime>
#include <QDebug>
#include <QRunnable>

namespace PowerCommForwarder::Scada {

using PowerComm::App::ProjectRuntimeState;

namespace {
int bundleActivationTimeout(const std::optional<PowerComm::ForwardWire::RuntimeBundleManifest> &prepared,
                            const std::optional<PowerComm::ForwardWire::RuntimeBundleManifest> &committed)
{
    int timeout = 120000;
    if (prepared) timeout = std::max(timeout, PowerComm::ForwardWire::runtimeBundleActivationTimeoutMs(*prepared));
    if (committed) timeout = std::max(timeout, PowerComm::ForwardWire::runtimeBundleActivationTimeoutMs(*committed));
    return timeout;
}
PowerComm::App::AppStatus stopWithTestTrace(ForwardRuntimeHost &host, const char *reason)
{
    // Only isolated tests opt in; the fixed code contains no project data.
    if (qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_TRACE_ACTIVATION_STOP") == 1)
        qInfo().noquote() << "FORWARD_TEST_STOP" << reason << int(host.runtime().state());
    return host.stop();
}
}

ManagedConfigService::ManagedConfigService(int activationTimeoutMs,
                                           QString snapshotPath, QObject *parent)
    : QObject(parent), m_snapshotStore(std::move(snapshotPath))
{
    m_bundleIo.setMaxThreadCount(1);
    m_bundleIo.setExpiryTimeout(-1);
    connect(&m_pointSource, &ManagedPointSource::rawObserved,
            &m_eventCollector, &SoeEventCollector::observe, Qt::DirectConnection);
    connect(&m_pointSource,&ManagedPointSource::projectedObserved,this,[this](const ProjectedPointObservation &observation){
        const auto &event=observation.event();
        if(!m_observationQueue||!m_observationClock.isValid())return;
        const auto binding=m_pointSource.bindings().constFind(event.current.pointId.value);
        if(binding==m_pointSource.bindings().cend())return;
        const auto mono=quint64(m_observationClock.nsecsElapsed());
        const auto point=observation.update(event.sequence);
        if(point.isEmpty()){invalidateCapture("POINT_PROJECTION_FAILED");return;}
        DurableObservationQueue::Observation input(point,event.sequence,mono);
        const auto bytes=input.pointBytes()+1024; // bounded record/context overhead
        if(m_pendingObservationBytes+bytes>DurableObservationQueue::MaximumBatchBytes&&!flushObservations()){
            invalidateCapture("OBSERVATION_ENQUEUE_FAILED");return;}
        m_pendingObservations.append(std::move(input));m_pendingObservationBytes+=bytes;
        m_lastObservedInputStoreSequence=event.sequence;
        if(m_pendingObservations.size()>=DurableObservationQueue::MaximumBatchObservations){
            if(!flushObservations()){invalidateCapture("OBSERVATION_ENQUEUE_FAILED");return;}
        }else if(!m_observationFlushTimer.isActive())m_observationFlushTimer.start(250);
        // observationFence() has a hard 128-source limit. A change of
        // bindings starts another capture with a fresh source-time map.
        if(m_pointSource.bindings().size()<=128)
            m_observationSourceTimes[point["pointId"].toString()]={{"lastRawSequence","0"},{"lastStoreSequence",QString::number(event.sequence)},{"lastMonotonicNanos",QString::number(mono)},{"sourceGeneration",point["sourceGeneration"]}};
    },Qt::DirectConnection);
    connect(&m_pointSource, &ManagedPointSource::invalidated,
            this, [this] {
        if(m_observationMonoEnabled&&m_pointSource.isChannelValidityInvalidation())return;
        invalidateCapture("POINT_SOURCE_INVALIDATED");
    });
    connect(&m_eventCollector, &SoeEventCollector::captureFailed,
            this, [this](const QString &code) {
                if(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_TRACE_ACTIVATION_STOP")==1){
                    const bool safe=!code.isEmpty()&&code.size()<=96&&std::all_of(code.cbegin(),code.cend(),[](QChar c){return (c>=u'A'&&c<=u'Z')||(c>=u'0'&&c<=u'9')||c==u'_';});
                    qWarning().noquote()<<"FORWARD_SOE_CAPTURE_FAILED"<<(safe?code:QStringLiteral("UNAVAILABLE"))
                        <<"applying="<<m_activating<<"partitioned="<<bool(m_activePlan);
                }
                invalidateCapture("SOE_CAPTURE_FAILED");
                if(m_activePlan){m_actualUnknown=true;m_pointSource.detach();(void)stopWithTestTrace(m_host,"soe_capture_failed");}
            });
    connect(&m_host.runtime(), &PowerComm::App::ProjectRuntime::runtimeError,
            this, [this](const PowerComm::App::AppError &error) {
        const auto stats=m_host.runtime().inputDeliveryStatistics();
        const bool pendingOutputSnapshot = isPendingOutputSnapshot(error);
        if(stats.overflows && !m_inputOverflowReported){
            m_inputOverflowReported=true;
            qWarning()<<"FORWARD_INPUT_RETRY_CAPACITY_EXHAUSTED"
                <<"overflows"<<stats.overflows<<"highWater"<<stats.highWaterEvents
                <<"highWaterBytes"<<stats.highWaterBytes;
        }
        if(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_TRACE_ACTIVATION_STOP")==1 && !pendingOutputSnapshot){
            qWarning()<<"FORWARD_TEST_RUNTIME_ERROR"<<int(error.code)
                <<"pending"<<stats.pendingEvents<<"pendingBytes"<<stats.pendingBytes
                <<"highWater"<<stats.highWaterEvents<<"highWaterBytes"<<stats.highWaterBytes
                <<"deferred"<<stats.deferredEvents<<"retried"<<stats.retriedEvents
                <<"discarded"<<stats.discardedEvents<<"overflows"<<stats.overflows;
        }
        if (!pendingOutputSnapshot){
            const auto queue=error.message==QStringLiteral("Store 通知队列已满")?"store_notification"
                :error.message==QStringLiteral("Point 订阅交付队列已满")?"store_subscription":"other";
            if(m_captureValid||m_observationMonoEnabled)qWarning()<<"FORWARD_RECOVERY_RUNTIME_ERROR"<<int(error.code)<<queue;
            invalidateCapture("RUNTIME_ERROR");
        }
    });
    m_observationFlushTimer.setSingleShot(true);
    connect(&m_observationFlushTimer,&QTimer::timeout,this,[this]{if(!flushObservations())invalidateCapture("OBSERVATION_ENQUEUE_FAILED");});
    m_observationTimer.setInterval(250);m_observationTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_observationTimer,&QTimer::timeout,this,[this]{if(!m_observationClock.isValid()||!m_observationQueue)return;const auto proof=observationFence();if(proof.isEmpty()||!m_observationQueue->fence(proof,m_pointSource.lastStoreSequence(),observationMonotonicNanos()))invalidateCapture("CLOCK_FENCE_UNAVAILABLE");});
    connect(m_host.runtime().channelManager(),&PowerComm::App::ChannelManager::channelStateChanged,this,[this](const PowerComm::App::ChannelStateSnapshot &){if(!m_observationMonoEnabled||!m_observationClock.isValid()||!m_observationQueue||m_pointSource.bindings().size()>128)return;const auto proof=observationFence();if(proof.isEmpty()||!m_observationQueue->fence(proof,m_pointSource.lastStoreSequence(),observationMonotonicNanos(),true))invalidateCapture("SOURCE_FENCE_UNAVAILABLE");},Qt::DirectConnection);
    m_activationDeadline.setSingleShot(true);
    m_legacyActivationTimeoutMs=qMax(1,activationTimeoutMs);
    m_activationDeadline.setInterval(m_legacyActivationTimeoutMs);
    connect(&m_activationDeadline, &QTimer::timeout, this, [this] {
        if (m_restoring) {
            m_restoring = false;
            m_actualUnknown = true;
            (void)stopWithTestTrace(m_host,"restore_deadline");
            m_pointSource.detach();
            emit restored(false);
            return;
        }
        if (m_activating) {qWarning()<<"BUNDLE_ACTIVATION_DEADLINE"<<int(m_transition)<<m_bundleCommitPending;activationFailed();}
    });
    const auto processState = [this](ProjectRuntimeState state, const PowerComm::App::AppError &stateError) {
        if(state==ProjectRuntimeState::Ready)m_inputOverflowReported=false;
        if(state==ProjectRuntimeState::Starting)indexPendingOutputs();
        if(m_activating && m_preparedBundle)qInfo()<<"BUNDLE_RUNTIME_STATE"<<int(state)<<int(stateError.code)<<stateError.message;
        if (state == ProjectRuntimeState::Stopped || state == ProjectRuntimeState::Error)
            invalidateCapture();
        if (m_restoring) {
            if (runtimeReadyForActivation()) {
                m_restoring = false;
                m_activationDeadline.stop();
                m_actualRevision = std::move(m_restoreRevision);
                m_activeProjectId = std::move(m_restoreProjectId);
                logActiveIec104ControlInventory();
                emit restored(true);
            } else if (state == ProjectRuntimeState::Error) {
                m_restoring = false;
                m_actualUnknown = true;
                m_activationDeadline.stop();
                (void)stopWithTestTrace(m_host,"restore_runtime_error");
                m_pointSource.detach();
                emit restored(false);
            }
            return;
        }
        if (!m_activating) {
            if (!m_actualRevision.isEmpty()
                && (state == ProjectRuntimeState::Error
                    || state == ProjectRuntimeState::Stopped)) {
                m_actualRevision.clear();
                m_activeProjectId.clear();
                m_actualUnknown = true;
                m_pointSource.detach();
            }
            return;
        }
        if (state == ProjectRuntimeState::Stopped) {
            QTimer::singleShot(0, this, &ManagedConfigService::advanceActivation);
        } else if (runtimeReadyForActivation()) {
            QTimer::singleShot(0, this, [this] {
                if (!m_activating) return;
                if (!runtimeReadyForActivation()) return;
                if (m_transition == Transition::StartRollback) {
                    m_actualRevision = m_committed->context.configRevision;
                    m_activeProjectId = m_committed->context.projectId;
                    m_activating = false;
                    m_transition = Transition::None;
                    m_activationDeadline.stop();
                    logActiveIec104ControlInventory();
                    finish(ConfigPhase::Failed, QStringLiteral("ACTIVATION_FAILED"));
                    return;
                }
                if(m_preparedBundle) {
                    if (m_bundleCommitPending) return;
                    m_bundleCommitPending = true;
                    const auto context=m_prepared->context;
                    const auto generation=m_bundleGeneration;
                    const auto snapshots=m_snapshotStore;
                    m_bundleIo.start(QRunnable::create([this,context,generation,snapshots] {
                        bool committed=false;
                        try {
                            RuntimeBundleStore store(snapshots.bundleDirectory());
                            QString commitError;QElapsedTimer timing;timing.start();
                            committed=store.commit(context.publicationId,context.modelSha256,generation,&commitError)
                                && snapshots.saveBundle(context,generation+1);
                            qInfo()<<"BUNDLE_COMMIT_RESULT"<<committed<<commitError<<timing.elapsed();
                        } catch (...) { committed=false; }
                        QMetaObject::invokeMethod(this,[this,committed,generation] {
                            if (!m_bundleCommitPending || !m_activating) return;
                            m_bundleCommitPending=false;
                            if (!committed || !runtimeReadyForActivation()) {
                                // The bundle pointer may already have changed. An
                                // uncertain durable outcome can never roll back.
                                m_committed.reset();m_committedBundle.reset();m_committedModel.reset();
                                activationFailed();return;
                            }
                            m_bundleGeneration=generation+1;m_committedBundle=m_preparedBundle;m_committedModel=m_preparedModel;
                            finishActivation();
                        },Qt::QueuedConnection);
                    }));
                    return;
                } else if (m_snapshotStore.enabled() && !m_snapshotStore.save(*m_prepared)) {
                    activationFailed();return;
                }
                finishActivation();
            });
        } else if (state == ProjectRuntimeState::Error) {
            QTimer::singleShot(0, this, &ManagedConfigService::activationFailed);
        }
    };
    connect(&m_host.runtime(), &PowerComm::App::ProjectRuntime::stateChanged, this, processState);
    connect(m_host.runtime().channelManager(), &PowerComm::App::ChannelManager::channelStateChanged,
            this, [this, processState](const PowerComm::App::ChannelStateSnapshot &) {
        // A disconnected input can make the project degraded before an output
        // finishes starting. Re-evaluate after the runtime has consumed each
        // channel transition, even if its aggregate state remains degraded.
        if (!m_activating && !m_restoring) return;
        QTimer::singleShot(0, this, [this, processState] {
            if ((m_activating || m_restoring) && m_host.runtime().state()==ProjectRuntimeState::Degraded)
                processState(ProjectRuntimeState::Degraded, {});
        });
    }, Qt::QueuedConnection);
}

bool ManagedConfigService::runtimeReadyForActivation()
{
    using namespace PowerComm::App;
    auto &runtime=m_host.runtime();
    if(runtime.state()==ProjectRuntimeState::Running)return true;
    if(runtime.state()!=ProjectRuntimeState::Degraded)return false;
    for(const auto &channel:runtime.project().channels){
        if(!channel.enabled)continue;
        const auto state=runtime.channelManager()->state(channel.id);
        if(state==ChannelState::Running)continue;
        // Only a disconnected IEC 104 acquisition client is an acceptable
        // offline condition. Outputs and all other failures must still start.
        const auto *input=std::get_if<Iec104ClientConfig>(&channel.config);
        if(channel.role==ChannelRole::Client && input && input->autoReconnect
            && state==ChannelState::Disconnected)continue;
        return false;
    }
    return true;
}

ManagedConfigService::~ManagedConfigService(){
    m_activationDeadline.stop();m_observationTimer.stop();m_observationFlushTimer.stop();
    m_activating=false;m_restoring=false;
    m_bundleIo.waitForDone();m_pointSource.detach();m_eventCollector.detach();
    // Stop while every state/capture member still exists. ProjectRuntime's
    // destructor can otherwise emit back into a partially destroyed owner.
    QObject::disconnect(&m_host.runtime(),nullptr,this,nullptr);
    QObject::disconnect(m_host.runtime().channelManager(),nullptr,this,nullptr);
    (void)stopWithTestTrace(m_host,"service_destructor");(void)flushObservations();
}
bool ManagedConfigService::flushObservations(){
    m_observationFlushTimer.stop();
    if(m_pendingObservations.isEmpty())return true;
    auto pending=std::move(m_pendingObservations);m_pendingObservations.clear();m_pendingObservationBytes=0;
    const bool accepted=m_observationQueue&&m_observationQueue->observeBatch(std::move(pending));
    if(accepted)++m_observationFlushes;else ++m_observationFlushRejections;
    return accepted;
}

void ManagedConfigService::setObservationQueue(DurableObservationQueue *queue){
 (void)flushObservations();
 QObject::disconnect(m_observationFailureConnection);m_observationQueue=queue;
 if(queue)m_observationFailureConnection=connect(queue,&DurableObservationQueue::failed,this,[this](const QString &code){if(m_observationCaptureEnabled&&(m_captureValid||m_observationMonoEnabled)){const bool safe=!code.isEmpty()&&code.size()<=96&&std::all_of(code.cbegin(),code.cend(),[](QChar c){return (c>=u'A'&&c<=u'Z')||(c>=u'0'&&c<=u'9')||c==u'_';});qWarning().noquote()<<"FORWARD_RECOVERY_QUEUE_FAILED"<<(safe?code:QStringLiteral("UNAVAILABLE"));invalidateCapture("OBSERVATION_QUEUE_FAILED");}});
}

bool ManagedConfigService::setObservationCaptureEnabled(bool enabled)
{
    if(m_observationCaptureEnabled==enabled)return true;
    if(enabled){
        m_observationCaptureEnabled=true;
        // A newly enabled producer starts a distinct capture with an explicit
        // gap. An interval intentionally not captured never becomes continuous.
        return !m_captureValid || m_activeProjectId.isEmpty() || m_actualRevision.isEmpty()
            || !m_committed || attachCapture(m_activeProjectId,m_committed->context.nodeId,m_actualRevision);
    }
    m_observationCaptureEnabled=false;
    const bool flushed=flushObservations();
    m_observationTimer.stop();m_observationClock.invalidate();m_observationMonoEnabled=false;
    m_observationSourceTimes.clear();m_lastObservedInputStoreSequence=0;
    const bool finished=!m_observationQueue||m_observationQueue->finishCapture();
    if(!flushed||!finished)qWarning()<<"FORWARD_OPTIONAL_OBSERVATION_SUSPEND_FAILED";
    // No receipt is fabricated. A disabled optional recovery stream cannot
    // invalidate the independent live point/SOE producer.
    return true;
}

void ManagedConfigService::setEventQueue(DurableEventQueue *queue)
{
    QObject::disconnect(m_queueFailureConnection);
    invalidateCapture();
    m_eventQueue = queue;
    if (queue)
        m_queueFailureConnection = connect(queue, &DurableEventQueue::operationFailed,
            this, [this] { invalidateCapture(); });
}

void ManagedConfigService::invalidateCapture(const char *reason)
{
    (void)flushObservations();
    if(m_captureValid||m_observationMonoEnabled)qWarning().noquote()<<"FORWARD_RECOVERY_CAPTURE_ENDED"<<reason;
    m_observationMonoEnabled=false;m_observationTimer.stop();m_observationSourceTimes.clear();m_observationClock.invalidate();m_lastObservedInputStoreSequence=0;
    if(m_observationQueue)m_observationQueue->invalidate();
    m_captureValid = false;
    if (m_captureFailureGeneration != std::numeric_limits<quint64>::max())
        ++m_captureFailureGeneration;
    emit recoveryCaptureInvalidated();
}

bool ManagedConfigService::isPendingOutputSnapshot(const PowerComm::App::AppError &error)
{
    using namespace PowerComm::App;
    // Framework reports an output's missing first value as a runtime diagnostic.
    // It has not dropped an input observation. Recognize only the declared,
    // output-only binding and this exact context shape; all other errors still
    // invalidate capture, and this exception never restores an invalid capture.
    if (error.code != AppErrorCode::ReferenceNotFound || error.cause
        || error.context.size() != 3) return false;
    const auto channelValue = error.context.value(QStringLiteral("channelId"));
    const auto bindingValue = error.context.value(QStringLiteral("bindingId"));
    const auto pointValue = error.context.value(QStringLiteral("pointId"));
    if (channelValue.metaType().id() != QMetaType::QString
        || bindingValue.metaType().id() != QMetaType::QString
        || pointValue.metaType().id() != QMetaType::QString) return false;
    const auto channelId = channelValue.toString();
    const auto bindingId = bindingValue.toString();
    const auto pointId = pointValue.toString();
    if (channelId.isEmpty() || bindingId.isEmpty() || pointId.isEmpty()
        || m_pointSource.bindings().contains(pointId)) return false;
    if (m_host.runtime().pointStore()->value(PointId{pointId})) return false;
    const auto binding=m_pendingOutputBindings.constFind(bindingId);
    return binding!=m_pendingOutputBindings.cend()
        && binding->first==channelId && binding->second==pointId;
}

void ManagedConfigService::indexPendingOutputs()
{
    using namespace PowerComm::App;
    // Rebuild before every start, including rollback/restore. Do not rescan the
    // whole model for each missing initial output value during startup GI.
    m_pendingOutputBindings.clear();
    const auto &model=m_host.runtime().project();
    QSet<QString> inputs,channels;
    for(const auto &channel:model.channels)
        if(channel.enabled&&(channel.role==ChannelRole::Server||channel.role==ChannelRole::Sender))
            channels.insert(channel.id.value);
    for(const auto &binding:model.bindings)
        if(binding.mode==BindingMode::DataInput)inputs.insert(binding.pointId.value);
    for(const auto &binding:model.bindings)
        if(binding.enabled&&binding.mode==BindingMode::DataOutput
            &&channels.contains(binding.channelId.value)&&!inputs.contains(binding.pointId.value))
            m_pendingOutputBindings.insert(binding.id.value,{binding.channelId.value,binding.pointId.value});
}

bool ManagedConfigService::enableObservationMono(){
 if(m_observationMonoEnabled)return true;if(!m_observationCaptureEnabled||!observationMonoSupported()||!m_captureValid||m_captureId.isEmpty()||m_activeProjectId.isEmpty()||m_actualRevision.isEmpty())return false;
 const auto capture=QUuid::createUuid().toString(QUuid::WithoutBraces),epoch=QUuid::createUuid().toString(QUuid::WithoutBraces);
 // A protocol upgrade starts a distinct durable stream. The previous schema-1
 // stream keeps its original identity and is closed by beginCapture's FIFO;
 // one capture identity must never denote two independently ordered streams.
 if(!flushObservations())return false;
 if(!m_observationQueue->beginCapture({{"projectId",m_activeProjectId},{"nodeId",m_committed?m_committed->context.nodeId:QString{}},{"configRevision",m_actualRevision},{"captureId",capture},{"monotonicEpoch",epoch}},2))return false;
 m_captureId=capture;m_monotonicEpoch=epoch;m_observationSourceTimes.clear();m_observationClock.restart();m_lastObservedInputStoreSequence=0;
 if(m_captureFailureGeneration!=std::numeric_limits<quint64>::max())++m_captureFailureGeneration;
 emit recoveryCaptureInvalidated();
 m_observationMonoEnabled=true;m_observationTimer.start();return true;
}

QJsonObject ManagedConfigService::observationFence(){
 if(!flushObservations())return {};
 if(!m_observationClock.isValid()||m_pointSource.bindings().isEmpty()||m_pointSource.bindings().size()>128)return {};using State=PowerComm::App::ChannelState;QMap<QString,QJsonObject> channels;QJsonArray sources;
 auto points=m_pointSource.bindings().keys();std::sort(points.begin(),points.end());
 for(const auto &pointId:points){const auto &binding=m_pointSource.bindings()[pointId];const auto id=binding.channelId.value;if(!channels.contains(id)){const auto stats=m_host.runtime().channelManager()->statistics({id});QString state="unavailable";quint64 generation=0;if(stats&&stats.value().generation){generation=stats.value().generation;switch(stats.value().state){case State::Stopped:state="stopped";break;case State::Starting:state="starting";break;case State::Connecting:state="connecting";break;case State::Initializing:state="initializing";break;case State::Running:state="running";break;case State::Disconnected:state="disconnected";break;case State::Stopping:state="stopping";break;case State::Error:state="error";break;}}channels.insert(id,{{"channelId",id},{"generation",QString::number(generation)},{"state",state}});}
  auto source=m_observationSourceTimes.value(pointId,QJsonObject{{"sourceGeneration","0"},{"lastRawSequence","0"},{"lastStoreSequence","0"},{"lastMonotonicNanos","0"}});const bool missing=!m_observationSourceTimes.contains(pointId);if(missing){const auto current=m_pointSource.latest().constFind(pointId);QJsonObject projected;if(current!=m_pointSource.latest().cend()&&PointObservationProjector::projectUpdate(*current,binding,current->sequence,&projected))source["sourceGeneration"]=projected["sourceGeneration"];}source["pointId"]=pointId;source["bindingId"]=binding.id.value;source["channelId"]=id;source["validity"]=channels[id]["state"]==QJsonValue("running")&&source["sourceGeneration"]==channels[id]["generation"]&&(missing||source["lastStoreSequence"]!=QJsonValue("0"))?(missing?"baseline":"valid"):channels[id]["state"]==QJsonValue("disconnected")||channels[id]["state"]==QJsonValue("error")?"invalid":"unknown";sources.append(source);
 }
 QJsonArray channelRows;for(const auto &c:channels)channelRows.append(c);const auto now=QDateTime::currentDateTimeUtc();return {{"schemaVersion",1},{"observedTime",QJsonObject{{"seconds",QString::number(now.toSecsSinceEpoch())},{"nanos",now.time().msec()*1000000}}},{"previousSequence","0"},{"previousMonotonicNanos","0"},{"nodeState",(m_host.runtime().state()==ProjectRuntimeState::Running||m_host.runtime().state()==ProjectRuntimeState::Degraded)?"running":"unknown"},{"sources",sources},{"channels",channelRows}};
}

bool ManagedConfigService::canRecoveryAnchor(bool completeCoverage) const
{
    // The first SCADA anchor repository rechecks IEC104 published ownership.
    // Keep other supported point streams available without negotiating anchors.
    for (const auto &binding : m_pointSource.bindings())
        if (!std::holds_alternative<PowerComm::App::Iec104Address>(binding.address)) return false;
    return m_captureValid && !m_captureId.isEmpty() && m_eventQueue
        && m_pointSource.canStream()
        && (!m_observationMonoEnabled||completeCoverage||m_pointSource.latest().size()==m_pointSource.bindings().size())
        && m_eventQueue->status().value(QStringLiteral("ready")).toBool()
        && m_eventQueue->status().value(QStringLiteral("failedOperations")).toInteger()
            == m_captureQueueFailureGeneration;
}

bool ManagedConfigService::attachCapture(const QString &projectId,
    const QString &nodeId, const QString &revision)
{
    m_protocolEvents.setContext(projectId,nodeId,revision);
    invalidateCapture();
    m_captureId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    if(m_observationQueue&&m_observationCaptureEnabled){
        m_monotonicEpoch=QUuid::createUuid().toString(QUuid::WithoutBraces);m_observationClock.start();
        const bool mono=false;
        if(!m_observationQueue->beginCapture({{"projectId",projectId},{"nodeId",nodeId},{"configRevision",revision},{"captureId",m_captureId},{"monotonicEpoch",m_monotonicEpoch}},mono?2:1))m_observationQueue->invalidate();
        if(mono)m_observationTimer.start();
    }
    if (!m_eventQueue) return true;
    const bool shared = m_pointSource.canStream();
    if (!m_eventCollector.attach(&m_host.runtime(), m_eventQueue,
        projectId, nodeId, revision, shared)) return false;
    m_captureQueueFailureGeneration = m_eventQueue->status()
        .value(QStringLiteral("failedOperations")).toInteger();
    m_captureValid = shared;
    return true;
}

bool ManagedConfigService::writeResult(const ConfigContext &context,
                                       ConfigPhase phase, QString errorCode,
                                       QByteArray *payload, QString *error) const
{
    return ConfigPublicationCodec::encodeResult(
        {context, phase, m_actualRevision, std::move(errorCode)}, payload, error);
}

bool ManagedConfigService::prepare(
    QByteArrayView payload, const ForwardWelcome &trustedWelcome,
    QByteArray *resultPayload,
    std::shared_ptr<PowerComm::App::EndpointFactory> factory,
    const QSet<QString> &trustedCapabilities, QString *error)
{
    if (!resultPayload) return false;
    PrepareConfig request;
    if (!ConfigPublicationCodec::decodePrepare(payload, &request, error)) return false;
    if (request.projectModelJson.size() > 16 * 1024 * 1024
        && (!trustedCapabilities.contains(QStringLiteral("largeSingleModelV1"))
            || !trustedWelcome.negotiatedCapabilities.contains(QStringLiteral("largeSingleModelV1")))) {
        if (error) *error = QStringLiteral("LARGE_SINGLE_MODEL_NOT_NEGOTIATED");
        return false;
    }
    return prepareRequest(std::move(request),std::nullopt,trustedWelcome,resultPayload,std::move(factory),trustedCapabilities,error);
}

bool ManagedConfigService::stageBundleBlock(const ConfigContext &c,const PowerComm::ForwardWire::RuntimeBundleManifest &manifest,
    qsizetype index,QByteArrayView bytes,const ForwardWelcome &welcome,QString *error)
{
    const auto root=bundleStagingPath(c,manifest,welcome);
    return root && !QFileInfo(*root).isSymLink() && QDir().mkpath(*root)
        && RuntimeBundleStore(*root).stageBlock(c.publicationId,manifest,index,bytes,error);
}

std::optional<QString> ManagedConfigService::bundleStagingPath(const ConfigContext &c,
    const PowerComm::ForwardWire::RuntimeBundleManifest &manifest,const ForwardWelcome &welcome) const
{
    if(!m_snapshotStore.enabled()||m_activating||m_restoring||m_actualUnknown
        ||!ConfigPublicationCodec::matchesWelcome(c,welcome)||c.projectId!=manifest.projectId||c.nodeId!=manifest.nodeId
        ||c.configRevision!=manifest.revisionId||c.modelSha256!=QCryptographicHash::hash(PowerComm::ForwardWire::encodeRuntimeBundleManifest(manifest),QCryptographicHash::Sha256).toHex()
        ||!welcome.negotiatedCapabilities.contains("runtimeBundleV1")||!welcome.negotiatedCapabilities.contains("partitionedPointStreamV1")
        ||(manifest.schemaVersion==2&&!welcome.negotiatedCapabilities.contains("pointSnapshotCompactV2"))
        ||(!manifest.iec104ControlInventory.isEmpty()&&!welcome.negotiatedCapabilities.contains("iec104ControlInventoryV1")))return std::nullopt;
    return m_snapshotStore.bundleDirectory();
}

bool ManagedConfigService::prepareBundle(PrepareConfig metadata,PowerComm::ForwardWire::RuntimeBundle bundle,
    const ForwardWelcome &welcome,QByteArray *result,std::shared_ptr<PowerComm::App::EndpointFactory> factory,
    const QSet<QString> &capabilities,QString *error)
{
    return prepareBundleChecked(std::move(metadata),std::move(bundle),welcome,result,std::move(factory),capabilities,error,false);
}

bool ManagedConfigService::prepareStagedBundle(PrepareConfig metadata,PowerComm::ForwardWire::RuntimeBundle bundle,
    PowerComm::ForwardModel::DecodedRuntimeBundle decoded,
    const ForwardWelcome &welcome,QByteArray *result,std::shared_ptr<PowerComm::App::EndpointFactory> factory,
    const QSet<QString> &capabilities,QString *error)
{
    return prepareBundleChecked(std::move(metadata),std::move(bundle),welcome,result,std::move(factory),capabilities,error,true,std::move(decoded));
}

bool ManagedConfigService::prepareBundleChecked(PrepareConfig metadata,PowerComm::ForwardWire::RuntimeBundle bundle,
    const ForwardWelcome &welcome,QByteArray *result,std::shared_ptr<PowerComm::App::EndpointFactory> factory,
    const QSet<QString> &capabilities,QString *error,bool alreadyValidatedAndStaged,
    std::optional<PowerComm::ForwardModel::DecodedRuntimeBundle> decoded)
{
    const auto &m=bundle.manifest;const auto &c=metadata.context;
    static const QRegularExpression id("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$");
    if(!id.match(metadata.initiatedBy).hasMatch()||!id.match(c.instanceId).hasMatch()
        ||!id.match(c.publicationId).hasMatch()||!c.sessionEpoch||metadata.requiredCapabilities.size()>32
        ||(!metadata.expectedActualRevision.isEmpty()&&!id.match(metadata.expectedActualRevision).hasMatch()))return false;

    if(!result||!metadata.projectModelJson.isEmpty()||c.projectId!=m.projectId||c.nodeId!=m.nodeId||c.configRevision!=m.revisionId
        ||c.modelSha256!=QCryptographicHash::hash(PowerComm::ForwardWire::encodeRuntimeBundleManifest(m),QCryptographicHash::Sha256).toHex())return false;
    for(const auto cap:{"runtimeBundleV1","partitionedPointStreamV1"})
        if(!metadata.requiredCapabilities.contains(cap)||!capabilities.contains(cap)||!welcome.negotiatedCapabilities.contains(cap))
            return writeResult(c,ConfigPhase::Rejected,"UNSUPPORTED_OPERATION",result,error);
    if(PowerComm::ForwardWire::runtimeBundleHasMms(bundle))
        for(const auto cap:{"iec61850BundleV1","iec61850ResourcesV1","iec61850DataV1"})
            if(!metadata.requiredCapabilities.contains(cap)||!capabilities.contains(cap)||!welcome.negotiatedCapabilities.contains(cap))
                return writeResult(c,ConfigPhase::Rejected,"UNSUPPORTED_OPERATION",result,error);
    if(m.schemaVersion==2&&(!metadata.requiredCapabilities.contains("pointSnapshotCompactV2")
        ||!capabilities.contains("pointSnapshotCompactV2")||!welcome.negotiatedCapabilities.contains("pointSnapshotCompactV2")))
        return writeResult(c,ConfigPhase::Rejected,"UNSUPPORTED_OPERATION",result,error);
    if(!m.iec104ControlInventory.isEmpty()&&(!metadata.requiredCapabilities.contains("iec104ControlInventoryV1")
        ||!capabilities.contains("iec104ControlInventoryV1")||!welcome.negotiatedCapabilities.contains("iec104ControlInventoryV1")))
        return writeResult(c,ConfigPhase::Rejected,"UNSUPPORTED_OPERATION",result,error);
    return prepareRequest(std::move(metadata),std::move(bundle),welcome,result,std::move(factory),capabilities,error,alreadyValidatedAndStaged,std::move(decoded));
}

bool ManagedConfigService::prepareRequest(PrepareConfig request,std::optional<PowerComm::ForwardWire::RuntimeBundle> bundle,
    const ForwardWelcome &trustedWelcome,QByteArray *resultPayload,std::shared_ptr<PowerComm::App::EndpointFactory> factory,
    const QSet<QString> &trustedCapabilities,QString *error,bool alreadyValidatedAndStaged,
    std::optional<PowerComm::ForwardModel::DecodedRuntimeBundle> decoded)
{
    const ConfigContext &context = request.context;
    if (!ConfigPublicationCodec::matchesWelcome(context, trustedWelcome))
        return writeResult(context, ConfigPhase::Rejected,
                           QStringLiteral("STALE_SESSION"), resultPayload, error);
    const auto modelObject = QJsonDocument::fromJson(request.projectModelJson).object();
    if (modelObject.contains("ev8000Outputs")
        && (!trustedCapabilities.contains(QStringLiteral("ev8000PointOutputV1"))
            || !trustedWelcome.negotiatedCapabilities.contains(QStringLiteral("ev8000PointOutputV1"))
            || !request.requiredCapabilities.contains(QStringLiteral("ev8000PointOutputV1"))))
        return writeResult(context, ConfigPhase::Rejected,
                           QStringLiteral("UNSUPPORTED_OPERATION"), resultPayload, error);
    if (modelObject.contains("scadaDerivedInputs")
        && (!derivedInputsAvailable()
            || !trustedCapabilities.contains(QStringLiteral("derivedPointInputV1"))
            || !trustedWelcome.negotiatedCapabilities.contains(QStringLiteral("derivedPointInputV1"))
            || !request.requiredCapabilities.contains(QStringLiteral("derivedPointInputV1"))))
        return writeResult(context, ConfigPhase::Rejected,
                           QStringLiteral("UNSUPPORTED_OPERATION"), resultPayload, error);
    if (modelObject.contains("scadaMmsAcquisitionV1") &&
        (modelObject["scadaMmsAcquisitionV1"]!=QJsonValue(true)||!request.requiredCapabilities.contains("iec61850EngineeringV1")
        ||!trustedWelcome.negotiatedCapabilities.contains("iec61850EngineeringV1")))
        return writeResult(context,ConfigPhase::Rejected,"UNSUPPORTED_OPERATION",resultPayload,error);
    if (modelObject.contains("iec61850Resources")
        && (!trustedWelcome.negotiatedCapabilities.contains("iec61850ResourcesV1")
            || !request.requiredCapabilities.contains("iec61850ResourcesV1")
            || !trustedWelcome.negotiatedCapabilities.contains("iec61850DataV1")
            || !request.requiredCapabilities.contains("iec61850DataV1")))
        return writeResult(context, ConfigPhase::Rejected,
                           QStringLiteral("UNSUPPORTED_OPERATION"), resultPayload, error);
    if (trustedWelcome.expectedConfigRevisions.value(context.projectId)
        != request.expectedActualRevision)
        return writeResult(context, ConfigPhase::Rejected,
                           QStringLiteral("REVISION_CONFLICT"), resultPayload, error);
    for (const QString &capability : request.requiredCapabilities) {
        const bool optional = capability == QStringLiteral("iec61850EngineeringV1") || capability == QStringLiteral("iec61850BundleV1") || capability == QStringLiteral("iec61850ResourcesV1")
            || capability == QStringLiteral("iec61850DataV1")
            || capability == QStringLiteral("alarmRecoveryAnchorV1")
            || capability == QStringLiteral("pointSnapshotCompactV2")
            || capability == QStringLiteral("derivedPointInputV1") || capability == QStringLiteral("networkDiagnosticsV1") || capability == QStringLiteral("protocolEventsV1")
            || capability == QStringLiteral("ev8000PointOutputV1")
            || capability == QStringLiteral("iec104ControlInventoryV1")
            || capability == QStringLiteral("controlProtocolV1") || capability == QStringLiteral("controlProtocolFeedbackV1")
            || capability == QStringLiteral("controlProtocolSceneV1") || capability == QStringLiteral("controlAutomaticProtocolV1")
            || capability == QStringLiteral("controlProtocolJournalQueryV1") || capability == QStringLiteral("controlProtocolReleaseV1")
            || capability == QStringLiteral("controlContextV1") || capability == QStringLiteral("controlSimulationV1") || capability == QStringLiteral("controlAutomaticSimulationV1") || capability == QStringLiteral("channelStateV1") || capability == QStringLiteral("recoveryObservationsV2");
        if (!trustedCapabilities.contains(capability)
            || (optional && !trustedWelcome.negotiatedCapabilities.contains(capability)))
            return writeResult(context, ConfigPhase::Rejected,
                               QStringLiteral("UNSUPPORTED_OPERATION"), resultPayload, error);
    }
    if (m_actualUnknown)
        return writeResult(context, ConfigPhase::ActualUnknown,
                           QStringLiteral("ACTUAL_UNKNOWN"), resultPayload, error);
    if (m_activating || m_restoring
        || request.expectedActualRevision != m_actualRevision)
        return writeResult(context, ConfigPhase::Rejected,
                           QStringLiteral("REVISION_CONFLICT"), resultPayload, error);
    if (!m_activeProjectId.isEmpty() && m_activeProjectId != context.projectId)
        return writeResult(context, ConfigPhase::Rejected,
                           QStringLiteral("REVISION_CONFLICT"), resultPayload, error);
    if (m_prepared && m_prepared->context.configRevision == m_actualRevision)
        m_prepared.reset();
    if (m_prepared) {
        if (ConfigPublicationCodec::samePublication(m_prepared->context, context))
            return writeResult(context, ConfigPhase::Prepared, {}, resultPayload, error);
        return writeResult(context, ConfigPhase::Rejected,
                           QStringLiteral("REVISION_CONFLICT"), resultPayload, error);
    }
    if(bundle) {
        // A new real-time deployment cannot silently convert a legacy runtime.
        if(!m_snapshotStore.enabled()||(m_committed&&!m_committedBundle))
            return writeResult(context,ConfigPhase::Rejected,"UNSUPPORTED_OPERATION",resultPayload,error);
        if (!alreadyValidatedAndStaged) {
            const auto root=m_snapshotStore.bundleDirectory();
            if(QFileInfo(root).isSymLink()||!QDir().mkpath(root)
                ||!RuntimeBundleStore(root).stage(context.publicationId,*bundle,error,&decoded))
                return writeResult(context,ConfigPhase::Rejected,"INVALID_CONFIG",resultPayload,error);
        }
        if (!decoded || decoded->iec104ControlInventory!=bundle->manifest.iec104ControlInventory)
            return writeResult(context,ConfigPhase::Rejected,"INVALID_CONFIG",resultPayload,error);
        if (!decoded->iec104ControlInventory.isEmpty())
            qInfo()<<"IEC104_CONTROL_INVENTORY_STAGED"<<context.configRevision
                <<decoded->iec104ControlInventory.value("rows").toArray().size();
        m_preparedModel=std::move(decoded);
        m_preparedBundle=std::move(bundle->manifest);m_preparedFactory=std::move(factory);m_prepared=std::move(request);
        return writeResult(m_prepared->context,ConfigPhase::Prepared,{},resultPayload,error);
    }
    if(m_committedBundle)return writeResult(context,ConfigPhase::Rejected,"UNSUPPORTED_OPERATION",resultPayload,error);
    m_preparedBundle.reset();
    // Preflight never touches the live host or binds an endpoint socket.
    ForwardRuntimeHost staging;
    auto &candidate = m_actualRevision.isEmpty() ? m_host : staging;
    const auto loaded = candidate.load(request.projectModelJson, factory, true);
    ManagedPointSource source;
    if (!loaded || !source.attach(&candidate.runtime()))
        return writeResult(context, ConfigPhase::Rejected,
                           QStringLiteral("INVALID_CONFIG"), resultPayload, error);
    bool enabledChannel = false;
    for (const auto &channel : candidate.runtime().project().channels)
        enabledChannel = enabledChannel || channel.enabled;
    if (!enabledChannel)
        return writeResult(context, ConfigPhase::Rejected,
                           QStringLiteral("INVALID_CONFIG"), resultPayload, error);
    if (m_actualRevision.isEmpty()) m_pointSource.attach(&m_host.runtime());
    m_preparedFactory = std::move(factory);
    m_prepared = std::move(request);
    return writeResult(m_prepared->context, ConfigPhase::Prepared, {}, resultPayload, error);
}

bool ManagedConfigService::activate(QByteArrayView payload,
                                    const ForwardWelcome &trustedWelcome,
                                    QString *error)
{
    ActivateConfig request;
    if (!ConfigPublicationCodec::decodeActivate(payload, &request, error)) return false;
    const ConfigContext &context = request.context;
    QByteArray result;
    if (!ConfigPublicationCodec::matchesWelcome(context, trustedWelcome)) {
        if (!writeResult(context, ConfigPhase::Rejected,
                         QStringLiteral("STALE_SESSION"), &result, error)) return false;
        emit resultReady(result);
        return true;
    }
    if (m_actualUnknown) {
        if (!writeResult(context, ConfigPhase::ActualUnknown,
                         QStringLiteral("ACTUAL_UNKNOWN"), &result, error)) return false;
        emit resultReady(result);
        return true;
    }
    if (!m_prepared
        || trustedWelcome.expectedConfigRevisions.value(context.projectId)
               != m_prepared->expectedActualRevision
        || !ConfigPublicationCodec::samePublication(m_prepared->context, context)) {
        if (!writeResult(context, ConfigPhase::Rejected,
                         QStringLiteral("NOT_PREPARED"), &result, error)) return false;
        emit resultReady(result);
        return true;
    }
    if (m_actualRevision == context.configRevision) {
        const ConfigPhase phase = m_actualRevision == context.configRevision
            ? ConfigPhase::Applied : ConfigPhase::Rejected;
        const QString code = phase == ConfigPhase::Applied
            ? QString{} : QStringLiteral("REVISION_CONFLICT");
        if (!writeResult(context, phase, code, &result, error)) return false;
        emit resultReady(result);
        return true;
    }
    if (m_activating || m_restoring) {
        if (!writeResult(context, ConfigPhase::Rejected,
                         QStringLiteral("REVISION_CONFLICT"), &result, error)) return false;
        emit resultReady(result);
        return true;
    }
    m_activating = true;
    m_transition = Transition::StopCandidate;
    emit activationStarting();
    invalidateCapture();
    m_activationDeadline.start((m_preparedBundle||m_committedBundle)?bundleActivationTimeout(m_preparedBundle,m_committedBundle):m_legacyActivationTimeoutMs);
    m_pointSource.detach();
    m_eventCollector.detach();
    if (m_host.runtime().state() == ProjectRuntimeState::Empty
        || m_host.runtime().state() == ProjectRuntimeState::Ready
        || m_host.runtime().state() == ProjectRuntimeState::Stopped) {
        advanceActivation();
    } else if (!stopWithTestTrace(m_host,"replace_active_runtime")) {
        activationFailed();
    }
    return true;
}

bool ManagedConfigService::restore(
    QStringView expectedNodeId,
    std::shared_ptr<PowerComm::App::EndpointFactory> factory, QString *error)
{
    if (m_restoring || m_activating || !m_actualRevision.isEmpty()
        || m_actualUnknown || m_prepared)
        return false;
    m_restoreAttempted=true;
    ManagedConfigSnapshot snapshot;
    if (!m_snapshotStore.load(&snapshot, error)) {
        m_actualUnknown = true;
        return false;
    }
    if (expectedNodeId.isEmpty() || snapshot.nodeId != expectedNodeId) {
        m_actualUnknown = true;
        if (error) *error = QStringLiteral("已应用配置快照节点不匹配");
        return false;
    }
    m_committedFactory = factory;
    PrepareConfig committed;
    committed.context.projectId = snapshot.projectId;
    committed.context.nodeId = snapshot.nodeId;
    committed.context.publicationId = snapshot.publicationId;
    committed.context.configRevision = snapshot.configRevision;
    committed.projectModelJson = snapshot.projectModelJson;
    m_committed = committed;
    if(snapshot.partitioned) {
        struct RestoreBundleResult {
            std::optional<CommittedRuntimeBundle> saved;
            std::optional<PowerComm::ForwardModel::DecodedRuntimeBundle> decoded;
        };
        const auto result=std::make_shared<RestoreBundleResult>();
        const auto root=m_snapshotStore.bundleDirectory();
        const auto node=expectedNodeId.toString();
        m_restoreRevision=snapshot.configRevision;m_restoreProjectId=snapshot.projectId;m_restoring=true;
        m_activationDeadline.start(120000);
        m_bundleIo.start(QRunnable::create([this,result,root,snapshot,node,factory=std::move(factory)]() mutable {
            try {
                result->saved=RuntimeBundleStore(root).committed(nullptr,&result->decoded);
                const auto &saved=result->saved;
                if(!saved||!result->decoded||saved->receipt.publicationId!=snapshot.publicationId
                    ||saved->receipt.manifestSha256!=snapshot.manifestSha256
                    ||saved->receipt.generation!=snapshot.bundleGeneration||saved->bundle.manifest.projectId!=snapshot.projectId
                    ||saved->bundle.manifest.revisionId!=snapshot.configRevision||saved->bundle.manifest.nodeId!=node)
                    result->saved.reset();
            } catch (...) { result->saved.reset(); }
            QMetaObject::invokeMethod(this,[this,result,snapshot,factory=std::move(factory)]() mutable {
                if (!m_restoring) return;
                if (!result->saved||!result->decoded||!m_host.loadRealtimeModel(*result->decoded,std::move(factory))) {
                    m_restoring=false;m_actualUnknown=true;m_activationDeadline.stop();emit restored(false);return;
                }
                m_activePlan=result->decoded->plan;m_committedModel=std::move(result->decoded);
                m_committedBundle=std::move(result->saved->bundle.manifest);m_bundleGeneration=result->saved->receipt.generation;
                m_activationDeadline.start(bundleActivationTimeout({},m_committedBundle));
                m_committed->context.modelSha256=snapshot.manifestSha256;
                if (!m_pointSource.attach(&m_host.runtime(),&*m_activePlan)
                    || (m_eventQueue&&!m_eventCollector.attach(&m_host.runtime(),m_eventQueue,snapshot.projectId,snapshot.nodeId,snapshot.configRevision,true))) {
                    m_restoring=false;m_actualUnknown=true;m_activationDeadline.stop();emit restored(false);return;
                }
                const auto started=m_host.start();
                if(!started&&m_restoring){m_restoring=false;m_actualUnknown=true;m_activationDeadline.stop();emit restored(false);}
            },Qt::QueuedConnection);
        }));
        return true;
    }
    const auto loaded = m_host.load(snapshot.projectModelJson, std::move(factory));
    if (!loaded) {
        m_actualUnknown = true;
        if (error) *error = QStringLiteral("已应用配置快照运行模型无效");
        return false;
    }
    if (!m_pointSource.attach(&m_host.runtime())) {
        m_actualUnknown = true;
        if (error) *error = QStringLiteral("无法订阅已应用工程的点值来源");
        return false;
    }
    bool enabledChannel = false;
    for (const auto &channel : m_host.runtime().project().channels)
        enabledChannel = enabledChannel || channel.enabled;
    if (!enabledChannel) {
        m_actualUnknown = true;
        if (error) *error = QStringLiteral("已应用配置快照无启用通道");
        return false;
    }
    if (!attachCapture(snapshot.projectId, snapshot.nodeId, snapshot.configRevision)) {
        m_actualUnknown = true;
        if (error) *error = QStringLiteral("无法订阅SOE持久事件采集");
        return false;
    }
    m_restoreRevision = snapshot.configRevision;
    m_restoreProjectId = snapshot.projectId;
    m_restoring = true;
    m_activationDeadline.start((m_preparedBundle||m_committedBundle)?120000:m_legacyActivationTimeoutMs);
    const auto started = m_host.start();
    if (!started && m_restoring) {
        m_restoring = false;
        m_actualUnknown = true;
        m_activationDeadline.stop();
        (void)stopWithTestTrace(m_host,"restore_start_failed");
        emit restored(false);
    }
    return bool(started);
}

void ManagedConfigService::revokeSession()
{
    m_host.invalidateDerivedInputs(true);
    // An accepted activation completes locally even when its reply is lost.
    // Re-handshake reports only the revision whose snapshot was committed.
    if (!m_activating) { m_prepared.reset(); m_preparedBundle.reset(); m_preparedModel.reset(); }
}

void ManagedConfigService::advanceActivation()
{
    if (!m_activating) return;
    const bool rollback = m_transition == Transition::StopRollback;
    if (!rollback && m_transition != Transition::StopCandidate) return;
    const auto &request = rollback ? m_committed : m_prepared;
    m_transition = rollback ? Transition::StartRollback : Transition::StartCandidate;
    m_pointSource.detach();
    m_eventCollector.detach();
    const auto &bundle=rollback?m_committedBundle:m_preparedBundle;
    m_activePlan.reset();
    if(bundle) {
        const auto &decoded=rollback?m_committedModel:m_preparedModel;
        QElapsedTimer timing;timing.start();
        if(!request||!decoded||!m_host.loadRealtimeModel(*decoded,rollback?m_committedFactory:m_preparedFactory)) {activationFailed();return;}
        qInfo()<<"BUNDLE_RUNTIME_LOADED_MS"<<timing.restart();
        m_activePlan=decoded->plan;
        if(!m_pointSource.attach(&m_host.runtime(),&*m_activePlan)
            ||(m_eventQueue&&!m_eventCollector.attach(&m_host.runtime(),m_eventQueue,request->context.projectId,request->context.nodeId,request->context.configRevision,true))
            ||!m_host.start())activationFailed();
        qInfo()<<"BUNDLE_RUNTIME_START_SUBMITTED_MS"<<timing.elapsed();
        return;
    }
    if (!request || !m_host.load(request->projectModelJson,
                                rollback ? m_committedFactory : m_preparedFactory)
        || !m_pointSource.attach(&m_host.runtime())
        || !attachCapture(request->context.projectId, request->context.nodeId,
                          request->context.configRevision)
        || !m_host.start())
        activationFailed();
}

void ManagedConfigService::activationFailed()
{
    if(m_preparedBundle)qWarning()<<"BUNDLE_ACTIVATION_FAILED"<<int(m_transition)<<int(m_host.runtime().state())<<m_bundleCommitPending;
    if (!m_activating) return;
    if (m_bundleCommitPending) {
        // A worker may have committed the durable pointer even if its result
        // has not returned. Fence its callback and require reconciliation.
        m_bundleCommitPending=false;
        m_committed.reset();m_committedBundle.reset();m_committedModel.reset();
    }
    invalidateCapture();
    m_pointSource.detach();
    m_eventCollector.detach();
    if (m_committed && m_transition != Transition::StopRollback
        && m_transition != Transition::StartRollback) {
        m_transition = Transition::StopRollback;
        m_activationDeadline.start((m_preparedBundle||m_committedBundle)?bundleActivationTimeout(m_preparedBundle,m_committedBundle):m_legacyActivationTimeoutMs);
        if (m_host.runtime().state() == ProjectRuntimeState::Stopped
            || m_host.runtime().state() == ProjectRuntimeState::Ready) {
            QTimer::singleShot(0, this, &ManagedConfigService::advanceActivation);
        } else if (!stopWithTestTrace(m_host,"rollback_previous_runtime")) {
            activationFailed();
        }
        return;
    }
    m_activating = false;
    m_actualUnknown = true;
    m_actualRevision.clear();
    m_activeProjectId.clear();
    m_transition = Transition::None;
    m_activationDeadline.stop();
    (void)stopWithTestTrace(m_host,"activation_failed");
    finish(ConfigPhase::ActualUnknown, QStringLiteral("ACTUAL_UNKNOWN"));
}

void ManagedConfigService::finishActivation()
{
    m_committed=m_prepared;
    m_committedFactory=m_preparedFactory;
    m_actualRevision=m_prepared->context.configRevision;
    m_activeProjectId=m_prepared->context.projectId;
    m_activating=false;
    m_transition=Transition::None;
    m_activationDeadline.stop();
    logActiveIec104ControlInventory();
    finish(ConfigPhase::Applied);
}

void ManagedConfigService::finish(ConfigPhase phase, QString errorCode)
{
    if (!m_prepared) return;
    QByteArray result;
    if (writeResult(m_prepared->context, phase, std::move(errorCode), &result))
        emit resultReady(result);
}

QJsonObject ManagedConfigService::activeIec104ControlInventory() const
{
    const auto state=m_host.runtime().state();
    if(isApplying()||m_actualUnknown||!m_committed||!m_committedBundle||!m_committedModel||!m_activePlan
        ||!m_bundleGeneration||m_actualRevision!=m_committed->context.configRevision
        ||m_activeProjectId!=m_committed->context.projectId
        ||(state!=ProjectRuntimeState::Running&&state!=ProjectRuntimeState::Degraded))return {};
    return m_committedModel->iec104ControlInventory;
}

QJsonObject ManagedConfigService::activeIec104ControlInventoryStatus() const
{
    const auto loaded=activeIec104ControlInventory();
    if(loaded.isEmpty())return {};
    const auto digest=PowerComm::ForwardWire::runtimeBundleIec104ControlInventorySha256(*m_committedBundle);
    return {{"revisionId",m_actualRevision},{"publicationId",m_committed->context.publicationId},
        {"bundleGeneration",QString::number(m_bundleGeneration)},{"rows",loaded.value("rows").toArray().size()},
        {"inventorySha256",QString::fromLatin1(digest)},{"executionEnabled",false}};
}

void ManagedConfigService::logActiveIec104ControlInventory() const
{
    const auto status=activeIec104ControlInventoryStatus();
    if(!status.isEmpty())qInfo().noquote()<<"IEC104_CONTROL_INVENTORY_LOADED"
        <<QJsonDocument(status).toJson(QJsonDocument::Compact);
}

bool ManagedConfigService::configStateResponse(
    QByteArrayView query, const ForwardWelcome &welcome, QByteArray *response)
{
    if (!response || query.empty() || query.size() > 4096) return false;
    const auto document = QJsonDocument::fromJson(query.toByteArray());
    if (!document.isObject()) return false;
    const auto object = document.object();
    static const QRegularExpression id(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    const auto requestId = object.value("requestId").toString();
    const auto projectId = object.value("projectId").toString();
    if (object.size() != 8 || object.value("protocolVersion") != "1"
        || object.value("schemaVersion") != 1 || object.value("messageType") != "QueryConfigState"
        || !id.match(requestId).hasMatch() || !id.match(projectId).hasMatch()
        || object.value("nodeId") != welcome.nodeId || object.value("instanceId") != welcome.instanceId
        || object.value("sessionEpoch") != QString::number(welcome.sessionEpoch)
        || !welcome.expectedConfigRevisions.contains(projectId)) return false;
    // m_committed is installed only after snapshot commit, or validated snapshot
    // restore. Never derive a proof from a candidate or an in-progress runtime.
    const bool committed = m_snapshotStore.enabled() && !isApplying() && !m_actualUnknown
        && m_committed && m_activeProjectId == projectId
        && m_committed->context.nodeId == welcome.nodeId
        && id.match(m_committed->context.publicationId).hasMatch()
        && m_actualRevision == m_committed->context.configRevision
        && (m_host.runtime().state() == PowerComm::App::ProjectRuntimeState::Running
            || m_host.runtime().state() == PowerComm::App::ProjectRuntimeState::Degraded);
    const auto runtimeState=m_host.runtime().state();
    const bool empty=welcome.negotiatedCapabilities.contains("configEmptyStateV1")
        && welcome.expectedConfigRevisions.value(projectId).isEmpty() && !m_restoreAttempted
        && !m_committed && !isApplying() && m_actualRevision.isEmpty() && m_activeProjectId.isEmpty()
        && (runtimeState==PowerComm::App::ProjectRuntimeState::Stopped || runtimeState==PowerComm::App::ProjectRuntimeState::Empty)
        && m_snapshotStore.confirmedAbsent();
    if(empty) {m_actualUnknown=false; m_prepared.reset();}
    QJsonObject result = object;
    result["messageType"] = "ConfigState";
    result["state"] = committed ? "committed" : empty ? "empty" : "unknown";
    result["publicationId"] = committed ? QJsonValue(m_committed->context.publicationId) : QJsonValue(QJsonValue::Null);
    result["actualRevision"] = committed ? QJsonValue(m_actualRevision) : QJsonValue(QJsonValue::Null);
    result["modelSha256"] = committed
        ? QJsonValue(QString::fromLatin1((m_committedBundle ? m_committed->context.modelSha256 : QCryptographicHash::hash(m_committed->projectModelJson, QCryptographicHash::Sha256).toHex())))
        : QJsonValue(QJsonValue::Null);
    *response = QJsonDocument(result).toJson(QJsonDocument::Compact);
    return true;
}

} // namespace PowerCommForwarder::Scada
