#include "managementservice.h"
#include "iec104configuration.h"
#include "iec61850resources.h"
#include "pointimportjobs.h"
#include "storageautomaintenance.h"
#include "../infrastructure/configauthority.h"
#include "../infrastructure/storagepolicy.h"
#include "../infrastructure/repositories/LocalConfigurationRepository.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QRegularExpression>
#include <QStorageInfo>
#include <QUuid>
#include <algorithm>

namespace PowerCommForwarder {
using namespace PowerComm::App;
namespace {
QString now() { return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }
QJsonValue nullable(const QString &s) { return s.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(s); }
bool hasEnabledChannels(ForwardRuntimeHost *host) {
    if (!host) return false;
    const auto &channels=host->runtime().project().channels;
    return std::any_of(channels.begin(),channels.end(),[](const ChannelDefinition &c){return c.enabled;});
}
QString runtimeName(ProjectRuntimeState state) {
    switch (state) {
    case ProjectRuntimeState::Empty: return "empty";
    case ProjectRuntimeState::Ready: return "ready";
    case ProjectRuntimeState::Starting: return "starting";
    case ProjectRuntimeState::Running: return "running";
    case ProjectRuntimeState::Degraded: return "degraded";
    case ProjectRuntimeState::Stopping: return "stopping";
    case ProjectRuntimeState::Stopped: return "stopped";
    case ProjectRuntimeState::Error: return "error";
    }
    return "error";
}
QString channelName(ChannelState state) {
    switch (state) {
    case ChannelState::Stopped: return "stopped";
    case ChannelState::Starting: return "starting";
    case ChannelState::Connecting: return "connecting";
    case ChannelState::Initializing: return "initializing";
    case ChannelState::Running: return "running";
    case ChannelState::Disconnected: return "disconnected";
    case ChannelState::Stopping: return "stopping";
    case ChannelState::Error: return "error";
    }
    return "error";
}
QString protocolName(int protocol) {
    switch (ProtocolKind(protocol)) {
    case ProtocolKind::Iec104: return "iec104";
    case ProtocolKind::Iec61850: return "iec61850";
    case ProtocolKind::ModbusTcp: return "modbus-tcp";
    case ProtocolKind::Udp: return "udp";
    }
    return "unknown";
}
QString roleName(int role) {
    switch (ChannelRole(role)) {
    case ChannelRole::Client: return "client";
    case ChannelRole::Server: return "server";
    case ChannelRole::Sender: return "sender";
    case ChannelRole::Receiver: return "receiver";
    }
    return "unknown";
}
QString qualityName(const std::optional<PointValue> &value) {
    if (!value) return "unobserved";
    return value->quality.validity==Validity::Good?"good":value->quality.validity==Validity::Bad?"bad":"suspect";
}
}

ManagementService::ManagementService(QString directory, QObject *parent)
    : QObject(parent), m_directory(std::move(directory)),
      m_repository(std::make_unique<LocalConfigurationRepository>(m_directory)),
      m_serviceInstanceId(QUuid::createUuid().toString(QUuid::WithoutBraces)) {
    m_metricsTimer.setInterval(1000);
    m_metricsTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_metricsTimer,&QTimer::timeout,this,&ManagementService::sampleMetrics);
    m_storageHealthTimer.setInterval(60000);
    connect(&m_storageHealthTimer,&QTimer::timeout,this,&ManagementService::checkStorageHealth);
    m_deadline.setSingleShot(true);
    m_deadline.setInterval(15000);
    connect(&m_deadline, &QTimer::timeout, this, [this] {
        if (m_restoringStartup) {
            m_restoringStartup=false;m_error="已保存版本恢复超时；可检查通道后提交修正配置";
            publish("runtime.recovery-failed");return;
        }
        if (m_phase == Phase::StartingNew) recover("新配置启动超时，正在恢复上一版本");
        else if (m_phase != Phase::Idle) {
            m_phase = Phase::Error;
            finish(false, "运行状态转换超时；保留数据库中的上一有效版本，需检查通道后重启恢复");
        }
    });
}
ManagementService::~ManagementService() {
    m_autoMaintenance.reset();
    m_pointImports.reset();
    m_collector.detach(); m_candidate.reset(); m_current.reset();
    m_eventQueue.reset();
    m_repository.reset();
}
QString ManagementService::meta(const QString &key) const { return m_repository->metadata(key); }
QByteArray ManagementService::projectBytes(const QString &revision) const { return m_repository->project(revision); }
bool ManagementService::initialize(QString *error) {
    ConfigAuthority authority;
    if (!ConfigAuthorityStore(m_directory).load(&authority,error) || authority.mode!="local") {
        *error="Local management requires persistent local configuration authority";return false;
    }
    m_storageEventFile = authority.eventDatabase;
    m_uptime.start();
    if (!QDir().mkpath(m_directory)) { *error = "无法创建数据目录"; return false; }
    QFile::setPermissions(m_directory, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    ProjectModel empty; empty.channelFailurePolicy = ChannelFailurePolicy::IsolateChannel;
    const auto encoded = ProjectModelJsonCodec::encode(empty);
    if (!encoded) { *error = "初始工程生成失败"; return false; }
    if (!m_repository->initialize(authority, encoded.value(), error)) return false;
    m_eventQueue=std::make_unique<DurableEventQueue>();
    QEventLoop eventReadyLoop; QTimer eventDeadline; eventDeadline.setSingleShot(true);
    bool eventReady=false;
    const auto readyConnection=connect(m_eventQueue.get(),&DurableEventQueue::ready,&eventReadyLoop,[&](bool ready){eventReady=ready;eventReadyLoop.quit();});
    connect(&eventDeadline,&QTimer::timeout,&eventReadyLoop,&QEventLoop::quit);
    m_eventQueue->open(QDir(m_directory).filePath(authority.eventDatabase));eventDeadline.start(10000);eventReadyLoop.exec();
    disconnect(readyConnection);
    if (!eventReady) { *error="事件持久队列无法打开";return false; }
    m_forwardQueue=std::make_shared<DurableForwardQueue>();
    if(!m_forwardQueue->open(QDir(m_directory).filePath(QString("forwarding-authority-%1.db").arg(authority.generation)),error))return false;
    connect(m_eventQueue.get(),&DurableEventQueue::operationFailed,this,[this](const QString &code,const QString &message) {
        m_error=code+": "+message; audit("event.persist","event-queue","failed",QUuid::createUuid().toString(QUuid::WithoutBraces));
        publish("event.error","event-queue");
    });
    connect(&m_collector,&Scada::SoeEventCollector::captureFailed,this,[this](const QString &code,const QString &message) {
        m_error=code+": "+message; publish("event.error","event-queue");
    });
    const QString active = meta("active");
    if (!active.isEmpty()) {
        m_current = std::make_unique<ForwardRuntimeHost>();
        m_current->setForwardQueue(m_forwardQueue);
        const auto loaded = m_current->load(projectBytes(active));
        if (!loaded) { *error = "已应用配置无法恢复：" + loaded.error().message; return false; }
        watchRuntime(m_current.get()); m_restoringStartup = true;m_deadline.start();
        if (!m_collector.attach(&m_current->runtime(),m_eventQueue.get(),"local-project",meta("nodeId"),active)) {
            *error="SOE 采集订阅恢复失败"; return false;
        }
        if (hasEnabledChannels(m_current.get())) {
            const auto started = m_current->start();
            if (!started) { *error = "已应用配置启动失败：" + started.error().message; return false; }
        } else {m_restoringStartup=false;m_deadline.stop();}
    }
    m_metrics.reset();sampleMetrics();m_metricsTimer.start();
    StorageAutoMaintenance::Hooks maintenanceHooks;
    maintenanceHooks.configuration = [this] { return m_repository->automaticStorageConfiguration(); };
    maintenanceHooks.busy = [this] { return m_shuttingDown || m_phase != Phase::Idle || m_restoringStartup; };
    maintenanceHooks.execute = [this](const QString &draft, const QString &policy, const QString &trace, const QDateTime &at) {
        QStringList protectedIds;QString error;
        if (!storageProtectedRevisions(&protectedIds,&error)) return StoragePolicy::Result{503,"STORAGE_PROTECTION_UNAVAILABLE",error,{}};
        return m_repository->maintainStorage(draft, policy, trace, storageQueueFiles(), protectedIds, at, true);
    };
    maintenanceHooks.completed = [this](const StoragePolicy::Result &result) {
        runtimeLog(result.ok() ? "info" : "error", "storage", result.ok()
            ? "自动历史维护已提交；未确认事件和补发队列保持。" : result.message);
        publish("storage.maintenance", "storage");
    };
    m_autoMaintenance = std::make_unique<StorageAutoMaintenance>(std::move(maintenanceHooks));
    m_autoMaintenance->start();
    checkStorageHealth();m_storageHealthTimer.start();
    m_pointImports = std::make_unique<PointImportJobs>([](const QByteArray &bytes) {
        ForwardRuntimeHost validator;
        const auto loaded = validator.load(bytes,{},true);
        return loaded ? QString{} : loaded.error().message;
    }, this);
    audit("service.start", active, "succeeded", QUuid::createUuid().toString(QUuid::WithoutBraces));
    return true;
}
ManagementReply ManagementService::failure(int status, const QString &code, const QString &message,
                                            const QString &resource, const QString &trace) const {
    return {status, {{"error", QJsonObject{{"code",code},{"message",message},{"resource",resource},{"traceId",trace}}}}};
}
ManagementReply ManagementService::success(const QJsonObject &data, int status) const { return {status, {{"data",data}}}; }
QStringList ManagementService::storageQueueFiles() const {
    QStringList names;
    if (!m_storageEventFile.isEmpty()) names.append(m_storageEventFile);
    static const QRegularExpression outbox("^forwarding-authority-[0-9]+\\.db$");
    for (const auto &name : QDir(m_directory).entryList({"forwarding-authority-*.db"}, QDir::Files | QDir::NoSymLinks))
        if (outbox.match(name).hasMatch()) names.append(name);
    return names;
}
bool ManagementService::storageProtectedRevisions(QStringList *ids, QString *error) const {
    if (!m_forwardQueue) return true;
    const auto snapshot=m_forwardQueue->scopeIds();
    if (!snapshot.ok()) { *error=snapshot.message;return false; }
    QStringList scopes;
    for (const auto &scope : snapshot.data.value("scopes").toArray()) scopes.append(scope.toString());
    return m_repository->protectedRevisions(scopes, ids, error);
}
ManagementReply ManagementService::storageStatus(const QString &trace) {
    QStringList protectedIds;QString error;
    if (!storageProtectedRevisions(&protectedIds,&error)) return failure(503,"STORAGE_PROTECTION_UNAVAILABLE",error,"/api/v1/storage",trace);
    auto result = m_repository->storageStatus(storageQueueFiles(),protectedIds,QDateTime::currentDateTimeUtc());
    if (result.ok()) result.data.insert("autoMaintenance", m_autoMaintenance ? m_autoMaintenance->status() : QJsonObject{});
    return result.ok() ? success(result.data) : failure(result.status, result.code, result.message, "/api/v1/storage", trace);
}
ManagementReply ManagementService::updateStoragePolicy(const QJsonObject &body, const QString &trace) {
    static const QRegularExpression revision("^[0-9]+$");
    if (body.size() != 3 || !body.value("expectedDraftRevision").isString() || !body.value("expectedPolicyRevision").isString()
        || !revision.match(body.value("expectedDraftRevision").toString()).hasMatch()
        || !revision.match(body.value("expectedPolicyRevision").toString()).hasMatch() || !body.value("policy").isObject())
        return failure(400, "INVALID_REQUEST", "须仅提供草稿/策略预期版本与完整 policy。", "/api/v1/storage/policy", trace);
    if (m_phase != Phase::Idle || m_restoringStartup)
        return failure(409, "OPERATION_IN_PROGRESS", "配置操作尚未结束。", "/api/v1/storage/policy", trace);
    QStorageInfo disk(m_directory);
    if (disk.isValid() && disk.bytesAvailable() < 64 * 1024 * 1024)
        return failure(507, "LOW_DISK_SPACE", "数据盘空间不足，拒绝新的写操作", "/api/v1/storage/policy", trace);
    QStringList protectedIds;QString error;
    if (!storageProtectedRevisions(&protectedIds,&error)) return failure(503,"STORAGE_PROTECTION_UNAVAILABLE",error,"/api/v1/storage/policy",trace);
    auto result = m_repository->updateStoragePolicy(body.value("policy").toObject(), body.value("expectedDraftRevision").toString(),
        body.value("expectedPolicyRevision").toString(), trace, storageQueueFiles(),protectedIds,QDateTime::currentDateTimeUtc());
    if (result.ok() && m_autoMaintenance) m_autoMaintenance->tick();
    if (result.ok()) checkStorageHealth();
    if (result.ok()) result.data.insert("autoMaintenance", m_autoMaintenance ? m_autoMaintenance->status() : QJsonObject{});
    return result.ok() ? success(result.data) : failure(result.status, result.code, result.message, "/api/v1/storage/policy", trace);
}
ManagementReply ManagementService::maintainStorage(const QJsonObject &body, const QString &trace) {
    static const QRegularExpression revision("^[0-9]+$");
    if (body.size() != 3 || !body.value("expectedDraftRevision").isString() || !body.value("expectedPolicyRevision").isString()
        || !revision.match(body.value("expectedDraftRevision").toString()).hasMatch()
        || !revision.match(body.value("expectedPolicyRevision").toString()).hasMatch()
        || !body.value("confirm").isBool() || !body.value("confirm").toBool())
        return failure(400, "INVALID_REQUEST", "须仅提供草稿/策略预期版本并显式 confirm:true。", "/api/v1/storage/maintenance", trace);
    if ((m_phase != Phase::Idle && m_phase != Phase::Error) || m_restoringStartup)
        return failure(409, "OPERATION_IN_PROGRESS", "配置操作尚未结束。", "/api/v1/storage/maintenance", trace);
    QStringList protectedIds;QString error;
    if (!storageProtectedRevisions(&protectedIds,&error)) return failure(503,"STORAGE_PROTECTION_UNAVAILABLE",error,"/api/v1/storage/maintenance",trace);
    auto result = m_repository->maintainStorage(body.value("expectedDraftRevision").toString(),
        body.value("expectedPolicyRevision").toString(), trace, storageQueueFiles(),protectedIds,QDateTime::currentDateTimeUtc());
    if (result.ok()) result.data.insert("autoMaintenance", m_autoMaintenance ? m_autoMaintenance->status() : QJsonObject{});
    return result.ok() ? success(result.data) : failure(result.status, result.code, result.message, "/api/v1/storage/maintenance", trace);
}
void ManagementService::audit(const QString &action, const QString &resource, const QString &result, const QString &trace) {
    if (!m_repository->appendAudit(action, resource, result, trace)) { m_error = "审计写入失败"; m_phase = Phase::Error; }
}
void ManagementService::runtimeLog(const QString &level, const QString &resource, const QString &message) {
    const qint64 window = m_uptime.elapsed()/1000;
    if (window != m_logWindow) {m_logWindow=window;m_logsInWindow=0;}
    if (++m_logsInWindow > 20) {++m_suppressedLogs;return;}
    if (!m_repository->appendLog(level, resource, message)) m_error="运行日志写入失败";
}
void ManagementService::publish(const QString &type, const QString &resource) {
    emit event({{"type",type},{"serviceTime",now()},{"resourceId",resource},
                {"sequence",QString::number(++m_eventSequence)},{"configRevision",nullable(meta("active"))}});
}
QJsonObject ManagementService::configuration(bool includeProject) const {
    QJsonValue operation(QJsonValue::Null);
    if (!m_operation.isEmpty()) {
        const auto row = m_repository->operation(m_operation);
        if (row.ok && row.value) operation = QJsonObject{{"id",m_operation},{"state",row.value->state},
            {"error",row.value->error.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(QJsonObject{{"code","APPLY_FAILED"},{"message",row.value->error}})}};
    }
    const QString state = m_restoringStartup ? "recovering" : m_phase == Phase::Idle ? "idle" : m_phase == Phase::Error ? "error"
        : (m_phase == Phase::RestoringOld || m_phase == Phase::StoppingNew) ? "recovering" : "applying";
    QJsonObject result{{"draftRevision",meta("draft")},{"validatedRevision",nullable(meta("validated"))},
            {"activeRevision",nullable(meta("active"))},{"previousRevision",nullable(meta("previous"))},
            {"state",state},{"operation",operation},{"lastError",nullable(m_error)}};
    if (includeProject) result.insert("project",QJsonDocument::fromJson(projectBytes(meta("draft"))).object());
    return result;
}
QJsonObject ManagementService::system() const {
    return {{"version",QStringLiteral(POWERCOMMFORWARDER_VERSION)},{"apiVersion","1"},{"mode","standalone"},
        {"runtimeState",m_current ? runtimeName(m_current->runtime().state()) : "empty"},
        {"uptimeSeconds",m_uptime.elapsed()/1000},{"activeRevision",nullable(meta("active"))},
        {"configurationState",configuration(false).value("state")},
        {"suppressedRuntimeLogs",QString::number(m_suppressedLogs)},
        {"channelCount",m_current ? m_current->runtime().project().channels.size() : 0},
        {"pointCount",m_current ? m_current->runtime().project().points.size() : 0}};
}
void ManagementService::sampleMetrics() {
    m_metrics.sample(m_uptime.elapsed(),now(),m_current?m_current->runtime().channelManager()->statistics():QVector<ChannelStatisticsSnapshot>{});
}
void ManagementService::checkStorageHealth() {
    const auto config=m_repository->automaticStorageConfiguration();
    if (!config.ok()) return;
    const qint64 warning=qint64(config.data.value("policy").toObject().value("lowSpaceWarningMiB").toInt())*1024*1024;
    QStorageInfo disk(m_directory);
    if (!disk.isValid() || !disk.isReady() || disk.bytesAvailable()<0) return;
    const int state=disk.bytesAvailable()<64*1024*1024?2:disk.bytesAvailable()<warning?1:0;
    if (state==m_diskWarning) return;
    const bool previouslyWarned=m_diskWarning>0;m_diskWarning=state;
    if (!state && !previouslyWarned) return;
    runtimeLog(state?"warning":"info","storage",state==2?"数据盘低于64MiB写保护阈值；未确认队列保持，新的写入可能被拒绝。"
        :state==1?"数据盘可用空间低于已保存预警阈值；请核对历史、队列及备份占用。":"数据盘可用空间已恢复到预警阈值以上。");
    publish("storage.warning","storage");
}
QJsonObject ManagementService::metrics() const {
    auto result=m_metrics.summary(m_uptime.elapsed(),bool(m_current));
    result.insert("serviceInstanceId",m_serviceInstanceId);
    result.insert("activeRevision",nullable(meta("active")));
    result.insert("runtimeState",m_current?runtimeName(m_current->runtime().state()):"empty");
    quint64 queued=0,inFlight=0,capacity=0;
    if (m_current) {
        for (const auto &statistics:m_current->runtime().channelManager()->statistics()) {
            queued+=quint64(statistics.queuedRequestCount);
            inFlight+=quint64(statistics.inFlightRequestCount);
        }
        for (const auto &channel:m_current->runtime().project().channels)
            if (channel.enabled) capacity+=quint64(channel.requestQueue.capacity);
    }
    result.insert("queue",QJsonObject{{"queued",QString::number(queued)},{"inFlight",QString::number(inFlight)},
        {"capacity",QString::number(capacity)},{"utilization",capacity?QJsonValue(double(queued+inFlight)/double(capacity)):QJsonValue(QJsonValue::Null)}});
    return result;
}
void ManagementService::watchRuntime(ForwardRuntimeHost *host) {
    connect(&host->runtime(), &ProjectRuntime::stateChanged, this,
        [this,host](ProjectRuntimeState state, const AppError &) { runtimeChanged(host,state); }, Qt::QueuedConnection);
    connect(host->runtime().channelManager(), &ChannelManager::channelStateChanged, this,
        [this](const ChannelStateSnapshot &snapshot) {
            runtimeLog(snapshot.error ? "error" : "info", snapshot.channelId.value,
                channelName(snapshot.state)+(snapshot.error ? ": "+snapshot.error.message : QString{}));
            publish("channel.state",snapshot.channelId.value);
        });
    connect(&host->runtime(), &ProjectRuntime::runtimeError, this,
        [this](const AppError &error) {runtimeLog("error","runtime",error.message);});
    connect(&host->runtime(), &ProjectRuntime::outputRequestRejected, this,
        [this](BindingId binding, const AppError &error) {runtimeLog("error",binding.value,error.message);});
    connect(host->runtime().channelManager(), &ChannelManager::requestCompleted, this,
        [this,host](const RequestOutcome &outcome) {
            const bool read = host==m_current.get() && m_readRequests.remove(outcome.id.value);
            if (outcome.error) runtimeLog(outcome.disposition==RequestDisposition::Cancelled ? "info" : "error",outcome.channelId.value,outcome.error.message);
            else if (read) runtimeLog("info",outcome.channelId.value,
                "MMS read 完成，请求 "+QString::number(outcome.id.value));
        });
}
void ManagementService::runtimeChanged(ForwardRuntimeHost *host, ProjectRuntimeState state) {
    if (m_shuttingDown) {
        if (state == ProjectRuntimeState::Stopped) {
            const auto isStopped = [](const std::unique_ptr<ForwardRuntimeHost> &h) {
                return !h || h->runtime().state() == ProjectRuntimeState::Stopped || h->runtime().state() == ProjectRuntimeState::Empty || h->runtime().state() == ProjectRuntimeState::Ready;
            };
            if (isStopped(m_current) && isStopped(m_candidate)) emit stopped();
        }
        return;
    }
    if (m_restoringStartup && host == m_current.get()) {
        if (state == ProjectRuntimeState::Running) {m_restoringStartup = false;m_deadline.stop();}
        else if (state == ProjectRuntimeState::Error) { m_restoringStartup=false;m_deadline.stop();m_error="启动恢复失败，可提交修正配置"; }
    }
    if (m_phase == Phase::StoppingOld && host == m_current.get() && state == ProjectRuntimeState::Stopped) startCandidate();
    else if (m_phase == Phase::StartingNew && host == m_candidate.get()) {
        if (state == ProjectRuntimeState::Running) {
            commitCandidate();
        } else if (state == ProjectRuntimeState::Error || state == ProjectRuntimeState::Degraded) recover("新配置未能全部进入运行状态");
    } else if (m_phase == Phase::StoppingNew && host == m_candidate.get() && state == ProjectRuntimeState::Stopped) restoreOld();
    else if (m_phase == Phase::RestoringOld && host == m_current.get()) {
        if (state == ProjectRuntimeState::Running) finish(false,m_error);
        else if (state == ProjectRuntimeState::Error) { m_phase=Phase::Error; finish(false,"上一有效配置恢复失败，需运维处理"); }
    }
    publish("runtime.state");
}

void ManagementService::commitCandidate() {
            const auto committed = m_repository->completeApply(m_operation, m_target, m_trace);
            if (!committed.ok()) { recover(committed.error); return; }
            m_readRequests.clear();m_current = std::move(m_candidate);m_metrics.reset();sampleMetrics();finish(true);
}
ManagementReply ManagementService::apply(const QString &revision, const QString &expected, const QString &trace, bool rollback) {
    if (m_phase != Phase::Idle || m_restoringStartup) return failure(409,"OPERATION_IN_PROGRESS","配置操作尚未结束","config",trace);
    if (expected != meta("active")) return failure(409,"REVISION_CONFLICT","运行版本已变化，请刷新后重试","config",trace);
    if (revision == meta("active") && !revision.isEmpty()) return failure(409,"ALREADY_ACTIVE","该版本已经生效","config",trace);
    if (revision.isEmpty() || (!rollback && (revision != meta("draft") || revision != meta("validated"))))
        return failure(409,"VALIDATION_REQUIRED","须先校验当前草稿","config",trace);
    auto candidate = std::make_unique<ForwardRuntimeHost>();
    candidate->setForwardQueue(m_forwardQueue);
    const auto loaded = candidate->load(projectBytes(revision));
    if (!loaded) return failure(422,"INVALID_CONFIG",loaded.error().message,"config",trace);
    m_operation=QUuid::createUuid().toString(QUuid::WithoutBraces); m_target=revision; m_trace=trace; m_error.clear();
    const auto accepted = m_repository->beginApply(m_operation, revision, trace, rollback);
    if (!accepted.ok()) {
        if (accepted.auditFailed) { m_error="审计写入失败"; m_phase=Phase::Error; }
        return failure(503,"STORAGE_UNAVAILABLE",accepted.error,"config",trace);
    }
    m_candidate=std::move(candidate); watchRuntime(m_candidate.get()); m_deadline.start();
    m_phase=Phase::StoppingOld;
    QTimer::singleShot(0,this,[this] {
        if (!m_current || !hasEnabledChannels(m_current.get()) || m_current->runtime().state()==ProjectRuntimeState::Stopped) { startCandidate(); return; }
        const auto stopped=m_current->stop();
        if (!stopped) { m_phase=Phase::Idle; m_candidate.reset(); finish(false,"旧配置无法停止："+stopped.error().message); }
        else if (m_current->runtime().state()==ProjectRuntimeState::Stopped) startCandidate();
    });
    publish("config.applying",revision);
    return success({{"operationId",m_operation},{"state","running"}},202);
}
void ManagementService::startCandidate() {
    if (m_phase!=Phase::StoppingOld) return;
    m_phase=Phase::StartingNew; m_deadline.start();
    if (!m_collector.attach(&m_candidate->runtime(),m_eventQueue.get(),"local-project",meta("nodeId"),m_target)) {
        recover("SOE 采集订阅失败");return;
    }
    if (!hasEnabledChannels(m_candidate.get())) {commitCandidate();return;}
    const auto started=m_candidate->start();
    if (!started) recover("新配置启动失败："+started.error().message);
}
void ManagementService::recover(const QString &message) {
    m_error=message; m_phase=Phase::StoppingNew; m_deadline.start();
    if (!m_candidate || m_candidate->runtime().state()==ProjectRuntimeState::Stopped || m_candidate->runtime().state()==ProjectRuntimeState::Ready) { restoreOld(); return; }
    const auto stopped=m_candidate->stop();
    if (!stopped) { m_phase=Phase::Error; finish(false,message+"；失败配置无法停止"); }
    else if (m_candidate->runtime().state()==ProjectRuntimeState::Stopped) restoreOld();
}
void ManagementService::restoreOld() {
    m_collector.detach(); m_candidate.reset(); m_phase=Phase::RestoringOld; m_deadline.start();
    if (!m_current) { finish(false,m_error); return; }
    if (!m_collector.attach(&m_current->runtime(),m_eventQueue.get(),"local-project",meta("nodeId"),meta("active"))) {
        m_phase=Phase::Error;finish(false,"旧版本 SOE 订阅恢复失败");return;
    }
    if (!hasEnabledChannels(m_current.get())) {finish(false,m_error);return;}
    const auto started=m_current->start();
    if (!started) { m_phase=Phase::Error; finish(false,m_error+"；旧配置恢复失败："+started.error().message); }
}
void ManagementService::finish(bool succeeded,const QString &message) {
    m_deadline.stop(); m_error=message;
    if (!succeeded && !m_repository->failOperation(m_operation, message)) { m_phase=Phase::Error; m_error="操作结果保存失败"; }
    if (m_phase!=Phase::Error) m_phase=Phase::Idle;
    if (!succeeded) audit("config.apply",m_target,"failed",m_trace);
    publish("config.result",m_target);
}
void ManagementService::shutdown() {
    m_shuttingDown=true; m_deadline.stop();m_metricsTimer.stop();
    if (m_autoMaintenance) m_autoMaintenance->stop();
    m_storageHealthTimer.stop();
    if (m_pointImports) m_pointImports->shutdown();
    bool waiting=false;
    for (auto *host : {m_candidate.get(),m_current.get()}) {
        if (!host) continue;
        const auto state=host->runtime().state();
        if (state==ProjectRuntimeState::Empty || state==ProjectRuntimeState::Stopped || state==ProjectRuntimeState::Ready) continue;
        host->stop(); waiting=true;
    }
    if (!waiting) emit stopped();
}

ManagementReply ManagementService::request(const QString &method,const QString &path,const QJsonObject &body,
                                           int offset,int limit,const QString &trace,const QJsonObject &query) {
    const auto bad=[&](int status,const QString &code,const QString &message) { return failure(status,code,message,path,trace); };
    if (m_shuttingDown) return bad(503,"SHUTTING_DOWN","服务正在停止");
    if (path=="/api/v1/health/live" && method=="GET") return success({{"status","live"}});
    if (path=="/api/v1/health/ready" && method=="GET") {
        const bool ready=m_phase==Phase::Idle && !m_restoringStartup
            && (!m_current || !hasEnabledChannels(m_current.get()) || m_current->runtime().state()==ProjectRuntimeState::Running);
        return success({{"status",ready?"ready":"not-ready"}},ready?200:503);
    }
    if (path=="/api/v1/event-queue/status" && method=="GET") {
        auto status=m_eventQueue->status();status.insert("collector",m_collector.status());status.insert("transport","not-integrated");
        return success(status);
    }
    if (path=="/api/v1/system" && method=="GET") return success(system());
    if (path=="/api/v1/metrics" && method=="GET") return success(metrics());
    if (path=="/api/v1/forward-queue" && method=="GET") {
        auto status=m_current?m_current->forwardQueueStatus():m_forwardQueue->status();
        if (!status.value("ready").toBool()) return bad(503,"FORWARD_QUEUE_UNAVAILABLE",status.value("lastError").toString("普通转发队列不可用，原记录仍保留。"));
        if (!m_current) {
            status.insert("inFlight",0);status.insert("targets",QJsonArray{});
            status.insert("semantics","每目标FIFO；失败/崩溃重试可能重复；完成依据现有端点证据，非目标业务持久确认");
        }
        return success(status);
    }
    const auto queueReply = [&](const DurableForwardQueue::Result &result) {
        return result.ok() ? success(result.data) : bad(result.status, result.code, result.message);
    };
    const auto protection = [&] {
        return m_current ? m_current->forwardQueueProtection() : DurableForwardQueue::Protection{};
    };
    if (path=="/api/v1/forward-queue/scopes" && method=="GET")
        return queueReply(m_forwardQueue->scopes(protection().activeScope, offset, limit));
    if (path=="/api/v1/forward-queue/records" && method=="GET")
        return queueReply(m_forwardQueue->records(query.value("scope").toString(), query.value("after").toString("0"), limit));
    if (path=="/api/v1/forward-queue/dispositions" && method=="GET")
        return queueReply(m_forwardQueue->dispositions(offset, limit));
    if (path=="/api/v1/forward-queue/dispositions" && method=="POST") {
        const QString action=body.value("action").toString();
        const QSet<QString> keys=action=="quarantineHead"
            ? QSet<QString>{"action","scope","channelId","expectedWatermark","reason","confirm"}
            : QSet<QString>{"action","scope","expectedWatermark","reason","confirm"};
        const auto provided=body.keys();
        if (QSet<QString>(provided.begin(),provided.end())!=keys)
            return bad(400,"INVALID_REQUEST","须提供处置动作、作用域、内容水位、原因与明确确认；隔离队首还须提供通道ID。 ");
        for (const auto &key:keys) if (key!="confirm" && !body.value(key).isString())
            return bad(400,"INVALID_REQUEST","处置字段须为字符串。 ");
        if (body.value("confirm")!=QJsonValue(true)) return bad(400,"INVALID_REQUEST","须明确confirm:true确认处置。 ");
        if (m_phase!=Phase::Idle || m_restoringStartup)
            return bad(409,"OPERATION_IN_PROGRESS","配置操作或恢复尚未完成。 ");
        const auto result=m_forwardQueue->dispose(action,body.value("scope").toString(),body.value("channelId").toString(),
            body.value("expectedWatermark").toString(),body.value("reason").toString(),trace,protection());
        if (result.ok()) {
            runtimeLog("warning","forward-queue","补发队列管理处置已提交，审计记录 "+result.data.value("disposition").toObject().value("id").toString());
            publish("forward-queue.disposition","forward-queue");
        }
        return queueReply(result);
    }
    if(path=="/api/v1/storage" && method=="GET")return storageStatus(trace);
    if(path=="/api/v1/storage/policy" && method=="PUT") {
        auto reply=updateStoragePolicy(body,trace);if(reply.status==200)publish("storage.policy","storage");return reply;
    }
    if(path=="/api/v1/storage/maintenance" && method=="POST") {
        auto reply=maintainStorage(body,trace);if(reply.status==200)publish("storage.maintenance","storage");return reply;
    }
    if (path=="/api/v1/diagnostics" && method=="GET") {
        QJsonObject bundle{{"createdAt",now()},{"system",system()},
            {"configuration",QJsonObject{{"activeRevision",nullable(meta("active"))},{"draftRevision",meta("draft")},{"lastError",nullable(m_error)}}}};
        for(const QString &resource:{QStringLiteral("channels"),QStringLiteral("logs"),QStringLiteral("audit-events")}) {
            const auto reply=request("GET","/api/v1/"+resource,{},0,100,trace);
            if(reply.status!=200) return reply;
            bundle.insert(resource,reply.body.value("data"));
        }
        return success(bundle);
    }
    if (path=="/api/v1/config" && method=="GET") return success(configuration());
    if (path=="/api/v1/config/status" && method=="GET") return success(configuration(false));
    if (path.startsWith("/api/v1/config/history/") && method=="GET") {
        const QString revision=path.mid(QStringLiteral("/api/v1/config/history/").size());
        if (!QRegularExpression("^[1-9][0-9]{0,18}$").match(revision).hasMatch())
            return bad(400,"INVALID_REQUEST","配置修订须为正十进制整数。 ");
        const auto row = m_repository->revision(revision);
        if (!row.ok) return bad(503,"STORAGE_UNAVAILABLE","历史配置读取失败。 ");
        if (!row.value) return bad(404,"NOT_FOUND","历史配置已不存在。 ");
        const QByteArray bytes=projectBytes(revision);
        const auto document=QJsonDocument::fromJson(bytes);
        if (bytes.isEmpty() || bytes.size()>8*1024*1024 || !document.isObject())
            return bad(503,"STORAGE_UNAVAILABLE","历史配置摘要或正文不完整，请从备份核查。 ");
        return success({{"revision",revision},{"project",document.object()},{"sha256",row.value->sha256},
            {"status",row.value->status},{"createdAt",row.value->createdAt},
            {"forwardScope",QString::fromLatin1(QCryptographicHash::hash(document.toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex())}});
    }
    if (path=="/api/v1/config/iec61850-resources/inspect" && method=="POST") {
        const auto result=Iec61850Resources::inspect(body);
        if (result) return success(result.value());
        const auto &error=result.error();
        return bad(error.context.value("status",422).toInt(),
                   error.context.value("code","INVALID_SCL").toString(),error.message);
    }
    const auto importReply = [&](const PointImportReply &reply) {
        return reply.code.isEmpty() ? success(reply.data, reply.status) : bad(reply.status, reply.code, reply.message);
    };
    const QString imports = "/api/v1/config/point-imports";
    if (path == imports + "/inspect" && method == "POST") return importReply(m_pointImports->inspect(body));
    if (path == imports && method == "POST") return importReply(m_pointImports->create(body, meta("draft"), projectBytes(meta("draft"))));
    const QStringList importParts = path.startsWith(imports + "/") ? path.mid(imports.size() + 1).split('/') : QStringList{};
    if (importParts.size() == 1 && method == "GET") return importReply(m_pointImports->status(importParts.at(0)));
    if (importParts.size() == 2 && method == "GET" && (importParts.at(1) == "rows" || importParts.at(1) == "errors"))
        return importReply(m_pointImports->page(importParts.at(0), offset, limit, importParts.at(1) == "errors"));
    if (importParts.size() == 2 && method == "POST" && importParts.at(1) == "cancel")
        return body.isEmpty() ? importReply(m_pointImports->cancel(importParts.at(0))) : bad(400, "INVALID_REQUEST", "取消导入的正文须为空对象");
    if (path == "/api/v1/config/import-history" && method == "GET") {
        const auto page = m_repository->imports(offset, limit);
        if (!page.ok || !page.value) return bad(503, "STORAGE_UNAVAILABLE", "导入历史查询失败");
        QJsonArray items;
        for (const auto &record : page.value->items) {
            auto item = record.provenance;
            if (item.isEmpty()) return bad(503, "STORAGE_UNAVAILABLE", "导入来源记录损坏");
            item.insert("id",record.id); item.insert("revision",record.revision); item.insert("createdAt",record.createdAt);
            items.append(item);
        }
        return success({{"items",items},{"total",page.value->total},{"offset",offset},{"limit",limit}});
    }
    if (method!="GET") {
        if (m_phase!=Phase::Idle || m_restoringStartup) return bad(409,"OPERATION_IN_PROGRESS","配置正在变更或服务需要恢复");
        QStorageInfo disk(m_directory);
        if (disk.isValid() && disk.bytesAvailable()<64*1024*1024) return bad(507,"LOW_DISK_SPACE","数据盘空间不足，拒绝新的写操作");
    }
    if (importParts.size() == 2 && method == "POST" && importParts.at(1) == "commit") {
        if (body.size() != 1 || !body.value("expectedRevision").isString())
            return bad(400, "INVALID_REQUEST", "提交导入须仅提供字符串 expectedRevision");
        QByteArray bytes;
        QJsonObject provenance;
        const auto ready = m_pointImports->candidate(importParts.at(0), body.value("expectedRevision").toString(), meta("draft"), &bytes, &provenance);
        if (!ready.code.isEmpty()) return importReply(ready);
        const auto saved = m_repository->saveImportedDraft(bytes, importParts.at(0), provenance, trace);
        if (!saved.ok()) return bad(503,"STORAGE_UNAVAILABLE",saved.error);
        const QString id = saved.revision;
        const auto job = m_pointImports->committed(importParts.at(0), id);
        publish("config.draft", id);
        return success({{"job", job}, {"configuration", configuration()}});
    }
    if (path=="/api/v1/config/iec104-preview" && method=="POST") {
        QString error;const auto project=iec104Configuration(body,&error);
        if(!error.isEmpty()) return bad(422,"INVALID_POINT_TABLE",error);
        return success({{"project",project},{"pointCount",project.value("points").toArray().size()}});
    }
    if ((path=="/api/v1/config/draft" && method=="PUT") || (path=="/api/v1/config/draft/restore" && method=="POST")) {
        const bool restore=path.endsWith("restore");
        QByteArray bytes;
        if (restore) {
            const auto keys=body.keys();
            if (QSet<QString>(keys.begin(),keys.end())!=QSet<QString>{"revision","expectedDraftRevision","expectedScope"}
                || !body.value("revision").isString() || !body.value("expectedDraftRevision").isString()
                || !body.value("expectedScope").isString()
                || !QRegularExpression("^[1-9][0-9]{0,18}$").match(body.value("revision").toString()).hasMatch()
                || !QRegularExpression("^[a-f0-9]{64}$").match(body.value("expectedScope").toString()).hasMatch())
                return bad(400,"INVALID_REQUEST","恢复须仅提供历史修订、预期草稿修订和完整配置作用域。 ");
            if (body.value("expectedDraftRevision").toString()!=meta("draft"))
                return bad(409,"REVISION_CONFLICT","草稿版本已变化，请重新读取。 ");
            const auto source = m_repository->revision(body.value("revision").toString());
            if (!source.ok) return bad(503,"STORAGE_UNAVAILABLE","历史修订查询失败。 ");
            if (!source.value) return bad(404,"NOT_FOUND","历史修订已不存在；未恢复草稿。 ");
            bytes=projectBytes(body.value("revision").toString());
            const auto document=QJsonDocument::fromJson(bytes);
            if (bytes.isEmpty() || !document.isObject()) return bad(503,"STORAGE_UNAVAILABLE","历史配置正文或摘要损坏。 ");
            const QString scope=QString::fromLatin1(QCryptographicHash::hash(document.toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
            if (scope!=body.value("expectedScope").toString()) return bad(409,"SCOPE_CONFLICT","历史配置与选定补发作用域不匹配。 ");
        } else {
            if (!body.value("expectedRevision").isString() || body.value("expectedRevision").toString()!=meta("draft")) return bad(409,"REVISION_CONFLICT","草稿版本已变化，请重新读取");
            if (!body.value("project").isObject()) return bad(400,"INVALID_REQUEST","project 必须是工程对象");
            bytes=QJsonDocument(body.value("project").toObject()).toJson(QJsonDocument::Compact);
        }
        if (bytes.size()>8*1024*1024) return bad(413,"PAYLOAD_TOO_LARGE","工程超过 8 MiB");
        const auto saved = m_repository->saveDraft(bytes, trace, restore ? body.value("revision").toString() : QString{});
        if (!saved.ok()) {
            if (saved.auditFailed) { m_error="审计写入失败"; m_phase=Phase::Error; }
            return bad(503,"STORAGE_UNAVAILABLE",saved.error);
        }
        publish("config.draft",meta("draft")); return success(configuration());
    }
    if (path=="/api/v1/config/validate" && method=="POST") {
        const QString revision=body.value("revision").toString();
        if (revision.isEmpty() || revision!=meta("draft")) return bad(409,"REVISION_CONFLICT","只能校验当前草稿");
        ForwardRuntimeHost validator; const auto loaded=validator.load(projectBytes(revision),{},true);
        if (!loaded) { audit("config.validate",revision,"rejected",trace); return bad(422,"INVALID_CONFIG",loaded.error().message); }
        const auto saved = m_repository->validateRevision(revision, trace);
        if (!saved.ok()) {
            if (saved.auditFailed) { m_error="审计写入失败"; m_phase=Phase::Error; }
            return bad(503,"STORAGE_UNAVAILABLE",saved.error);
        }
        publish("config.validated",revision); return success({{"revision",revision},{"valid",true},{"issues",QJsonArray{}}});
    }
    if ((path=="/api/v1/config/apply" || path=="/api/v1/config/rollback") && method=="POST") {
        if (!body.contains("expectedActiveRevision") || !(body.value("expectedActiveRevision").isNull() || body.value("expectedActiveRevision").isString())) return bad(400,"INVALID_REQUEST","须提供 expectedActiveRevision");
        const bool rollback=path.endsWith("rollback");
        const QString revision=rollback?meta("previous"):body.value("revision").toString();
        if (rollback && revision.isEmpty()) return bad(409,"NO_PREVIOUS_VERSION","没有可回滚的版本");
        return apply(revision,body.value("expectedActiveRevision").toString(),trace,rollback);
    }
    if (path.startsWith("/api/v1/operations/") && method=="GET") {
        const QString id=path.mid(QStringLiteral("/api/v1/operations/").size());
        const auto row = m_repository->operation(id);
        if (!row.ok || !row.value) return bad(404,"NOT_FOUND","操作不存在");
        const QString error = row.value->error;
        return success({{"id",id},{"state",row.value->state},{"error",error.isEmpty()?QJsonValue(QJsonValue::Null):QJsonValue(QJsonObject{{"code","APPLY_FAILED"},{"message",error}})}});
    }
    if (method=="GET" && path=="/api/v1/logs") {
        LocalConfigurationRepository::LogFilter filter;
        const auto field = [&](const QString &key) -> std::optional<QString> { return query.contains(key) ? std::optional<QString>{query.value(key).toString()} : std::nullopt; };
        filter.level=field("level"); filter.resource=field("resource"); filter.from=field("from"); filter.to=field("to");
        filter.text=query.value("q").toString(); filter.sort=query.value("sort").toString("id"); filter.order=query.value("order").toString("desc");
        const auto page = m_repository->logs(filter, offset, limit);
        if (!page.ok || !page.value) return bad(503,"STORAGE_UNAVAILABLE","日志查询失败");
        QJsonArray items;
        for (const auto &record : page.value->items) items.append(QJsonObject{{"id",record.id},{"time",record.time},{"level",record.level},{"resource",record.resource},{"message",record.message}});
        return success({{"items",items},{"total",page.value->total},{"offset",offset},{"limit",limit},{"suppressed",QString::number(m_suppressedLogs)}});
    }
    if (method=="GET" && (path=="/api/v1/config/history" || path=="/api/v1/audit-events")) {
        const bool history=path=="/api/v1/config/history";
        QJsonArray items; int total=0;
        if (history) {
            const auto page = m_repository->revisions(offset, limit);
            if (!page.ok || !page.value) return bad(503,"STORAGE_UNAVAILABLE","查询失败");
            total=page.value->total;
            for (const auto &record : page.value->items) items.append(QJsonObject{{"revision",record.id},{"status",record.status},{"createdAt",record.createdAt},{"sha256",record.sha256}});
        } else {
            const auto page = m_repository->audits(offset, limit);
            if (!page.ok || !page.value) return bad(503,"STORAGE_UNAVAILABLE","查询失败");
            total=page.value->total;
            for (const auto &record : page.value->items) items.append(QJsonObject{{"id",record.id},{"time",record.time},{"action",record.action},{"resource",record.resource},{"result",record.result},{"traceId",record.traceId}});
        }
        return success({{"items",items},{"total",total},{"offset",offset},{"limit",limit}});
    }
    if (method=="GET" && (path=="/api/v1/channels" || path=="/api/v1/points" || path=="/api/v1/forward-rules")) {
        const QString key=path.endsWith("channels")?"channels":path.endsWith("points")?"points":"forwardRules";
        const QJsonObject project=QJsonDocument::fromJson(projectBytes(meta("active"))).object();
        const QJsonArray all=project.value(key).toArray();
        QVector<QJsonObject> selected;
        QSet<QString> channelPoints;
        QHash<QString,int> channelCapacities;
        if (key=="channels" && m_current)
            for (const auto &definition:m_current->runtime().project().channels)
                channelCapacities.insert(definition.id.value,definition.requestQueue.capacity);
        const QString channel=query.value("channelId").toString();
        if (key=="points" && !channel.isEmpty()) {
            for (const auto &value:project.value("bindings").toArray()) {
                const auto binding=value.toObject();
                if (binding.value("channelId")==channel) channelPoints.insert(binding.value("pointId").toString());
            }
        }
        const QString text=query.value("q").toString(),quality=query.value("quality").toString();
        for (const auto &value:all) {
            const auto item=value.toObject();
            if (key=="points") {
                const QString id=item.value("id").toString();
                if ((!channel.isEmpty() && !channelPoints.contains(id))
                    || (!text.isEmpty() && !id.contains(text,Qt::CaseInsensitive)
                        && !item.value("name").toString().contains(text,Qt::CaseInsensitive))) continue;
                if (!quality.isEmpty() && qualityName(m_current?m_current->runtime().pointStore()->value({id}):std::nullopt)!=quality) continue;
            }
            selected.append(item);
        }
        if (key=="points" && (query.contains("sort") || query.contains("order"))) {
            const QString sort=query.value("sort").toString("id");
            const bool descending=query.value("order")=="desc";
            std::sort(selected.begin(),selected.end(),[&](const QJsonObject &a,const QJsonObject &b) {
                int compared=QString::compare(a.value(sort).toString(),b.value(sort).toString(),Qt::CaseSensitive);
                if (!compared) compared=QString::compare(a.value("id").toString(),b.value("id").toString(),Qt::CaseSensitive);
                return descending?compared>0:compared<0;
            });
        }
        QJsonArray items;
        for (int i=offset;i<qMin(selected.size(),offset+limit);++i) {
            QJsonObject item=selected.at(i);
            if (key=="channels") {
                item.insert("protocol",protocolName(item.value("protocol").toInt()));
                item.insert("role",roleName(item.value("role").toInt()));
                item.insert("state",m_current?channelName(m_current->runtime().channelManager()->state({item.value("id").toString()})):"stopped");
                if (m_current) {
                    const auto result=m_current->runtime().channelManager()->statistics({item.value("id").toString()});
                    if (result) {
                        const auto &v=result.value();
                        item.insert("statistics",QJsonObject{{"receivedPoints",QString::number(v.receivedPointCount)},
                            {"submittedPoints",QString::number(v.transmittedPointCount)},{"receivedBytes",QString::number(v.receivedByteCount)},
                            {"sentBytes",QString::number(v.transmittedByteCount)},{"failedRequests",QString::number(v.failedRequestCount)},
                            {"timedOutRequests",QString::number(v.timedOutRequestCount)},{"droppedRequests",QString::number(v.droppedRequestCount)},
                            {"reconnects",QString::number(v.reconnectCount)},{"queued",v.queuedRequestCount},{"inFlight",v.inFlightRequestCount},
                            {"lastError",v.lastError?QJsonValue(v.lastError.message):QJsonValue(QJsonValue::Null)}});
                        auto statistics=item.value("statistics").toObject();
                        const auto window=m_metrics.channel(item.value("id").toString());
                        for (auto it=window.begin();it!=window.end();++it) statistics.insert(it.key(),it.value());
                        statistics.insert("queueCapacity",channelCapacities.value(item.value("id").toString()));
                        statistics.insert("generation",QString::number(v.generation));
                        item.insert("statistics",statistics);
                    }
                }
            }
            if (key=="points") {
                item.insert("current",QJsonValue(QJsonValue::Null));
                const auto value=m_current?m_current->runtime().pointStore()->value({item.value("id").toString()}):std::nullopt;
                if(value) {
                    QJsonValue scalar;
                    std::visit([&](const auto &v){ using T=std::decay_t<decltype(v)>;
                        if constexpr(std::is_same_v<T,qint64>) scalar=QString::number(v);else scalar=QJsonValue(v);},value->value);
                    const auto &q=value->quality;
                    item.insert("current",QJsonObject{{"value",scalar},{"valueType",valueTypeName(valueTypeOf(value->value))},
                        {"receiveTime",value->receiveTimestamp.absoluteUtc.toString(Qt::ISODateWithMs)},
                        {"sourceTime",value->sourceTimestamp?QJsonValue(value->sourceTimestamp->absoluteUtc.toString(Qt::ISODateWithMs)):QJsonValue(QJsonValue::Null)},
                        {"quality",QJsonObject{{"validity",q.validity==Validity::Good?"good":q.validity==Validity::Bad?"bad":"suspect"},
                            {"oldData",q.oldData},{"failure",q.failure},{"blocked",q.blocked},{"substituted",q.substituted},{"overflow",q.overflow},{"test",q.test}}}});
                }
            }
            items.append(item);
        }
        return success({{"items",items},{"total",selected.size()},{"offset",offset},{"limit",limit}});
    }
    if (method=="POST" && path.startsWith("/api/v1/channels/") && path.endsWith("/commands")) {
        if (!m_current) return bad(409,"NO_ACTIVE_CONFIG","尚未应用配置");
        const QString id=path.mid(17,path.size()-17-9); const QString command=body.value("command").toString();
        const auto &channels=m_current->runtime().project().channels;
        if (std::none_of(channels.begin(),channels.end(),[&](const ChannelDefinition &c){return c.id.value==id;})) return bad(404,"NOT_FOUND","通道不存在");
        if (command=="read") {
            if (body.size()!=2 || !body.value("bindingId").isString() || body.value("bindingId").toString().isEmpty())
                return bad(400,"INVALID_COMMAND","read 须提供 bindingId，且不得含额外字段");
            const auto &project=m_current->runtime().project();
            const auto binding=std::find_if(project.bindings.begin(),project.bindings.end(),[&](const PointBinding &b) {
                return b.id.value==body.value("bindingId").toString() && b.channelId.value==id;
            });
            if (binding==project.bindings.end()) return bad(404,"NOT_FOUND","通道点绑定不存在");
            const auto *address=std::get_if<Iec61850Address>(&binding->address);
            if (!binding->enabled || binding->mode!=BindingMode::DataInput || !address || address->access!=Iec61850Access::Observe)
                return bad(422,"INVALID_BINDING","仅支持启用的 IEC61850 采集绑定读取");
            audit("channel.read",id,"requested",trace);
            if (m_phase==Phase::Error) return bad(503,"STORAGE_UNAVAILABLE","无法保存操作审计");
            const auto result=m_current->runtime().read({id},*address);
            audit("channel.read",id,result?"accepted":"rejected",trace);
            if (!result) return bad(409,"COMMAND_REJECTED",result.error().message);
            m_readRequests.insert(result.value().value);
            publish("channel.command",id);
            return success({{"accepted",true},{"id",id},{"bindingId",binding->id.value},
                            {"requestId",QString::number(result.value().value)}},202);
        }
        if ((command!="start" && command!="stop" && command!="restart") || body.size()!=1)
            return bad(400,"INVALID_COMMAND","仅支持 start、stop、restart、read 及其规定字段");
        audit("channel."+command,id,"requested",trace);
        if (m_phase==Phase::Error) return bad(503,"STORAGE_UNAVAILABLE","无法保存操作审计");
        const auto status=command=="start"?m_current->runtime().startChannel({id}):command=="stop"?m_current->runtime().stopChannel({id}):m_current->runtime().restartChannel({id});
        audit("channel."+command,id,status?"accepted":"rejected",trace);
        if (!status) return bad(409,"COMMAND_REJECTED",status.error().message);
        publish("channel.command",id); return success({{"accepted",true},{"id",id}},202);
    }
    return bad(404,"NOT_FOUND","接口不存在或不支持此方法");
}
} // namespace PowerCommForwarder
