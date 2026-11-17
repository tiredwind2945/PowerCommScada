#include "powercommscada/integration/forward/LocalForwardCoordinator.h"
#include "powercommscada/integration/forward/LocalForwardRuntimeModel.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QThread>
#include <limits>

namespace powercommscada::integration::forward_ {
namespace {
using Store = PowerCommForwarder::LocalForwardConfigStore;
using Coordinator = LocalForwardCoordinator;
Coordinator::Status runtimeFailure(const LocalRuntimeClient::Result &r) {
    return r.unknown ? Coordinator::Status::Unknown : Coordinator::Status::RuntimeError;
}
bool active(const QString &state) { return state == "running" || state == "starting" || state == "degraded"; }
bool hasEnabledChannels(const QJsonObject &configuration) {
    for (const auto &key : {"channels","destinations"})
        for (const auto &value : configuration.value(key).toArray())
            if (value.toObject().value("enabled").toBool(true)) return true;
    return false;
}
}
LocalForwardCoordinator::LocalForwardCoordinator(Store &store, QString path) : m_store(store), m_client(std::move(path)) {}
LocalRuntimeClient::Result LocalForwardCoordinator::runtimeStatus() {
    QString error;
    if (!m_client.connected() && !m_client.connectToRuntime(&error)) return {false,true,"CONNECT_FAILED",{},{},{},0};
    return m_client.status();
}
LocalRuntimeClient::Result LocalForwardCoordinator::stopUntilStopped(LocalRuntimeClient::Result current) {
    if (!current.ok || current.state == "stopped") return current;
    current = m_client.stop(); if (!current.ok) return current;
    QElapsedTimer timeout; timeout.start();
    while (current.ok && current.state != "stopped" && timeout.elapsed() < 15000) {
        QThread::msleep(20); current = m_client.status();
    }
    if (current.ok && current.state != "stopped") return {false,true,"STOP_TIMEOUT",current.state,current.instanceId,current.configSha256,current.generation};
    return current;
}
LocalForwardCoordinator::Result LocalForwardCoordinator::activateSaved(const Snapshot &saved, const LocalRuntimeClient::Result &current) {
    if (saved.generation == 0) {
        const auto stopped = stopUntilStopped(current);
        return {stopped.ok ? Status::Ok : runtimeFailure(stopped),saved,stopped.state,stopped.code,true};
    }
    if (current.generation == saved.generation && current.configSha256.toLatin1() == saved.sha256 && active(current.state))
        return {Status::Ok,saved,current.state,"OK",true};
    const auto model = buildLocalForwardRuntimeModel(saved.configuration);
    if (!model.ok()) return {Status::Invalid,saved,current.state,model.error,true};
    auto step = m_client.prepare(saved.generation,saved.sha256,model.model);
    if (!step.ok) return {runtimeFailure(step),saved,step.state,step.code,true};
    step = stopUntilStopped(step);
    if (!step.ok) return {runtimeFailure(step),saved,step.state,step.code,true};
    step = m_client.activate(saved.generation,saved.sha256);
    return {step.ok ? Status::Ok : runtimeFailure(step),saved,step.state,step.code,true};
}
LocalForwardCoordinator::Result LocalForwardCoordinator::reconcile() {
    const auto current = m_store.read();
    if (!current.ok()) return {Status::StorageError,{}, {},current.error,false};
    const auto runtime = runtimeStatus();
    if (!runtime.ok) return {runtimeFailure(runtime),current.snapshot,runtime.state,runtime.code,true};
    return activateSaved(current.snapshot,runtime);
}
LocalForwardCoordinator::Result LocalForwardCoordinator::inspect() {
    const auto saved = m_store.read();
    if (!saved.ok()) return {Status::StorageError,{}, {},saved.error,false};
    return inspectSnapshot(saved.snapshot);
}
LocalForwardCoordinator::Result LocalForwardCoordinator::inspectSnapshot(const Snapshot &snapshot) {
    const auto runtime = runtimeStatus();
    if (!runtime.ok) return {runtimeFailure(runtime),snapshot,runtime.state,runtime.code,true,runtime.error,runtime.soeRetained,runtime.soeDropped,runtime.pointDropped,runtime.soeEpoch,runtime.soeFirst,runtime.soeNext,runtime.soeRejected};
    const bool blank = snapshot.generation == 0 && runtime.generation == 0 && runtime.state == "stopped";
    if (!blank && (runtime.generation != snapshot.generation || runtime.configSha256.toLatin1() != snapshot.sha256))
        return {Status::RuntimeError,snapshot,runtime.state,"RUNTIME_MISMATCH",true,runtime.error,runtime.soeRetained,runtime.soeDropped,runtime.pointDropped,runtime.soeEpoch,runtime.soeFirst,runtime.soeNext,runtime.soeRejected};
    if (runtime.state == "error" || (runtime.state == "stopped" && hasEnabledChannels(snapshot.configuration)))
        return {Status::RuntimeError,snapshot,runtime.state,"SAVED_NOT_RUNNING",true,runtime.error,runtime.soeRetained,runtime.soeDropped,runtime.pointDropped,runtime.soeEpoch,runtime.soeFirst,runtime.soeNext,runtime.soeRejected};
    return {Status::Ok,snapshot,runtime.state,"OK",true,runtime.error,runtime.soeRetained,runtime.soeDropped,runtime.pointDropped,runtime.soeEpoch,runtime.soeFirst,runtime.soeNext,runtime.soeRejected};
}
LocalForwardCoordinator::PointReadResult LocalForwardCoordinator::readPoints(const Snapshot &saved,const QStringList &ids) {
    const auto runtime=runtimeStatus();
    if (!runtime.ok) return {{runtimeFailure(runtime),saved,runtime.state,runtime.code,true,runtime.error},{}};
    auto read=m_client.readPoints(ids);
    if (!read.ok) return {{runtimeFailure(read),saved,read.state,read.code,true,read.error},{}};
    if (read.generation!=saved.generation || read.configSha256.toLatin1()!=saved.sha256)
        return {{Status::RuntimeError,saved,read.state,"RUNTIME_MISMATCH",true,read.error},{}};
    return {{Status::Ok,saved,read.state,"OK",true,read.error},read.points,read.streamEpoch,read.nextSequence,read.droppedEvents};
}
LocalForwardCoordinator::PointReadResult LocalForwardCoordinator::readChanges(const Snapshot &saved,const QString &epoch,quint64 after) {
    const auto runtime=runtimeStatus();
    if (!runtime.ok) return {{runtimeFailure(runtime),saved,runtime.state,runtime.code,true,runtime.error},{}};
    const auto read=m_client.readChanges(epoch,after);
    if (!read.ok) return {{runtimeFailure(read),saved,read.state,read.code,true,read.error},{},read.streamEpoch,read.nextSequence,read.droppedEvents};
    if (read.generation!=saved.generation || read.configSha256.toLatin1()!=saved.sha256)
        return {{Status::RuntimeError,saved,read.state,"RUNTIME_MISMATCH",true,read.error},{}};
    return {{Status::Ok,saved,read.state,"OK",true,read.error},read.points,read.streamEpoch,read.nextSequence,read.droppedEvents};
}
LocalForwardCoordinator::PointReadResult LocalForwardCoordinator::readChannels(const Snapshot &saved,const QStringList &ids) {
    const auto runtime=runtimeStatus();
    if (!runtime.ok) return {{runtimeFailure(runtime),saved,runtime.state,runtime.code,true,runtime.error},{}};
    const auto read=m_client.readChannels(ids);
    if (!read.ok) return {{runtimeFailure(read),saved,read.state,read.code,true,read.error},{}};
    if (read.generation!=saved.generation || read.configSha256.toLatin1()!=saved.sha256)
        return {{Status::RuntimeError,saved,read.state,"RUNTIME_MISMATCH",true,read.error},{}};
    return {{Status::Ok,saved,read.state,"OK",true,read.error},read.channels};
}
LocalForwardCoordinator::PointReadResult LocalForwardCoordinator::readSoe(const Snapshot &saved,const QString &epoch,quint64 after) {
    const auto runtime=runtimeStatus();
    if (!runtime.ok) return {{runtimeFailure(runtime),saved,runtime.state,runtime.code,true,runtime.error},{}};
    const auto read=m_client.readSoe(epoch,after);
    if (!read.ok) return {{runtimeFailure(read),saved,read.state,read.code,true,read.error},{},read.streamEpoch,read.nextSequence,read.droppedEvents};
    if (read.generation!=saved.generation || read.configSha256.toLatin1()!=saved.sha256)
        return {{Status::RuntimeError,saved,read.state,"RUNTIME_MISMATCH",true,read.error},{}};
    return {{Status::Ok,saved,read.state,"OK",true,read.error},read.points,read.streamEpoch,read.nextSequence,read.droppedEvents};
}
LocalForwardCoordinator::Result LocalForwardCoordinator::saveAndApply(const QJsonObject &configuration, qint64 expectedGeneration) {
    const auto candidate = Store::validate(configuration);
    if (!candidate.ok()) return {Status::Invalid,{}, {},candidate.error,false};
    const auto previous = m_store.read();
    if (!previous.ok()) return {Status::StorageError,{}, {},previous.error,false};
    if (previous.snapshot.generation != expectedGeneration)
        return {Status::Conflict,previous.snapshot,{},"GENERATION_CONFLICT",false};
    const auto runtime = runtimeStatus();
    if (!runtime.ok) return {runtimeFailure(runtime),previous.snapshot,runtime.state,runtime.code,false};
    if (candidate.snapshot.sha256 == previous.snapshot.sha256) {
        const bool blank = previous.snapshot.generation == 0 && runtime.generation == 0 && runtime.state == "stopped";
        const bool matching = runtime.generation == previous.snapshot.generation
            && runtime.configSha256.toLatin1() == previous.snapshot.sha256;
        if (!blank && !matching) return {Status::RuntimeError,previous.snapshot,runtime.state,"RUNTIME_MISMATCH",false};
        if (runtime.state == "error" || (runtime.state == "stopped" && hasEnabledChannels(previous.snapshot.configuration)))
            return {Status::RuntimeError,previous.snapshot,runtime.state,"SAVED_NOT_RUNNING",false};
        return {Status::Ok,previous.snapshot,runtime.state,"UNCHANGED",false};
    }
    if (expectedGeneration == std::numeric_limits<qint64>::max())
        return {Status::StorageError,previous.snapshot,runtime.state,"GENERATION_EXHAUSTED",false};
    const auto model = buildLocalForwardRuntimeModel(candidate.snapshot.configuration);
    if (!model.ok()) return {Status::Invalid,previous.snapshot,runtime.state,model.error,false};
    auto step = m_client.prepare(expectedGeneration+1,candidate.snapshot.sha256,model.model);
    if (!step.ok) return {runtimeFailure(step),previous.snapshot,step.state,step.code,false};
    step = stopUntilStopped(step);
    if (!step.ok) return {runtimeFailure(step),previous.snapshot,step.state,step.code,false};
    const auto saved = m_store.replace(candidate.snapshot.configuration,expectedGeneration);
    if (!saved.ok()) {
        const auto observed = m_store.read();
        if (!observed.ok()) return {Status::Unknown,{},"stopped","COMMIT_UNKNOWN",false};
        if (observed.snapshot.generation != previous.snapshot.generation || observed.snapshot.sha256 != previous.snapshot.sha256)
            return {Status::Conflict,observed.snapshot,"stopped","GENERATION_CONFLICT",false};
        QString restoredState = "stopped";
        if (active(runtime.state) && previous.snapshot.generation > 0) {
            const auto restored = activateSaved(previous.snapshot,step);
            if (restored.status != Status::Ok) return {restored.status,previous.snapshot,restored.runtimeState,restored.code,false};
            restoredState = restored.runtimeState;
        }
        return {Status::StorageError,previous.snapshot,restoredState,saved.error,false};
    }
    step = m_client.activate(saved.snapshot.generation,saved.snapshot.sha256);
    return {step.ok ? Status::Ok : runtimeFailure(step),saved.snapshot,step.state,step.code,true};
}
}
