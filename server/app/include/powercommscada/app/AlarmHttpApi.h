#pragma once
#include "powercommscada/app/ScopeReadAccess.h"
#include "powercommscada/alarm/AlarmInhibition.h"

#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/ForwardNodeConnectionMonitor.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/app/SessionHttpSecurity.h"
#include "powercommscada/identity/AuthenticationWorker.h"
#include "powercommscada/project/Project.h"
#include "powercommscada/project/ProjectRevision.h"
#include "powercommscada/alarm/IAlarmRuleRepository.h"
#include "powercommscada/alarm/IAlarmRuntimeRepository.h"
#include "powercommscada/alarm/IAlarmRecoveryRepository.h"
#include "powercommscada/alarm/IAlarmRecoveryAnchorRepository.h"
#include "powercommscada/alarm/AlarmAnchorReplay.h"
#include "powercommscada/alarm/AlarmCheckpointReplay.h"
#include "powercommscada/alarm/AlarmTransitionQuery.h"

#include <QMutex>
#include <QThreadPool>
#include <functional>
#include <memory>

namespace powercommscada::app {

// One facade per worker task. Repository connections never cross threads.
class IAlarmHttpBackend
{
public:
    virtual ~IAlarmHttpBackend() = default;
    virtual persistence::DbResult<std::optional<project::Project>> project(QStringView projectId) = 0;
    virtual persistence::DbResult<std::optional<project::ProjectRevision>> revision(QStringView revisionId) = 0;
    virtual persistence::DbResult<QList<alarm::AlarmRuleRecord>> rules(QStringView projectId, QStringView revisionId) = 0;
    virtual persistence::DbResult<std::optional<alarm::AlarmRuleRecord>> rule(QStringView projectId, QStringView revisionId, QStringView ruleId) = 0;
    virtual persistence::DbResult<alarm::AlarmRuleSaveResult> saveDraft(const alarm::AlarmRuleRecord &, quint64 expectedRule, quint64 expectedRevision) = 0;
    virtual persistence::DbResult<std::optional<alarm::AlarmRuntimeRecord>> state(const alarm::AlarmRule &) = 0;
    virtual persistence::DbResult<QVector<alarm::AlarmRuntimeRecord>> states(QStringView projectId, QStringView revisionId) = 0;
    virtual persistence::DbResult<QVector<alarm::AlarmTransitionRecord>> events(QStringView projectId, QStringView revisionId, QStringView ruleId, qsizetype limit, quint64 afterOrdinal) = 0;
    virtual persistence::DbResult<alarm::AlarmTransitionPage> history(const alarm::AlarmTransitionQuery &)
    { return persistence::DbResult<alarm::AlarmTransitionPage>::failure({persistence::DbErrorCode::Unavailable, {}, {}, true}); }
    virtual persistence::DbResult<alarm::AlarmTransitionSnapshot> exportSnapshot(
        const alarm::AlarmTransitionQuery &, const std::function<bool()> &)
    { return persistence::DbResult<alarm::AlarmTransitionSnapshot>::failure({persistence::DbErrorCode::Unavailable, {}, {}, true}); }
    virtual persistence::DbResult<QVector<alarm::AlarmRecoveryStoredRecord>> recovery(QStringView, QStringView, qsizetype, quint64)
    { return persistence::DbResult<QVector<alarm::AlarmRecoveryStoredRecord>>::failure({persistence::DbErrorCode::Unavailable, {}, {}, true}); }
    virtual persistence::DbResult<QVector<alarm::AlarmRecoveryAnchorView>> anchors(QStringView, QStringView, qsizetype, quint64)
    { return persistence::DbResult<QVector<alarm::AlarmRecoveryAnchorView>>::failure({persistence::DbErrorCode::Unavailable, {}, {}, true}); }
    virtual persistence::DbResult<std::optional<alarm::AlarmAnchorReplayReport>> replay(QStringView, QStringView, quint64, quint64)
    { return persistence::DbResult<std::optional<alarm::AlarmAnchorReplayReport>>::failure({persistence::DbErrorCode::Unavailable, {}, {}, true}); }
    virtual persistence::DbResult<std::optional<alarm::AlarmCheckpointReplayReport>> checkpointReplay(QStringView, QStringView, quint64, quint64)
    { return persistence::DbResult<std::optional<alarm::AlarmCheckpointReplayReport>>::failure({persistence::DbErrorCode::Unavailable, {}, {}, true}); }
};
using AlarmHttpBackendFactory = std::function<std::unique_ptr<IAlarmHttpBackend>()>;
AlarmHttpBackendFactory createMySqlAlarmHttpBackendFactory(AppConfig::IdentitySettings settings,
    std::shared_ptr<const ISecretProvider> secrets);

using AlarmAcknowledgementDispatcher = std::function<QFuture<persistence::DbResult<alarm::AlarmRuntimeRecord>>(
    alarm::AlarmRule, alarm::AlarmAcknowledgement, quint64, std::function<bool()>)>;
using AlarmNodeConnection = std::function<ForwardNodeConnectionObservation(const alarm::AlarmRule &)>;
using AlarmInhibitionProvider = std::function<alarm::AlarmInhibitionStatus(const alarm::AlarmRule &)>;
using AlarmChannelState = std::function<QJsonObject(const alarm::AlarmRule &)>;
using AlarmRuntimeAvailability = std::function<bool(const alarm::AlarmRule &)>;

class AlarmHttpApi final
{
public:
    void setScopeReadAccess(ScopeReadAccess access) { m_scopeAccess = std::move(access); }
    static constexpr qsizetype MaximumInFlight = 16;
    static constexpr qsizetype MaximumBodyBytes = 16 * 1024;
    AlarmHttpApi(identity::BoundedAuthenticationWorker &auth, AuthenticationHttpPolicy policy,
        AlarmHttpBackendFactory backend, AlarmAcknowledgementDispatcher acknowledge = {},
        AlarmRuntimeAvailability available = {}, AlarmNodeConnection nodeConnection = {}, AlarmInhibitionProvider inhibition = {}, AlarmChannelState channelState = {});
    ~AlarmHttpApi();
    QFuture<transport::HttpResponse> draft(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> saveDraft(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> published(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> states(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> events(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> historySnapshotExport(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> historyExport(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> history(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> recovery(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> anchors(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> anchorReplay(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> checkpointReplay(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> maintenance(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> shelve(const transport::HttpRequest &);
    QFuture<transport::HttpResponse> acknowledge(const transport::HttpRequest &);
    void resume();
    void stop();
    qsizetype inFlight() const;
    quint64 rejectedCount() const;
private:
    ScopeReadAccess m_scopeAccess;
    enum class Operation { Draft, Save, Published, States, Events, History, HistoryExport, HistorySnapshotExport, Recovery, Anchors, AnchorReplay, CheckpointReplay, Acknowledge, Shelve, Maintenance };
    QFuture<transport::HttpResponse> handle(const transport::HttpRequest &, Operation);
    identity::BoundedAuthenticationWorker &m_auth;
    AuthenticationHttpPolicy m_policy;
    AlarmHttpBackendFactory m_backend;
    AlarmAcknowledgementDispatcher m_acknowledge;
    AlarmRuntimeAvailability m_available;
    AlarmNodeConnection m_nodeConnection;
    AlarmInhibitionProvider m_inhibition;
    AlarmChannelState m_channelState;
    mutable QMutex m_mutex;
    QThreadPool m_pool;
    qsizetype m_inFlight = 0;
    quint64 m_rejected = 0;
    bool m_stopping = false;
};
} // namespace powercommscada::app
