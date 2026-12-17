#include "powercommscada/integration/forward/LocalForwardCoordinator.h"
#include "powercommscada/integration/forward/LocalForwardRuntimeModel.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QThread>
#include <QUuid>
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
LocalRuntimeClient::Result LocalForwardCoordinator::reloadControl(const Snapshot &saved,qint64 routeGeneration) {
    // The runtime socket accepts exactly one owner. Telemetry/status and the
    // published configuration reload must share this serialized connection.
    if(!m_client.connected()&&!m_client.connectToRuntime(nullptr))
        return {false,false,"CONNECT_FAILED",{},{},{},0};
    return m_client.reloadControl(saved.generation,saved.sha256,routeGeneration);
}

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
    auto model = buildLocalForwardRuntimeModel(saved.configuration);
    if (!model.ok()) return {Status::Invalid,saved,current.state,model.error,true};
    auto step = m_client.prepare(saved.generation,saved.sha256,model.model);
    model.model=QByteArray{};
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
    if (!runtime.ok) return {runtimeFailure(runtime),snapshot,runtime.state,runtime.code,true,runtime.error,runtime.soeRetained,runtime.soeDropped,runtime.pointDropped,runtime.soeEpoch,runtime.soeFirst,runtime.soeNext,runtime.soeRejected,runtime.generation,runtime.configSha256,runtime.soeContinuity};
    const bool blank = snapshot.generation == 0 && runtime.generation == 0 && runtime.state == "stopped";
    if (!blank && (runtime.generation != snapshot.generation || runtime.configSha256.toLatin1() != snapshot.sha256))
        return {Status::RuntimeError,snapshot,runtime.state,"RUNTIME_MISMATCH",true,runtime.error,runtime.soeRetained,runtime.soeDropped,runtime.pointDropped,runtime.soeEpoch,runtime.soeFirst,runtime.soeNext,runtime.soeRejected,runtime.generation,runtime.configSha256,runtime.soeContinuity};
    if (runtime.state == "error" || (runtime.state == "stopped" && hasEnabledChannels(snapshot.configuration)))
        return {Status::RuntimeError,snapshot,runtime.state,"SAVED_NOT_RUNNING",true,runtime.error,runtime.soeRetained,runtime.soeDropped,runtime.pointDropped,runtime.soeEpoch,runtime.soeFirst,runtime.soeNext,runtime.soeRejected,runtime.generation,runtime.configSha256,runtime.soeContinuity};
    return {Status::Ok,snapshot,runtime.state,"OK",true,runtime.error,runtime.soeRetained,runtime.soeDropped,runtime.pointDropped,runtime.soeEpoch,runtime.soeFirst,runtime.soeNext,runtime.soeRejected,runtime.generation,runtime.configSha256,runtime.soeContinuity};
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
    const auto draft=m_store.saveDraft(QUuid::createUuid().toString(QUuid::WithoutBraces),configuration,expectedGeneration);
    if (!draft.ok()) return {draft.status==Store::Status::Conflict?Status::Conflict:draft.status==Store::Status::Invalid?Status::Invalid:Status::StorageError,{}, {},draft.error,false};
    return publishDraft(draft.draft.id);
}
LocalForwardCoordinator::Result LocalForwardCoordinator::publishDraft(const QString &id) {
    const auto read=m_store.readDraft(id,false);
    if (!read.ok()) return {read.status==Store::Status::Conflict?Status::Conflict:read.status==Store::Status::Invalid?Status::Invalid:Status::StorageError,{}, {},read.error,false};
    const auto &draft=read.draft;
    if (draft.state=="published") {
        const auto current=m_store.read();
        if (!current.ok()) return {Status::StorageError,{}, {},current.error,false};
        if (current.snapshot.generation!=draft.publishedGeneration || current.snapshot.sha256!=draft.candidate.sha256)
            return {Status::Conflict,current.snapshot,{},"PUBLICATION_SUPERSEDED",false};
        return inspectSnapshot(current.snapshot);
    }
    if (draft.state=="publishing") return {Status::Unknown,{}, {},"PUBLICATION_UNKNOWN",false};
    if (draft.state=="failed") return {Status::Conflict,{}, {},"PUBLICATION_FAILED",false};
    const auto claimed=m_store.claimDraft(id);
    if (!claimed.ok()) return {claimed.status==Store::Status::Conflict?Status::Conflict:Status::StorageError,{}, {},claimed.error,false};
    const auto result=applyDraft(claimed.draft.candidate,claimed.draft.baseGeneration,id);
    if (result.status!=Status::Ok && result.status!=Status::Unknown && !result.configurationSaved) m_store.failDraft(id);
    return result;
}
LocalForwardCoordinator::Result LocalForwardCoordinator::rebuild(const QString &id, qint64 expectedGeneration) {
    const QJsonObject empty{{"schemaVersion",1}, {"channels",QJsonArray{}}, {"points",QJsonArray{}},
        {"destinations",QJsonArray{}}, {"mappings",QJsonArray{}}};
    const auto existing = m_store.readDraft(id);
    if (existing.ok()) {
        if (existing.draft.baseGeneration != expectedGeneration || existing.draft.state != u"published"
            || existing.draft.candidate.configuration != empty)
            return {Status::Conflict,{},{},"REBUILD_OPERATION_CONFLICT",false};
        return publishDraft(id);
    }
    if (existing.error != u"DRAFT_NOT_FOUND") return {Status::StorageError,{},{},existing.error,false};
    const auto drafts = m_store.listDrafts();
    if (!drafts.ok()) return {Status::StorageError,{},{},drafts.error,false};
    for (const auto &draft : drafts.drafts)
        if (draft.state == u"publishing") return {Status::Conflict,{},{},"REBUILD_PUBLICATION_PENDING",false};
    return applyDraft(Store::validate(empty).snapshot, expectedGeneration, id, true);
}
LocalForwardCoordinator::Result LocalForwardCoordinator::applyDraft(
    const Snapshot &candidate, qint64 expectedGeneration, const QString &draftId, bool rebuild) {
    if (candidate.sha256.isEmpty()) return {Status::Invalid,{}, {}, "CONFIGURATION_INVALID",false};
    const auto previous = m_store.read();
    if (!previous.ok()) return {Status::StorageError,{}, {},previous.error,false};
    if (previous.snapshot.generation != expectedGeneration)
        return {Status::Conflict,previous.snapshot,{},"GENERATION_CONFLICT",false};
    const auto runtime = runtimeStatus();
    if (!runtime.ok) return {runtimeFailure(runtime),previous.snapshot,runtime.state,runtime.code,false};
    if (!rebuild && candidate.sha256 == previous.snapshot.sha256) {
        const bool blank = previous.snapshot.generation == 0 && runtime.generation == 0 && runtime.state == "stopped";
        const bool matching = runtime.generation == previous.snapshot.generation
            && runtime.configSha256.toLatin1() == previous.snapshot.sha256;
        if (!blank && !matching) return {Status::RuntimeError,previous.snapshot,runtime.state,"RUNTIME_MISMATCH",false};
        if (runtime.state == "error" || (runtime.state == "stopped" && hasEnabledChannels(previous.snapshot.configuration)))
            return {Status::RuntimeError,previous.snapshot,runtime.state,"SAVED_NOT_RUNNING",false};
        const auto committed=m_store.replace(candidate.configuration,expectedGeneration,draftId);
        if (!committed.ok()) return {Status::StorageError,previous.snapshot,runtime.state,committed.error,false};
        return {Status::Ok,previous.snapshot,runtime.state,"UNCHANGED",false};
    }
    if (expectedGeneration == std::numeric_limits<qint64>::max())
        return {Status::StorageError,previous.snapshot,runtime.state,"GENERATION_EXHAUSTED",false};
    auto model = buildLocalForwardRuntimeModel(candidate.configuration);
    if (!model.ok()) return {Status::Invalid,previous.snapshot,runtime.state,model.error,false};
    auto step = m_client.prepare(expectedGeneration+1,candidate.sha256,model.model);
    model.model=QByteArray{};
    if (!step.ok) return {runtimeFailure(step),previous.snapshot,step.state,step.code,false};
    step = stopUntilStopped(step);
    if (!step.ok) return {runtimeFailure(step),previous.snapshot,step.state,step.code,false};
    const auto saved = m_store.replace(candidate.configuration,expectedGeneration,draftId,rebuild);
    if (!saved.ok()) {
        const auto observed = m_store.read();
        if (!observed.ok()) return {Status::Unknown,{},"stopped","COMMIT_UNKNOWN",false};
        if (observed.snapshot.generation == expectedGeneration+1 && observed.snapshot.sha256 == candidate.sha256) {
            const auto receipt=m_store.readDraft(draftId,false);
            if (receipt.ok() && receipt.draft.state=="published" && receipt.draft.publishedGeneration==observed.snapshot.generation)
                return {Status::Unknown,observed.snapshot,"stopped","COMMIT_UNKNOWN",true};
        }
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
