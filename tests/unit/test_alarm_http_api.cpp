#include "ScopeReadTestSupport.h"
#include "powercommscada/app/ForwardChannelStateMonitor.h"
#include "powercommscada/app/AlarmHttpApi.h"
#include "powercommscada/identity/Session.h"
#include <QJsonArray>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QMutexLocker>
#include <QSemaphore>
#include <QTest>
#include <QThread>
#include <atomic>
#include <limits>
using namespace powercommscada;
namespace {
template<typename T> persistence::DbResult<T> okay(T value){return persistence::DbResult<T>::success(std::move(value));}
template<typename T> persistence::DbResult<T> conflict(){return persistence::DbResult<T>::failure({persistence::DbErrorCode::Conflict,{},{},false});}
alarm::AlarmRule rule(QString revision=QStringLiteral("revision-draft"),QString point=QStringLiteral("point-1"),QString id=QStringLiteral("rule-1"))
{return {QStringLiteral("project-1"),QStringLiteral("node-1"),std::move(id),QStringLiteral("v1"),std::move(revision),std::move(point),QStringLiteral("binding-1"),QStringLiteral("channel-1")};}
identity::RoleBinding binding(QString permission,identity::ScopeType scope=identity::ScopeType::Project,QString scopeId=QStringLiteral("project-1"))
{identity::RoleBinding result;result.subjectId=QStringLiteral("user-1");result.roleId=QStringLiteral("role-1");result.projectId=QStringLiteral("project-1");result.scopeType=scope;result.scopeId=std::move(scopeId);result.permissions.insert(std::move(permission));return result;}
struct State {
    QMutex mutex;identity::UserAccount user;identity::AuthorizationSnapshot authorization;identity::IssuedSession session;
    project::Project project;project::ProjectRevision draft,published;
    QList<alarm::AlarmRuleRecord> rules;QVector<alarm::AlarmRuntimeRecord> states;QVector<alarm::AlarmTransitionRecord> events;
    QVector<alarm::AlarmRecoveryStoredRecord> recoveryRows;
    QVector<alarm::AlarmRecoveryAnchorView> anchorRows;
    std::optional<alarm::AlarmAnchorReplayReport> replayReport;
    std::optional<alarm::AlarmCheckpointReplayReport> checkpointReport;
    std::optional<alarm::AlarmTransitionPage> historyPage;
    std::optional<persistence::DbError> replayError;
    bool revoked=false,revokeExportDuringRead=false,revokeDuringRead=false,revokeDuringBaseline=false,revokeOnRevision=false,disableDuringRecovery=false,anchorsUnavailable=false,unknown=false;int projectReads=0;std::atomic<int>factories{0},saves{0},acks{0},recoveryReads{0},anchorReads{0},replayReads{0},checkpointReads{0},historyReads{0};std::atomic<bool>wrongThread{false};
    QThread*mainThread=QThread::currentThread();QSemaphore*gate=nullptr;
};
class IdentityBackend final:public identity::IIdentityBackend {
public:explicit IdentityBackend(std::shared_ptr<State> state):m_state(std::move(state)){}
identity::AuthenticationResult authenticate(identity::AuthenticationRequest)override{return {};}
identity::LogoutResult logout(identity::LogoutRequest)override{return {};}
identity::CurrentSessionResult currentSession(identity::CurrentSessionRequest request)override{QMutexLocker lock(&m_state->mutex);if(m_state->revoked||request.rawToken!=m_state->session.rawToken)return {identity::CurrentSessionOutcome::InvalidSession,identity::CurrentSessionDiagnostic::SessionNotFound,std::nullopt};identity::CurrentSessionSuccess success;success.user=m_state->user;success.session=m_state->session.record;success.authorization=m_state->authorization;return {identity::CurrentSessionOutcome::Success,identity::CurrentSessionDiagnostic::None,std::move(success),request.nowUtc};}
private:std::shared_ptr<State>m_state;
};
class Backend final:public app::IAlarmHttpBackend {
public:explicit Backend(std::shared_ptr<State>state):m_state(std::move(state)),m_thread(QThread::currentThread()){++m_state->factories;if(m_thread==m_state->mainThread)m_state->wrongThread=true;if(m_state->gate)m_state->gate->acquire();}
~Backend()override{if(m_thread!=QThread::currentThread())m_state->wrongThread=true;}
persistence::DbResult<std::optional<project::Project>> project(QStringView id)override{QMutexLocker lock(&m_state->mutex);if(++m_state->projectReads>1&&m_state->revokeDuringBaseline)m_state->authorization.bindings.clear();return okay(id==m_state->project.projectId?std::optional{m_state->project}:std::nullopt);}
persistence::DbResult<std::optional<project::ProjectRevision>> revision(QStringView id)override{QMutexLocker lock(&m_state->mutex);if(m_state->revokeOnRevision)m_state->authorization.bindings.clear();if(id==m_state->draft.revisionId)return okay(std::optional{m_state->draft});if(id==m_state->published.revisionId)return okay(std::optional{m_state->published});return okay(std::optional<project::ProjectRevision>{});}
persistence::DbResult<QList<alarm::AlarmRuleRecord>> rules(QStringView,QStringView revision)override{QMutexLocker lock(&m_state->mutex);QList<alarm::AlarmRuleRecord>rows;for(const auto&record:m_state->rules)if(record.rule.configRevision==revision)rows.append(record);if(m_state->revokeDuringRead)m_state->authorization.bindings.clear();return okay(rows);}
persistence::DbResult<std::optional<alarm::AlarmRuleRecord>> rule(QStringView,QStringView revision,QStringView id)override{for(const auto&record:m_state->rules)if(record.rule.configRevision==revision&&record.rule.ruleId==id)return okay(std::optional{record});return okay(std::optional<alarm::AlarmRuleRecord>{});}
persistence::DbResult<alarm::AlarmRuleSaveResult> saveDraft(const alarm::AlarmRuleRecord &record,quint64 expected,quint64 revision)override{QMutexLocker lock(&m_state->mutex);if(m_state->unknown)return persistence::DbResult<alarm::AlarmRuleSaveResult>::failure({persistence::DbErrorCode::CommitResultUnknown,QStringLiteral("secret SQL path"),{},false});if(revision!=m_state->draft.rowVersion)return conflict<alarm::AlarmRuleSaveResult>();for(const auto&stored:m_state->rules)if(stored.rule.configRevision==record.rule.configRevision&&stored.rule.ruleId==record.rule.ruleId&&stored.rowVersion!=expected)return conflict<alarm::AlarmRuleSaveResult>();++m_state->saves;m_state->rules.append(record);return okay(alarm::AlarmRuleSaveResult{record,++m_state->draft.rowVersion});}
persistence::DbResult<std::optional<alarm::AlarmRuntimeRecord>> state(const alarm::AlarmRule &rule)override{for(const auto&record:m_state->states)if(alarm::alarmRuleFingerprint(record.rule)==alarm::alarmRuleFingerprint(rule))return okay(std::optional{record});return okay(std::optional<alarm::AlarmRuntimeRecord>{});}
persistence::DbResult<QVector<alarm::AlarmRuntimeRecord>> states(QStringView,QStringView revision)override{QMutexLocker lock(&m_state->mutex);QVector<alarm::AlarmRuntimeRecord>rows;for(const auto&record:m_state->states)if(record.rule.configRevision==revision)rows.append(record);if(m_state->revokeDuringRead)m_state->authorization.bindings.clear();return okay(rows);}
persistence::DbResult<QVector<alarm::AlarmTransitionRecord>> events(QStringView,QStringView revision,QStringView id,qsizetype limit,quint64 after)override{QVector<alarm::AlarmTransitionRecord>rows;for(const auto&event:m_state->events)if(event.rule.configRevision==revision&&event.rule.ruleId==id&&event.ordinal>after&&rows.size()<limit)rows.append(event);return okay(rows);}
persistence::DbResult<alarm::AlarmTransitionPage> history(const alarm::AlarmTransitionQuery &query)override{
    QMutexLocker lock(&m_state->mutex);++m_state->historyReads;
    if(m_state->replayError)return persistence::DbResult<alarm::AlarmTransitionPage>::failure(*m_state->replayError);
    alarm::AlarmTransitionPage page;page.scannedThroughOrdinal=query.afterOrdinal;
    for(const auto &event:m_state->events){if(event.rule.projectId!=query.projectId || event.rule.pointId!=query.pointId || event.ordinal<=query.afterOrdinal)continue;
        if(page.records.size()>=query.limit || page.scannedCount>=alarm::MaximumAlarmHistoryScanRows){page.nextAfterOrdinal=page.scannedThroughOrdinal;break;}
        ++page.scannedCount;page.scannedThroughOrdinal=event.ordinal;if(alarm::matchesAlarmTransitionQuery(query,event))page.records.append(event);
    }
    if(m_state->revokeExportDuringRead)for(auto &grant:m_state->authorization.bindings)grant.permissions.remove(QStringLiteral("alarm.export"));
    if(m_state->revokeDuringRead)m_state->authorization.bindings.clear();if(m_state->disableDuringRecovery)m_state->project.status=project::ProjectStatus::Disabled;
    return okay(m_state->historyPage.value_or(page));
}
persistence::DbResult<QVector<alarm::AlarmRecoveryStoredRecord>> recovery(QStringView project,QStringView point,qsizetype limit,quint64 after)override{QMutexLocker lock(&m_state->mutex);++m_state->recoveryReads;QVector<alarm::AlarmRecoveryStoredRecord>rows;for(const auto&item:m_state->recoveryRows)if(item.record.stream.projectId==project&&item.record.pointId==point&&item.ordinal>after&&rows.size()<limit)rows.append(item);if(m_state->revokeDuringRead)m_state->authorization.bindings.clear();if(m_state->disableDuringRecovery)m_state->project.status=project::ProjectStatus::Disabled;return okay(rows);}
persistence::DbResult<QVector<alarm::AlarmRecoveryAnchorView>> anchors(QStringView project,QStringView point,qsizetype limit,quint64 after)override{QMutexLocker lock(&m_state->mutex);++m_state->anchorReads;if(m_state->anchorsUnavailable)return app::IAlarmHttpBackend::anchors(project,point,limit,after);QVector<alarm::AlarmRecoveryAnchorView>rows;for(const auto&item:m_state->anchorRows)if(item.anchor.identity.projectId==project&&item.point.pointId==point&&item.ordinal>after&&rows.size()<limit)rows.append(item);if(m_state->revokeDuringRead)m_state->authorization.bindings.clear();if(m_state->disableDuringRecovery)m_state->project.status=project::ProjectStatus::Disabled;return okay(rows);}
persistence::DbResult<std::optional<alarm::AlarmAnchorReplayReport>> replay(QStringView,QStringView,quint64,quint64)override{QMutexLocker lock(&m_state->mutex);++m_state->replayReads;if(m_state->replayError)return persistence::DbResult<std::optional<alarm::AlarmAnchorReplayReport>>::failure(*m_state->replayError);if(m_state->revokeDuringRead)m_state->authorization.bindings.clear();if(m_state->disableDuringRecovery)m_state->project.status=project::ProjectStatus::Disabled;return okay(m_state->replayReport);}
persistence::DbResult<alarm::AlarmTransitionSnapshot> exportSnapshot(const alarm::AlarmTransitionQuery &query, const std::function<bool()> &authorize) override {
    using Result=persistence::DbResult<alarm::AlarmTransitionSnapshot>;
    if(!authorize())return Result::failure({persistence::DbErrorCode::PermissionDenied,{},{},false});
    auto page=history(query);if(!page)return Result::failure(page.error());
    if(!authorize())return Result::failure({persistence::DbErrorCode::PermissionDenied,{},{},false});
    return okay(alarm::AlarmTransitionSnapshot{{page.takeValue()}});
}
persistence::DbResult<std::optional<alarm::AlarmCheckpointReplayReport>> checkpointReplay(QStringView,QStringView,quint64,quint64)override{QMutexLocker lock(&m_state->mutex);++m_state->checkpointReads;if(m_state->replayError)return persistence::DbResult<std::optional<alarm::AlarmCheckpointReplayReport>>::failure(*m_state->replayError);if(m_state->revokeDuringRead)m_state->authorization.bindings.clear();if(m_state->disableDuringRecovery)m_state->project.status=project::ProjectStatus::Disabled;return okay(m_state->checkpointReport);}
private:std::shared_ptr<State>m_state;QThread*m_thread;
};
std::shared_ptr<State> initial(){auto state=std::make_shared<State>();const auto now=QDateTime::currentDateTimeUtc();state->user.userId=QStringLiteral("user-1");state->user.username=QStringLiteral("operator");state->user.normalizedUsername=QStringLiteral("operator");state->user.displayName=QStringLiteral("Operator");state->user.authzVersion=2;state->user.rowVersion=1;state->user.createdAtUtc=now.addDays(-1);state->user.updatedAtUtc=now;state->authorization.authzVersion=2;state->authorization.bindings={binding(QStringLiteral("rule.edit")),binding(QStringLiteral("alarm.read")),binding(QStringLiteral("alarm.ack"))};state->session=*identity::SessionTokenService{}.issue(state->user,now);state->project.projectId=QStringLiteral("project-1");state->project.status=project::ProjectStatus::Active;state->project.activeRevisionId=QStringLiteral("revision-live");state->draft.projectId=QStringLiteral("project-1");state->draft.revisionId=QStringLiteral("revision-draft");state->draft.basedOnRevisionId=QStringLiteral("revision-live");state->draft.rowVersion=4;state->published=state->draft;state->published.revisionId=QStringLiteral("revision-live");state->published.status=project::ProjectRevisionStatus::Published;return state;}
struct Harness {
std::shared_ptr<State>state=initial();identity::BoundedAuthenticationWorker auth{[state=state](QString*){return std::make_unique<IdentityBackend>(state);}};
app::AuthenticationHttpPolicy policy{{QStringLiteral("https://scada.example.com")}};
app::AlarmHttpApi api{auth,policy,[state=state]{return std::make_unique<Backend>(state);},[state=state](alarm::AlarmRule selected,alarm::AlarmAcknowledgement ack,quint64 expected,std::function<bool()>authorize){if(!authorize())return app::session_http::ready(persistence::DbResult<alarm::AlarmRuntimeRecord>::failure({persistence::DbErrorCode::PermissionDenied,{},{},false}));for(auto&record:state->states){if(alarm::alarmRuleFingerprint(record.rule)!=alarm::alarmRuleFingerprint(selected))continue;alarm::AlarmStateMachine machine(selected);if(!machine.restoreStale(record.checkpointBytes))return app::session_http::ready(conflict<alarm::AlarmRuntimeRecord>());auto prepared=ack.shelving?machine.prepareShelving(*ack.shelving):machine.prepareAcknowledgement(ack);if(expected!=record.state.rowVersion||prepared.decision!=alarm::AlarmDecision::Prepared||!machine.commit(prepared))return app::session_http::ready(conflict<alarm::AlarmRuntimeRecord>());record.state=machine.state();record.checkpointBytes=machine.checkpoint();++state->acks;return app::session_http::ready(okay(record));}return app::session_http::ready(conflict<alarm::AlarmRuntimeRecord>());}};
Harness(){if(!auth.start())qFatal("authentication failed");}~Harness(){api.stop();auth.stop();}
transport::HttpRequest request(QString endpoint=QStringLiteral("draft")){transport::HttpRequest r;r.method=QStringLiteral("GET");r.path=QStringLiteral("/api/v1/alarms/")+endpoint;r.query=QStringLiteral("projectId=project-1");if(endpoint==QStringLiteral("draft"))r.query+=QStringLiteral("&revisionId=revision-draft");r.headers.insert(QStringLiteral("cookie"),QString::fromLatin1(app::session_http::kSessionCookieName)+u'='+state->session.rawToken);r.headers.insert(QStringLiteral("origin"),QStringLiteral("https://scada.example.com"));r.headers.insert(QStringLiteral("x-csrf-token"),QString::fromLatin1(app::session_http::csrfToken(state->session.rawToken.toLatin1())));r.headers.insert(QStringLiteral("content-type"),QStringLiteral("application/json"));return r;}
transport::HttpRequest saveRequest(alarm::AlarmRule r=rule()){auto request=this->request();request.method=QStringLiteral("PUT");request.query.clear();request.body=QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId","project-1"},{"revisionId","revision-draft"},{"expectedRuleRowVersion","0"},{"expectedRevisionRowVersion","4"},{"enabled",true},{"rule",QJsonDocument::fromJson(alarm::encodeAlarmRule(r)).object()}}).toJson(QJsonDocument::Compact);return request;}
void activate(){auto selected=rule(QStringLiteral("revision-live"));alarm::AlarmStateMachine machine(selected);alarm::AlarmInput input;input.identity={QStringLiteral("project-1"),QStringLiteral("node-1"),QStringLiteral("instance-1"),QStringLiteral("revision-live"),QStringLiteral("stream-1")};input.inputId=QStringLiteral("snapshot-1");input.point.pointId=selected.pointId;input.point.bindingId=selected.bindingId;input.point.channelId=selected.channelId;input.point.sourceGeneration=1;input.point.value=false;input.point.receivedTime={100,0};input.point.quality.validity=realtime::Validity::Good;input.point.quality.freshness=realtime::Freshness::Fresh;auto boundary=machine.prepareBoundary(input);if(!machine.commit(boundary))qFatal("boundary rejected");input.sequence=1;input.inputId=QStringLiteral("input-1");input.point.value=true;input.point.receivedTime={101,0};auto change=machine.prepareLive(input,{200,0});if(!machine.commit(change)||!change.transition)qFatal("live rejected");state->rules.append({selected,true,1});state->states.append({selected,machine.state(),machine.checkpoint()});state->events.append({1,selected,*change.transition});}
transport::HttpRequest ackRequest(){auto request=this->request(QStringLiteral("ack"));request.method=QStringLiteral("POST");request.query.clear();request.body=QJsonDocument(QJsonObject{{"schemaVersion",1},{"projectId","project-1"},{"ruleId","rule-1"},{"occurrenceId",state->states.first().state.occurrenceId},{"acknowledgementId","ack-1"},{"expectedRowVersion",QString::number(state->states.first().state.rowVersion)}}).toJson(QJsonDocument::Compact);return request;}
transport::HttpRequest recoveryRequest(QString suffix=QStringLiteral("&afterOrdinal=0&limit=100")){auto r=request(QStringLiteral("recovery"));r.query+=QStringLiteral("&pointId=point-1")+suffix;return r;}
transport::HttpRequest anchorRequest(QString suffix=QStringLiteral("&afterOrdinal=0&limit=100")){auto r=request(QStringLiteral("anchors"));r.query+=QStringLiteral("&pointId=point-1")+suffix;return r;}
transport::HttpRequest replayRequest(){auto r=request(QStringLiteral("anchor-replay"));r.query+=QStringLiteral("&pointId=point-1&startOrdinal=1&endOrdinal=2");return r;}
transport::HttpRequest checkpointRequest(){auto r=replayRequest();r.path=QStringLiteral("/api/v2/alarms/anchor-replay");return r;}
transport::HttpRequest historyRequest(QString suffix={}){auto r=request(QStringLiteral("history"));r.query+=QStringLiteral("&pointId=point-1&fromSeconds=100&fromNanos=0&throughSeconds=300&throughNanos=0")+suffix;return r;}
void retained(){
    activate();auto event=state->events.first();event.ordinal=2;event.rule.configRevision=QStringLiteral("revision-original");event.rule.ruleId=QStringLiteral("rule-retained");event.transition.configRevision=event.rule.configRevision;event.transition.identity.configRevision=event.rule.configRevision;event.transition.ruleId=event.rule.ruleId;event.transition.transitionId=QStringLiteral("retained-activation");event.transition.point.quality.raw=realtime::RawQuality{QStringLiteral("IEC104"),std::numeric_limits<quint64>::max()};event.transition.point.sourceTime=realtime::SourceInstant{{100,123000000},realtime::TimePrecision::Millisecond,false};state->events.append(event);
    event.ordinal=3;event.transition.kind=alarm::AlarmTransitionKind::Acknowledged;event.transition.transitionId=QStringLiteral("retained-confirmation");event.transition.operatorId=QStringLiteral("user-original");event.transition.inputId=QStringLiteral("ack-original");event.transition.processedTime={220,0};state->events.append(event);
}
void anchor(){
    alarm::AlarmRecoveryAnchorView view;view.ordinal=1;
    view.anchor.anchorId=QStringLiteral("anchor-1");view.anchor.identity={QStringLiteral("project-1"),QStringLiteral("node-1"),QStringLiteral("instance-1"),QStringLiteral("revision-original"),QStringLiteral("point-stream-1")};
    view.anchor.sessionEpoch=1;view.anchor.snapshotId=QStringLiteral("snapshot-1");view.anchor.pointNextSequence=5;view.anchor.chunksSha256=QByteArray(32,'a');view.anchor.eventStreamId=QStringLiteral("event-stream-1");view.anchor.eventReplayFrom=2;view.anchor.eventNextSequence=4;view.anchor.captureId=QStringLiteral("capture-1");
    view.point.pointId=QStringLiteral("point-1");view.point.bindingId=QStringLiteral("binding-1");view.point.channelId=QStringLiteral("channel-1");view.point.sourceGeneration=1;view.point.value=true;view.point.quality.validity=realtime::Validity::Good;view.point.quality.freshness=realtime::Freshness::Fresh;view.point.quality.raw=realtime::RawQuality{QStringLiteral("IEC104"),std::numeric_limits<quint64>::max()};view.point.sourceTime=realtime::SourceInstant{{100,123000000},realtime::TimePrecision::Millisecond,false};view.point.receivedTime={101,0};
    view.pointRules={rule(QStringLiteral("revision-original"))};view.receivedNextSequence=4;view.consumerNextSequence=2;view.inputStatus=alarm::AlarmAnchorInputStatus::Covered;
    if(!alarm::validateAlarmRecoveryAnchorView(view))qFatal("anchor fixture rejected");state->anchorRows.append(view);
    view.ordinal=2;view.anchor.anchorId=QStringLiteral("anchor-2");view.anchor.snapshotId=QStringLiteral("snapshot-2");view.anchor.eventNextSequence=6;view.inputStatus=alarm::AlarmAnchorInputStatus::Pending;state->anchorRows.append(view);
}
void replay(){
    anchor();auto start=state->anchorRows[0],end=state->anchorRows[1];end.receivedNextSequence=6;end.inputStatus=alarm::AlarmAnchorInputStatus::Covered;
    end.anchor.identity.instanceId=QStringLiteral("instance-after-restart");end.anchor.identity.streamId=QStringLiteral("point-stream-after-restart");end.anchor.sessionEpoch=2;end.point.receivedTime={105,0};
    QJsonArray inputs;
    for(quint64 sequence=4;sequence<=5;++sequence){
        inputs.append(QJsonObject{{"eventId",QStringLiteral("replay-event-%1").arg(sequence)},{"eventKind","pointTransition"},{"pointId","point-1"},{"bindingId","binding-1"},{"channelId","channel-1"},{"sourceGeneration","1"},{"sequence",QString::number(sequence)},{"sourceEventId",QJsonValue::Null},{"sourceSequence",QJsonValue::Null},{"effectiveConfigRevision","revision-original"},{"origin","replay"},{"value",QJsonObject{{"kind","singlePoint"},{"value",sequence==5}}},{"quality",QJsonObject{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonObject{{"protocol","IEC104"},{"bits","18446744073709551615"}}}}},{"sourceTime",QJsonObject{{"seconds","100"},{"nanos",123000000},{"precision","millisecond"},{"trust","untrusted"}}},{"receivedTime",QJsonObject{{"seconds",QString::number(100+sequence)},{"nanos",0}}}});
    }
    auto result=alarm::AlarmAnchorReplay::prepare(start,end,inputs,{200,0});if(!result)qFatal("paired replay fixture rejected");state->replayReport=result.takeValue();
}
void checkpoints(bool missing=false){
    state->anchorRows.clear();replay();const auto &original=*state->replayReport;const auto &start=original.start;const auto &end=original.end;
    QVector<alarm::AlarmRecoveryCheckpointRecord> starts,ends;
    if(!missing){
        alarm::AlarmStateMachine machine(start.pointRules.first());
        alarm::AlarmInput input;input.identity={start.anchor.identity.projectId,start.anchor.identity.nodeId,start.anchor.identity.instanceId,start.anchor.identity.configRevision,start.anchor.identity.streamId};input.point=start.point;input.point.value=false;input.point.receivedTime={99,0};input.sequence=1;input.inputId=QStringLiteral("initial-baseline");
        if(!machine.commit(machine.prepareBoundary(input)))qFatal("checkpoint initial boundary rejected");
        input.sequence=2;input.point=start.point;input.point.receivedTime={100,0};input.inputId=QStringLiteral("original-activation");
        if(!machine.commit(machine.prepareLive(input,{100,0})))qFatal("checkpoint activation rejected");
        if(!machine.commit(machine.prepareAcknowledgement({machine.state().occurrenceId,QStringLiteral("user-original"),QStringLiteral("ack-original"),{100,0}})))qFatal("checkpoint acknowledgement rejected");
        const auto freeze=[&](const alarm::AlarmRecoveryAnchorView &view){
            alarm::AlarmInput boundary;boundary.identity={view.anchor.identity.projectId,view.anchor.identity.nodeId,view.anchor.identity.instanceId,view.anchor.identity.configRevision,view.anchor.identity.streamId};boundary.point=view.point;boundary.sequence=view.anchor.pointNextSequence-1;boundary.inputId=view.anchor.snapshotId;
            if(!machine.commit(machine.prepareBoundary(boundary)))qFatal("checkpoint frozen boundary rejected");
            alarm::AlarmRuntimeRecord runtime{machine.rule(),machine.state(),machine.checkpoint()};
            alarm::AlarmRecoveryCheckpointRecord record{view.ordinal,alarm::alarmRecoveryCheckpointId(view.anchor,runtime),view.anchor,{200,0},runtime};
            if(!alarm::validateAlarmRecoveryCheckpointRecord(record,view))qFatal("frozen checkpoint fixture rejected");return record;
        };
        starts.append(freeze(start));
        for(quint64 sequence=5;sequence<=6;++sequence){input.identity=machine.state().identity;input.sequence=sequence;input.point=end.point;input.point.value=sequence==6;input.point.receivedTime={qint64(99+sequence),0};input.inputId=QStringLiteral("live-%1").arg(sequence);if(!machine.commit(machine.prepareLive(input,{200,0})))qFatal("checkpoint endpoint live rejected");}
        ends.append(freeze(end));
    }
    auto prepared=alarm::AlarmCheckpointReplay::prepare(start,end,starts,ends,original.inputEvents,{200,0});if(!prepared)qFatal("checkpoint replay fixture rejected");state->checkpointReport=prepared.takeValue();
}
void recover(){
    const auto original=rule(QStringLiteral("revision-original"));event::EventConsumerPage page;
    page.checkpoint.stream={QStringLiteral("project-1"),QStringLiteral("node-1"),QStringLiteral("event-stream-1")};
    page.checkpoint.consumerId=alarm::AlarmEventRecovery::consumerId();
    for(quint64 sequence=1;sequence<=3;++sequence){
        const QJsonObject value{{"kind","singlePoint"},{"value",sequence==2}};
        const QJsonObject quality{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonObject{{"protocol","IEC104"},{"bits","18446744073709551615"}}}};
        const QJsonObject sourceTime{{"seconds","100"},{"nanos",123000000},{"precision","millisecond"},{"trust","untrusted"}};
        page.events.append(QJsonObject{{"eventId",QStringLiteral("event-%1").arg(sequence)},{"eventKind","pointTransition"},{"pointId","point-1"},{"bindingId","binding-1"},{"channelId","channel-1"},{"sourceGeneration","1"},{"sequence",QString::number(sequence)},{"sourceEventId",QJsonValue::Null},{"sourceSequence",QJsonValue::Null},{"effectiveConfigRevision","revision-original"},{"origin","replay"},{"value",value},{"quality",quality},{"sourceTime",sourceTime},{"receivedTime",QJsonObject{{"seconds",QString::number(100+sequence)},{"nanos",0}}}});
    }
    const auto result=alarm::AlarmEventRecovery::prepare(page,[original](QStringView,QStringView,QStringView){return okay(std::optional<QVector<alarm::AlarmRule>>{QVector<alarm::AlarmRule>{original}});},{200,0});
    if(!result||result.value().records.size()!=3)qFatal("recovery fixture rejected");
    quint64 ordinal=0;for(const auto&record:result.value().records)state->recoveryRows.append({++ordinal,record});
}
};
transport::HttpResponse wait(QFuture<transport::HttpResponse>future){future.waitForFinished();return future.result();}
QJsonObject json(const transport::HttpResponse&r){return QJsonDocument::fromJson(r.body).object();}
}
class AlarmHttpApiTest:public QObject {
Q_OBJECT
private slots:
void readsCompleteCapacityAndRejectsOverflow(){
 Harness h;
 for(int i=0;i<alarm::MaximumRevisionAlarmRules;++i)h.state->rules.append({rule("revision-draft","point-1",QStringLiteral("capacity-%1").arg(i)),true,1});
 const auto response=wait(h.api.draft(h.request()));QCOMPARE(response.status,200);
 QCOMPARE(json(response)["rules"].toArray().size(),alarm::MaximumRevisionAlarmRules);
 h.state->rules.append({rule("revision-draft","point-1","overflow"),true,1});
 QCOMPARE(wait(h.api.draft(h.request())).status,503);
}
void ancestorAlarmReadKeepsWritesAndExportsExact(){
 Harness h;h.retained();
 auto inherited=scope_read_test::descendant(binding("alarm.read",identity::ScopeType::Area,"area-parent"));
 inherited.permissions.unite({"alarm.ack","alarm.export","rule.edit"});h.state->authorization.bindings={inherited};
 auto resolver=std::make_shared<scope_read_test::Resolver>();h.api.setScopeReadAccess(resolver->access());
 const auto visible=wait(h.api.states(h.request("states")));QCOMPARE(visible.status,200);QCOMPARE(json(visible)["states"].toArray().size(),1);
 QCOMPARE(wait(h.api.history(h.historyRequest())).status,200);
 QCOMPARE(wait(h.api.acknowledge(h.ackRequest())).status,403);QCOMPARE(h.state->acks.load(),0);
 auto exporting=h.historyRequest();exporting.path="/api/v1/alarms/history-export";QCOMPARE(wait(h.api.historyExport(exporting)).status,403);
 QCOMPARE(wait(h.api.saveDraft(h.saveRequest())).status,403);QCOMPARE(h.state->saves.load(),0);
 resolver->movePoint(u"point-1","equipment-2",true);
 bool sent=false;QVERIFY(visible.outboundGuard);QVERIFY(!visible.outboundGuard([&]{sent=true;}));QVERIFY(!sent);
 QCOMPARE(wait(h.api.history(h.historyRequest())).status,403);
}
void calculatedSourcesRequireOneBindingForResultAndDependencies(){
 Harness h;auto resolver=std::make_shared<scope_read_test::Resolver>();h.api.setScopeReadAccess(resolver->access());auto selected=rule("revision-live");selected.nodeId.clear();selected.bindingId.clear();selected.channelId.clear();selected.severity="warning";selected.guidance=QStringLiteral("");selected.calculation=alarm::AlarmRule::CalculationSource{QString(64,'a'),{"point-2"}};
 alarm::AlarmStateMachine machine(selected);const QJsonObject quality{{"validity","good"},{"freshness","fresh"},{"test",false},{"substituted",false},{"raw",QJsonValue::Null}};
 const auto observation=[&](int sequence,bool active){return QJsonObject{{"schemaVersion",1},{"sourceKind","calculated"},{"projectId",selected.projectId},{"configRevision",selected.configRevision},{"pointId",selected.pointId},{"definitionSha256",selected.calculation->definitionSha256},{"executionId","center-execution"},{"sequence",QString::number(sequence)},{"availability","current"},{"value",QJsonObject{{"kind","singlePoint"},{"value",active}}},{"quality",quality},{"sourceTime",QJsonValue::Null},{"calculatedAt",QJsonObject{{"seconds",QString::number(100+sequence)},{"nanos",0}}},{"dependencies",QJsonArray{"point-2"}},{"evidence",QJsonArray{}},{"errorCode",""}};};
 auto prepared=machine.prepareCalculated(observation(1,false),{200,0},true);QVERIFY(machine.commit(prepared));prepared=machine.prepareCalculated(observation(2,true),{201,0});QVERIFY(prepared.transition);QVERIFY(machine.commit(prepared));
 h.state->rules={{selected,true,1}};h.state->states={{selected,machine.state(),machine.checkpoint()}};h.state->events={{1,selected,*prepared.transition}};
 auto output=binding("alarm.read",identity::ScopeType::Point,"point-1"),input=binding("alarm.read",identity::ScopeType::Point,"point-2");for(auto *grant:{&output,&input})grant->permissions.unite({"alarm.export","alarm.ack","rule.edit"});h.state->authorization.bindings={output,input};
 auto response=wait(h.api.states(h.request("states")));QCOMPARE(response.status,200);QVERIFY(json(response)["states"].toArray().isEmpty());QCOMPARE(wait(h.api.acknowledge(h.ackRequest())).status,403);QCOMPARE(h.state->acks.load(),0);
 QCOMPARE(wait(h.api.history(h.historyRequest())).status,403);auto exporting=h.historyRequest();exporting.path="/api/v1/alarms/history-export";QCOMPARE(wait(h.api.historyExport(exporting)).status,403);
 auto draft=selected;draft.configRevision="revision-draft";h.state->rules.append({draft,true,1});QCOMPARE(wait(h.api.saveDraft(h.saveRequest(draft))).status,403);
 auto project=binding("alarm.read");project.permissions.unite({"alarm.export","alarm.ack","rule.edit"});h.state->authorization.bindings={project};
 response=wait(h.api.states(h.request("states")));QCOMPARE(response.status,200);const auto visible=json(response)["states"].toArray();QCOMPARE(visible.size(),1);const auto record=visible[0].toObject(),state=record["state"].toObject();QCOMPARE(state["sourceKind"].toString(),QStringLiteral("calculated"));QVERIFY(!state.contains("pendingActive"));QVERIFY(!record.contains("nodeConnection"));QVERIFY(!record.contains("channelState"));QVERIFY(!state.contains("identity"));
 QCOMPARE(wait(h.api.history(h.historyRequest())).status,200);QCOMPARE(wait(h.api.historyExport(exporting)).status,200);
 h.state->authorization.bindings={output};resolver->revoke();bool sent=false;QVERIFY(response.outboundGuard);QVERIFY(!response.outboundGuard([&]{sent=true;}));QVERIFY(!sent);
}
void requiresCurrentSessionBeforeStorage(){Harness h;auto r=h.request();r.headers.remove("cookie");QCOMPARE(wait(h.api.draft(r)).status,401);QCOMPARE(h.state->factories.load(),0);h.state->revoked=true;QCOMPARE(wait(h.api.draft(h.request())).status,401);QCOMPARE(h.state->factories.load(),0);}
void requiresOriginAndCsrf(){Harness h;auto r=h.saveRequest();r.headers.insert("origin","https://attacker.example");QCOMPARE(wait(h.api.saveDraft(r)).status,403);r=h.saveRequest();r.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.saveDraft(r)).status,403);QCOMPARE(h.state->saves.load(),0);}
void rejectsApprovalAndDuplicateQuery(){Harness h;auto r=h.saveRequest();auto body=json(transport::HttpResponse{200,{},r.body});body.insert("approved",true);r.body=QJsonDocument(body).toJson();QCOMPARE(wait(h.api.saveDraft(r)).status,400);r=h.request();r.query+="&projectId=project-1";QCOMPARE(wait(h.api.draft(r)).status,400);QCOMPARE(h.state->factories.load(),0);}
void crossPointRequiresOneBindingAcrossEverySource(){
 Harness h;auto r=rule();r.kind=alarm::AlarmConditionKind::CrossPoint;r.severity="warning";
 r.inputs={{"leaf-a",r.pointId,r.bindingId,r.channelId},{"leaf-b","point-2","binding-2",r.channelId}};
 h.state->rules={{r,true,1}};h.state->authorization.bindings={binding("rule.edit",identity::ScopeType::Point,"point-1"),binding("rule.edit",identity::ScopeType::Point,"point-2")};
 const auto hidden=wait(h.api.draft(h.request()));QCOMPARE(hidden.status,200);QVERIFY(json(hidden)["rules"].toArray().isEmpty());
 QCOMPARE(wait(h.api.saveDraft(h.saveRequest(r))).status,403);QCOMPARE(h.state->saves.load(),0);
 h.state->authorization.bindings={binding("rule.edit")};const auto visible=wait(h.api.draft(h.request()));QCOMPARE(visible.status,200);QCOMPARE(json(visible)["rules"].toArray().size(),1);
}
void inhibitionRequiresOneBindingAcrossBothPoints(){
    Harness h;auto target=rule();target.severity="warning";target.inhibition=alarm::AlarmInhibition{"condition","point-2","binding-2","channel-1"};
    h.state->rules={{target,true,1}};
    h.state->authorization.bindings={binding("rule.edit",identity::ScopeType::Point,"point-1"),binding("rule.edit",identity::ScopeType::Point,"point-2")};
    auto response=wait(h.api.draft(h.request()));QCOMPARE(response.status,200);QVERIFY(json(response)["rules"].toArray().isEmpty());
    QCOMPARE(wait(h.api.saveDraft(h.saveRequest(target))).status,403);QCOMPARE(h.state->saves.load(),0);
    h.state->authorization.bindings={binding("rule.edit")};
    response=wait(h.api.draft(h.request()));QCOMPARE(response.status,200);QCOMPARE(json(response)["rules"].toArray().size(),1);
}
void historicalGateReferenceRequiresBothScopesIncludingExport(){
    Harness h;h.retained();for(auto &event:h.state->events){event.rule.severity="warning";event.rule.inhibition=alarm::AlarmInhibition{"condition","point-2","binding-2","channel-1"};}
    auto first=binding("alarm.read",identity::ScopeType::Point,"point-1"),second=binding("alarm.read",identity::ScopeType::Point,"point-2");
    first.permissions.insert("alarm.export");second.permissions.insert("alarm.export");h.state->authorization.bindings={first,second};
    QCOMPARE(wait(h.api.history(h.historyRequest())).status,403);
    auto request=h.historyRequest();request.path="/api/v1/alarms/history-export";QCOMPARE(wait(h.api.historyExport(request)).status,403);
    auto project=binding("alarm.read");project.permissions.insert("alarm.export");h.state->authorization.bindings={project};
    QCOMPARE(wait(h.api.history(h.historyRequest())).status,200);QCOMPARE(wait(h.api.historyExport(request)).status,200);
}
void configuredInhibitionWithoutRuntimeEvidenceIsUnknown(){
    Harness h;auto target=rule("revision-live");target.severity="warning";target.inhibition=alarm::AlarmInhibition{"condition","point-2","binding-2","channel-1"};
    alarm::AlarmStateMachine machine(target);alarm::AlarmInput i;i.identity={target.projectId,target.nodeId,"instance",target.configRevision,"stream"};i.inputId="boundary";
    i.point.pointId=target.pointId;i.point.bindingId=target.bindingId;i.point.channelId=target.channelId;i.point.sourceGeneration=1;i.point.value=true;i.point.receivedTime={100,0};i.point.quality.validity=realtime::Validity::Good;i.point.quality.freshness=realtime::Freshness::Fresh;
    QVERIFY(machine.commit(machine.prepareBoundary(i)));h.state->states={{target,machine.state(),machine.checkpoint()}};
    const auto response=wait(h.api.states(h.request("states")));QCOMPARE(response.status,200);
    QCOMPARE(json(response)["states"].toArray().first().toObject()["inhibitionStatus"].toString(),QString("unknown"));
    h.state->authorization.bindings={binding("alarm.read",identity::ScopeType::Point,"point-1"),binding("alarm.read",identity::ScopeType::Point,"point-2")};
    const auto hidden=wait(h.api.states(h.request("states")));QCOMPARE(hidden.status,200);QVERIFY(json(hidden)["states"].toArray().isEmpty());
}
void doesNotUnionActionAndPointScope(){Harness h;h.state->rules={{rule(),true,1},{rule(QStringLiteral("revision-draft"),QStringLiteral("point-2"),QStringLiteral("rule-2")),true,1}};h.state->authorization.bindings={binding(QStringLiteral("rule.edit"),identity::ScopeType::Point,QStringLiteral("point-1")),binding(QStringLiteral("alarm.read"),identity::ScopeType::Point,QStringLiteral("point-2"))};auto r=wait(h.api.draft(h.request()));QCOMPARE(r.status,200);QCOMPARE(json(r).value("rules").toArray().size(),1);QVERIFY(!r.body.contains("point-2"));QCOMPARE(wait(h.api.saveDraft(h.saveRequest(rule(QStringLiteral("revision-draft"),QStringLiteral("point-2"))))).status,403);QCOMPARE(h.state->saves.load(),0);}
void savesOnlyDraftWithCasAndWorkerLifetime(){Harness h;auto r=wait(h.api.saveDraft(h.saveRequest()));QCOMPARE(r.status,200);QCOMPARE(json(r).value("revisionRowVersion").toString(),QStringLiteral("5"));QCOMPARE(h.state->project.activeRevisionId,QStringLiteral("revision-live"));QCOMPARE(wait(h.api.saveDraft(h.saveRequest())).status,409);QVERIFY(!h.state->wrongThread.load());}
void reauthorizesBeforeWrite(){Harness h;h.state->revokeOnRevision=true;QCOMPARE(wait(h.api.saveDraft(h.saveRequest())).status,403);QCOMPARE(h.state->saves.load(),0);}
void reauthorizesBeforeReadResponse(){Harness h;h.state->rules={{rule(),true,1}};h.state->revokeDuringRead=true;QCOMPARE(wait(h.api.draft(h.request())).status,403);}
void reauthorizesAfterBaselineRecheck(){Harness h;h.state->rules={{rule(),true,1}};h.state->revokeDuringBaseline=true;QCOMPARE(wait(h.api.draft(h.request())).status,403);}
void runtimeSqlStateNeverClaimsCurrentWithoutAvailability(){Harness h;h.activate();const auto r=wait(h.api.states(h.request(QStringLiteral("states"))));QCOMPARE(r.status,200);const auto state=json(r).value("states").toArray().first().toObject().value("state").toObject();QVERIFY(state.value("active").toBool());QVERIFY(!state.value("acknowledged").toBool());QVERIFY(!state.value("synchronized").toBool());QVERIFY(state.value("indeterminate").toBool());QVERIFY(!r.body.contains("checkpoint"));}

void channelEvidenceUsesOnlyAuthorizedRuleScopeAndRechecksRevocation(){
    Harness h;h.activate();std::atomic_int reads{0};
    app::AlarmHttpApi api(h.auth,h.policy,[state=h.state]{return std::make_unique<Backend>(state);},{},{},{},{},
        [&](const alarm::AlarmRule &selected){++reads;Q_ASSERT(selected.channelId=="channel-1");return app::ForwardChannelStateMonitor::unknown();});
    auto response=wait(api.states(h.request("states")));QCOMPARE(response.status,200);
    const auto record=json(response)["states"].toArray().first().toObject();
    QCOMPARE(record["channelState"].toObject()["status"],QJsonValue("unknown"));QCOMPARE(reads.load(),1);
    h.state->authorization.bindings={binding("alarm.read",identity::ScopeType::Point,"other-point")};
    response=wait(api.states(h.request("states")));QCOMPARE(response.status,200);QVERIFY(json(response)["states"].toArray().isEmpty());QCOMPARE(reads.load(),1);
    h.state->authorization.bindings={binding("alarm.read")};h.state->revokeDuringRead=true;
    QCOMPARE(wait(api.states(h.request("states"))).status,403);QCOMPARE(reads.load(),1);
}
void channelConnectionRuleRetainsEvidenceUnderCurrentPointAuthorization(){
    Harness h;auto selected=rule("revision-live");selected.kind=alarm::AlarmConditionKind::ChannelConnectionLost;selected.severity="warning";selected.activationDelayMillis=1000;
    alarm::AlarmStateMachine machine(selected);
    const auto make=[&](bool connected,quint64 sequence,qint64 seconds){
        alarm::AlarmConnectionEvidence e{"runtime",7,connected,{seconds,0},connected?integration::forward_::ForwardSessionCloseReason::None:integration::forward_::ForwardSessionCloseReason::TransportDisconnected};
        e.channel=QJsonObject{{"projectId",selected.projectId},{"nodeId",selected.nodeId},{"configRevision",selected.configRevision},{"instanceId","forward"},
            {"sessionEpoch","7"},{"sequence",QString::number(sequence)},{"requestId","50eb1fd8-1334-442f-a228-897852c0898d"},
            {"sampledTime",QJsonObject{{"seconds","90"},{"nanos",123456789}}},
            {"channel",QJsonObject{{"channelId",selected.channelId},{"generation","1"},{"state",connected?"running":"disconnected"}}}};
        return e;
    };
    QVERIFY(machine.commit(machine.prepareConnection(make(true,1,100),{100,0})));
    QVERIFY(machine.commit(machine.prepareConnection(make(false,2,101),{101,0})));
    QVERIFY(machine.commit(machine.prepareElapsed(machine.state().rowVersion,1000,{102,0})));
    h.state->rules={{selected,true,1}};h.state->states={{selected,machine.state(),machine.checkpoint()}};
    auto response=wait(h.api.states(h.request("states")));QCOMPARE(response.status,200);
    const auto entry=json(response)["states"].toArray().first().toObject();
    QCOMPARE(entry["rule"].toObject()["schemaVersion"],QJsonValue(9));QVERIFY(entry["state"].toObject()["active"].toBool());
    QVERIFY(entry["state"].toObject()["lastPoint"].isNull());QCOMPARE(entry["state"].toObject()["connection"].toObject()["schemaVersion"],QJsonValue(2));
    h.state->authorization.bindings={binding("alarm.read",identity::ScopeType::Point,"other-point")};
    response=wait(h.api.states(h.request("states")));QCOMPARE(response.status,200);QVERIFY(json(response)["states"].toArray().isEmpty());
    h.state->authorization.bindings={binding("alarm.read")};h.state->revokeDuringRead=true;QCOMPARE(wait(h.api.states(h.request("states"))).status,403);
}
void nodeConnectionEvidenceUsesCurrentRuleAuthorization(){
    Harness h;h.activate();std::atomic_int reads{0};
    app::AlarmHttpApi api(h.auth,h.policy,[state=h.state]{return std::make_unique<Backend>(state);},{},{},
        [&](const alarm::AlarmRule &selected){++reads;Q_ASSERT(selected.nodeId=="node-1");return app::ForwardNodeConnectionObservation{app::ForwardNodeConnectionObservation::Status::Disconnected,7,QDateTime::fromMSecsSinceEpoch(100123,Qt::UTC),integration::forward_::ForwardSessionCloseReason::CenterProcessingFailed};});
    const auto response=wait(api.states(h.request("states")));QCOMPARE(response.status,200);
    const auto record=json(response)["states"].toArray().first().toObject();
    QCOMPARE(record["nodeConnection"].toObject()["status"].toString(),QString("disconnected"));
    QCOMPARE(record["nodeConnection"].toObject()["disconnectReason"].toString(),QString("center_processing_failed"));
    QVERIFY(!record["state"].toObject()["synchronized"].toBool());QCOMPARE(reads.load(),1);
    h.state->authorization.bindings={binding("alarm.read",identity::ScopeType::Point,"other-point")};
    const auto filtered=wait(api.states(h.request("states")));QCOMPARE(filtered.status,200);QVERIFY(json(filtered)["states"].toArray().isEmpty());QCOMPARE(reads.load(),1);
    h.state->authorization.bindings={binding("alarm.read")};h.state->revokeDuringRead=true;
    QCOMPARE(wait(api.states(h.request("states"))).status,403);QCOMPARE(reads.load(),1);
}
void eventPagingPreservesOccurrenceAndStableOrdinal(){Harness h;h.activate();auto r=h.request(QStringLiteral("events"));r.query+="&ruleId=rule-1&afterOrdinal=0&limit=1";const auto first=wait(h.api.events(r));QCOMPARE(first.status,200);const auto body=json(first);QCOMPARE(body.value("events").toArray().size(),1);QCOMPARE(body.value("nextAfterOrdinal").toString(),QStringLiteral("1"));QVERIFY(first.body.contains(h.state->states.first().state.occurrenceId.toUtf8()));r.query="projectId=project-1&ruleId=rule-1&afterOrdinal=1&limit=1";QVERIFY(json(wait(h.api.events(r))).value("events").toArray().isEmpty());}
void acknowledgementUsesServerActorWithoutChangingActive(){Harness h;h.activate();const auto r=wait(h.api.acknowledge(h.ackRequest()));QCOMPARE(r.status,200);QCOMPARE(h.state->acks.load(),1);const auto state=json(r).value("record").toObject().value("state").toObject();QVERIFY(state.value("active").toBool());QVERIFY(state.value("acknowledged").toBool());QCOMPARE(state.value("acknowledgedBy").toString(),QStringLiteral("user-1"));auto request=h.ackRequest();auto body=QJsonDocument::fromJson(request.body).object();body.insert("operatorId","attacker");request.body=QJsonDocument(body).toJson();QCOMPARE(wait(h.api.acknowledge(request)).status,400);}
void ruleMaintenanceVersionScopeAndAuthorization(){
    Harness h;h.activate();auto request=h.ackRequest();request.path="/api/v2/alarms/shelve";
    auto body=QJsonDocument::fromJson(request.body).object();body["schemaVersion"]=2;body["scope"]="rule";body["occurrenceId"]=body["ruleId"];body["durationSeconds"]=0;body["reason"]="解除检修";request.body=QJsonDocument(body).toJson();
    QCOMPARE(wait(h.api.maintenance(request)).status,403);
    h.state->authorization.bindings={binding(QStringLiteral("alarm.shelve"),identity::ScopeType::Point,QStringLiteral("point-2")),binding(QStringLiteral("alarm.read"))};
    QCOMPARE(wait(h.api.maintenance(request)).status,403);
    h.state->authorization.bindings={binding(QStringLiteral("alarm.shelve"))};
    QCOMPARE(wait(h.api.shelve(request)).status,400);
    const auto response=wait(h.api.maintenance(request));QCOMPARE(response.status,200);
    const auto state=json(response)["record"].toObject()["state"].toObject();QCOMPARE(state["shelving"].toObject()["scope"].toString(),QStringLiteral("rule"));QVERIFY(!state["acknowledged"].toBool());
    body["occurrenceId"]="other";request.body=QJsonDocument(body).toJson();QCOMPARE(wait(h.api.maintenance(request)).status,400);
    request.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.maintenance(request)).status,403);
}
void shelvingRequiresOwnPermissionAndValidBoundedReason(){
    Harness h;h.activate();auto request=h.ackRequest();request.path="/api/v1/alarms/shelve";
    auto body=QJsonDocument::fromJson(request.body).object();body["durationSeconds"]=0;body["reason"]=QStringLiteral("提前解除");request.body=QJsonDocument(body).toJson();
    QCOMPARE(wait(h.api.shelve(request)).status,403);
    h.state->authorization.bindings={binding(QStringLiteral("alarm.shelve"),identity::ScopeType::Point,QStringLiteral("point-2")),binding(QStringLiteral("alarm.read"))};
    QCOMPARE(wait(h.api.shelve(request)).status,403);
    h.state->authorization.bindings={binding(QStringLiteral("alarm.shelve"))};
    body["durationSeconds"]=900;request.body=QJsonDocument(body).toJson();
    QCOMPARE(wait(h.api.shelve(request)).status,409); // No trusted live availability.
    body["durationSeconds"]=0;request.body=QJsonDocument(body).toJson();
    const auto response=wait(h.api.shelve(request));QCOMPARE(response.status,200);
    const auto state=json(response)["record"].toObject()["state"].toObject();QVERIFY(!state["acknowledged"].toBool());QVERIFY(!state["shelvingActive"].toBool());
    QCOMPARE(state["shelving"].toObject()["operatorId"].toString(),QStringLiteral("user-1"));
    body["durationSeconds"]=86401;request.body=QJsonDocument(body).toJson();QCOMPARE(wait(h.api.shelve(request)).status,400);
    body["durationSeconds"]=0;body["reason"]="";request.body=QJsonDocument(body).toJson();QCOMPARE(wait(h.api.shelve(request)).status,400);
    request=h.ackRequest();request.headers.remove("x-csrf-token");QCOMPARE(wait(h.api.shelve(request)).status,403);
}
void acknowledgementRequiresSamePointPermission(){Harness h;h.activate();h.state->authorization.bindings={binding(QStringLiteral("alarm.ack"),identity::ScopeType::Point,QStringLiteral("point-2")),binding(QStringLiteral("alarm.read"),identity::ScopeType::Point,QStringLiteral("point-1"))};QCOMPARE(wait(h.api.acknowledge(h.ackRequest())).status,403);QCOMPARE(h.state->acks.load(),0);}
void unknownWriteDoesNotLeakStorageDiagnostics(){Harness h;h.state->unknown=true;const auto r=wait(h.api.saveDraft(h.saveRequest()));QCOMPARE(r.status,503);QVERIFY(r.body.contains("ALARM_WRITE_RESULT_UNKNOWN"));QVERIFY(!r.body.contains("secret SQL path"));}
void recoveryRejectsMissingPointUnknownDuplicateAndMalformedCursor(){Harness h;
    const QStringList queries={QStringLiteral("projectId=project-1"),QStringLiteral("projectId=project-1&pointId=point-1&pointId=point-1"),QStringLiteral("projectId=project-1&pointId=point-1&ruleId=rule-1"),QStringLiteral("projectId=project-1&pointId=point-1&revisionId=revision-live"),QStringLiteral("projectId=project-1&pointId=point-1&afterOrdinal=01"),QStringLiteral("projectId=project-1&pointId=point-1&afterOrdinal=18446744073709551616"),QStringLiteral("projectId=project-1&pointId=point-1&afterOrdinal=-1"),QStringLiteral("projectId=project-1&pointId=point-1&limit=0"),QStringLiteral("projectId=project-1&pointId=point-1&limit=101")};
    for(const auto&query:queries){auto r=h.recoveryRequest();r.query=query;QCOMPARE(wait(h.api.recovery(r)).status,400);}QCOMPARE(h.state->factories.load(),0);
}
void recoveryRequiresSessionAndSameBindingPointBeforeStorage(){Harness h;auto r=h.recoveryRequest();r.headers.remove("cookie");QCOMPARE(wait(h.api.recovery(r)).status,401);h.state->authorization.bindings={binding(QStringLiteral("alarm.read"),identity::ScopeType::Point,QStringLiteral("point-2")),binding(QStringLiteral("rule.edit"),identity::ScopeType::Point,QStringLiteral("point-1"))};QCOMPARE(wait(h.api.recovery(h.recoveryRequest())).status,403);QCOMPARE(h.state->factories.load(),0);QCOMPARE(h.state->recoveryReads.load(),0);}
void recoveryQueriesOriginalRevisionAndPreservesRawEvidence(){Harness h;h.recover();h.state->project.status=project::ProjectStatus::PendingActivation;h.state->project.activeRevisionId.clear();
    const auto first=wait(h.api.recovery(h.recoveryRequest(QStringLiteral("&limit=1"))));QCOMPARE(first.status,200);const auto body=json(first);QCOMPARE(body.value("pointId").toString(),QStringLiteral("point-1"));QVERIFY(body.value("complete").isBool());QVERIFY(!body.value("complete").toBool());QVERIFY(!body.contains("configRevision"));QCOMPARE(body.value("records").toArray().size(),1);QCOMPARE(body.value("nextAfterOrdinal").toString(),QStringLiteral("1"));
    const auto record=body.value("records").toArray().first().toObject().value("record").toObject();QCOMPARE(record.value("configRevision").toString(),QStringLiteral("revision-original"));QCOMPARE(record.value("gapCode").toString(),QStringLiteral("InitialBaselineMissing"));const auto input=record.value("event").toObject();QCOMPARE(input.value("value").toObject().value("kind").toString(),QStringLiteral("singlePoint"));QCOMPARE(input.value("quality").toObject().value("raw").toObject().value("bits").toString(),QStringLiteral("18446744073709551615"));QCOMPARE(input.value("sourceTime").toObject().value("trust").toString(),QStringLiteral("untrusted"));QCOMPARE(input.value("receivedTime").toObject().value("seconds").toString(),QStringLiteral("101"));QCOMPARE(record.value("processedTime").toObject().value("seconds").toString(),QStringLiteral("200"));QVERIFY(!first.body.contains("checkpoint"));QVERIFY(!first.body.contains("acknowledged"));
    const auto next=json(wait(h.api.recovery(h.recoveryRequest(QStringLiteral("&afterOrdinal=1&limit=1")))));QCOMPARE(next.value("records").toArray().first().toObject().value("record").toObject().value("transition").toString(),QStringLiteral("activated"));QCOMPARE(next.value("nextAfterOrdinal").toString(),QStringLiteral("2"));QVERIFY(!h.state->wrongThread.load());
}
void recoveryReauthorizesAfterRepositoryRead(){Harness h;h.recover();h.state->revokeDuringRead=true;const auto r=wait(h.api.recovery(h.recoveryRequest()));QCOMPARE(r.status,403);QCOMPARE(h.state->recoveryReads.load(),1);QVERIFY(!r.body.contains(h.state->recoveryRows.first().record.recordId.toUtf8()));}
void recoveryReauthorizesAfterEnabledProjectRecheck(){Harness h;h.recover();h.state->revokeDuringBaseline=true;QCOMPARE(wait(h.api.recovery(h.recoveryRequest())).status,403);QCOMPARE(h.state->recoveryReads.load(),1);}
void recoveryRejectsProjectDisabledDuringRead(){Harness h;h.recover();h.state->disableDuringRecovery=true;const auto r=wait(h.api.recovery(h.recoveryRequest()));QCOMPARE(r.status,404);QVERIFY(!r.body.contains("revision-original"));}
void recoveryRejectsCorruptRowsAndNonIncreasingOrdinals(){Harness h;h.recover();h.state->recoveryRows.first().record.complete=true;QCOMPARE(wait(h.api.recovery(h.recoveryRequest())).status,503);h.state->recoveryRows.clear();h.recover();h.state->recoveryRows[1].ordinal=1;QCOMPARE(wait(h.api.recovery(h.recoveryRequest())).status,503);}
void anchorsRejectMissingPointUnknownDuplicateAndMalformedCursor(){Harness h;
    const QStringList queries={QStringLiteral("projectId=project-1"),QStringLiteral("projectId=project-1&pointId=point-1&pointId=point-1"),QStringLiteral("projectId=project-1&pointId=point-1&ruleId=rule-1"),QStringLiteral("projectId=project-1&pointId=point-1&revisionId=revision-live"),QStringLiteral("projectId=project-1&pointId=point-1&afterOrdinal=01"),QStringLiteral("projectId=project-1&pointId=point-1&afterOrdinal=18446744073709551616"),QStringLiteral("projectId=project-1&pointId=point-1&limit=0"),QStringLiteral("projectId=project-1&pointId=point-1&limit=101")};
    for(const auto&query:queries){auto r=h.anchorRequest();r.query=query;QCOMPARE(wait(h.api.anchors(r)).status,400);}QCOMPARE(h.state->factories.load(),0);
}
void anchorsRequireSessionAndSameBindingPointBeforeStorage(){Harness h;auto r=h.anchorRequest();r.headers.remove("cookie");QCOMPARE(wait(h.api.anchors(r)).status,401);h.state->authorization.bindings={binding(QStringLiteral("alarm.read"),identity::ScopeType::Point,QStringLiteral("point-2")),binding(QStringLiteral("rule.edit"),identity::ScopeType::Point,QStringLiteral("point-1"))};QCOMPARE(wait(h.api.anchors(h.anchorRequest())).status,403);QCOMPARE(h.state->factories.load(),0);QCOMPARE(h.state->anchorReads.load(),0);}
void anchorsPreserveOriginalRevisionSnapshotPointAndIndependentProgress(){Harness h;h.anchor();h.state->project.status=project::ProjectStatus::PendingActivation;h.state->project.activeRevisionId.clear();
    const auto first=wait(h.api.anchors(h.anchorRequest(QStringLiteral("&limit=1"))));QCOMPARE(first.status,200);const auto body=json(first);QVERIFY(!body.value("complete").toBool());QVERIFY(!body.contains("configRevision"));QCOMPARE(body.value("anchors").toArray().size(),1);QCOMPARE(body.value("nextAfterOrdinal").toString(),QStringLiteral("1"));
    const auto item=body.value("anchors").toArray().first().toObject();const auto header=item.value("anchor").toObject();QCOMPARE(header.value("configRevision").toString(),QStringLiteral("revision-original"));QCOMPARE(header.value("coverage").toString(),QStringLiteral("soeOnly"));QCOMPARE(header.value("snapshotId").toString(),QStringLiteral("snapshot-1"));QCOMPARE(item.value("receivedNextSequence").toString(),QStringLiteral("4"));QCOMPARE(item.value("consumerNextSequence").toString(),QStringLiteral("2"));QCOMPARE(item.value("inputStatus").toString(),QStringLiteral("covered"));const auto point=item.value("point").toObject();QCOMPARE(point.value("value").toObject().value("kind").toString(),QStringLiteral("singlePoint"));QCOMPARE(point.value("quality").toObject().value("raw").toObject().value("bits").toString(),QStringLiteral("18446744073709551615"));QCOMPARE(point.value("sourceTime").toObject().value("trust").toString(),QStringLiteral("untrusted"));QCOMPARE(point.value("receivedTime").toObject().value("seconds").toString(),QStringLiteral("101"));QCOMPARE(item.value("ruleFingerprints").toArray().size(),1);QVERIFY(!first.body.contains("checkpoint"));QVERIFY(!first.body.contains("acknowledged"));QVERIFY(!first.body.contains("points"));
    const auto next=json(wait(h.api.anchors(h.anchorRequest(QStringLiteral("&afterOrdinal=1&limit=1")))));QCOMPARE(next.value("anchors").toArray().first().toObject().value("inputStatus").toString(),QStringLiteral("pending"));QCOMPARE(next.value("nextAfterOrdinal").toString(),QStringLiteral("2"));QVERIFY(!h.state->wrongThread.load());
}
void anchorsReauthorizeAfterQueryAndLatestProjectRead(){for(bool baseline:{false,true}){Harness h;h.anchor();h.state->revokeDuringRead=!baseline;h.state->revokeDuringBaseline=baseline;const auto r=wait(h.api.anchors(h.anchorRequest()));QCOMPARE(r.status,403);QCOMPARE(h.state->anchorReads.load(),1);QVERIFY(!r.body.contains("snapshot-1"));}}
void anchorsRejectDisabledProjectAndUnavailableAdapter(){Harness h;h.anchor();h.state->disableDuringRecovery=true;QCOMPARE(wait(h.api.anchors(h.anchorRequest())).status,404);h.state->disableDuringRecovery=false;h.state->project.status=project::ProjectStatus::Active;h.state->anchorsUnavailable=true;const auto r=wait(h.api.anchors(h.anchorRequest()));QCOMPARE(r.status,503);QVERIFY(!r.body.contains("snapshot-1"));}
void anchorsRejectCorruptPointRulesAndNonIncreasingOrdinals(){Harness h;h.anchor();h.state->anchorRows[0].pointRules[0].pointId=QStringLiteral("point-2");QCOMPARE(wait(h.api.anchors(h.anchorRequest())).status,503);h.state->anchorRows.clear();h.anchor();h.state->anchorRows[1].ordinal=1;QCOMPARE(wait(h.api.anchors(h.anchorRequest())).status,503);h.state->anchorRows.clear();h.anchor();h.state->anchorRows[1].anchor.anchorId=QStringLiteral("anchor-1");QCOMPARE(wait(h.api.anchors(h.anchorRequest())).status,503);}
void anchorReplayRejectsMissingDuplicateUnknownAndNonIncreasingOrdinals(){Harness h;const QStringList queries={QStringLiteral("projectId=project-1&pointId=point-1"),QStringLiteral("projectId=project-1&startOrdinal=1&endOrdinal=2"),QStringLiteral("projectId=project-1&pointId=point-1&startOrdinal=1&endOrdinal=2&pointId=point-1"),QStringLiteral("projectId=project-1&pointId=point-1&startOrdinal=1&endOrdinal=2&limit=100"),QStringLiteral("projectId=project-1&pointId=point-1&startOrdinal=0&endOrdinal=2"),QStringLiteral("projectId=project-1&pointId=point-1&startOrdinal=01&endOrdinal=2"),QStringLiteral("projectId=project-1&pointId=point-1&startOrdinal=2&endOrdinal=2"),QStringLiteral("projectId=project-1&pointId=point-1&startOrdinal=3&endOrdinal=2"),QStringLiteral("projectId=project-1&pointId=point-1&startOrdinal=1&endOrdinal=18446744073709551616")};for(const auto&query:queries){auto r=h.replayRequest();r.query=query;QCOMPARE(wait(h.api.anchorReplay(r)).status,400);}auto r=h.replayRequest();r.body="{}";QCOMPARE(wait(h.api.anchorReplay(r)).status,400);r=h.replayRequest();r.method="POST";QCOMPARE(wait(h.api.anchorReplay(r)).status,400);QCOMPARE(h.state->factories.load(),0);}
void anchorReplayRequiresCurrentSessionAndSameBindingPointBeforeStorage(){Harness h;auto r=h.replayRequest();r.headers.remove("cookie");QCOMPARE(wait(h.api.anchorReplay(r)).status,401);h.state->authorization.bindings={binding(QStringLiteral("alarm.read"),identity::ScopeType::Point,QStringLiteral("point-2")),binding(QStringLiteral("rule.edit"),identity::ScopeType::Point,QStringLiteral("point-1"))};QCOMPARE(wait(h.api.anchorReplay(h.replayRequest())).status,403);QCOMPARE(h.state->factories.load(),0);QCOMPARE(h.state->replayReads.load(),0);}
void anchorReplayReturnsOriginalRuleTypedCandidateAndStableIsolatedConversions(){Harness h;h.replay();h.state->project.status=project::ProjectStatus::PendingActivation;h.state->project.activeRevisionId.clear();const auto first=wait(h.api.anchorReplay(h.replayRequest()));QCOMPARE(first.status,200);const auto body=json(first);QCOMPARE(body.value("configRevision").toString(),QStringLiteral("revision-original"));QCOMPARE(body.value("coverage").toString(),QStringLiteral("soeOnly"));QVERIFY(!body.value("complete").toBool());QVERIFY(!body.value("installable").toBool());QCOMPARE(body.value("start").toObject().value("ordinal").toString(),QStringLiteral("1"));QCOMPARE(body.value("end").toObject().value("ordinal").toString(),QStringLiteral("2"));QCOMPARE(body.value("pointInputCount").toInt(),2);QCOMPARE(body.value("rules").toArray().first().toObject().value("rule").toObject().value("pointId").toString(),QStringLiteral("point-1"));const auto candidate=body.value("pointComparison").toObject().value("candidate").toObject();QCOMPARE(candidate.value("quality").toObject().value("raw").toObject().value("bits").toString(),QStringLiteral("18446744073709551615"));QCOMPARE(candidate.value("sourceTime").toObject().value("trust").toString(),QStringLiteral("untrusted"));QCOMPARE(candidate.value("receivedTime").toObject().value("seconds").toString(),QStringLiteral("105"));const auto conversions=body.value("transitions").toArray();QCOMPARE(conversions.size(),2);QCOMPARE(conversions.first().toObject().value("occurrenceOrigin").toString(),QStringLiteral("snapshot"));QCOMPARE(conversions.last().toObject().value("occurrenceOrigin").toString(),QStringLiteral("event"));const auto second=json(wait(h.api.anchorReplay(h.replayRequest())));QCOMPARE(second.value("transitions"),body.value("transitions"));QCOMPARE(h.state->saves.load(),0);QCOMPARE(h.state->acks.load(),0);QCOMPARE(h.state->recoveryReads.load(),0);QVERIFY(!first.body.contains("acknowledged"));QVERIFY(!h.state->wrongThread.load());}
void anchorReplayReauthorizesAfterQueryAndProjectRecheck(){for(bool baseline:{false,true}){Harness h;h.replay();h.state->revokeDuringRead=!baseline;h.state->revokeDuringBaseline=baseline;const auto r=wait(h.api.anchorReplay(h.replayRequest()));QCOMPARE(r.status,403);QCOMPARE(h.state->replayReads.load(),1);QVERIFY(!r.body.contains("snapshot-1"));}Harness h;h.replay();h.state->disableDuringRecovery=true;QCOMPARE(wait(h.api.anchorReplay(h.replayRequest())).status,404);}
void anchorReplaySeparatesMissingContextAndCapacityWithoutLeakingDiagnostics(){Harness h;QCOMPARE(wait(h.api.anchorReplay(h.replayRequest())).status,404);h.state->replayError=persistence::DbError{persistence::DbErrorCode::Conflict,QStringLiteral("private SQL path"),{},false};auto r=wait(h.api.anchorReplay(h.replayRequest()));QCOMPARE(r.status,409);QVERIFY(!r.body.contains("private SQL path"));h.state->replayError=persistence::DbError{persistence::DbErrorCode::CapacityExceeded,{},{},false};QCOMPARE(wait(h.api.anchorReplay(h.replayRequest())).status,413);}
void anchorReplayRejectsCorruptReportsAndMismatchedRequestedBoundary(){Harness h;h.replay();h.state->replayReport->end.point.pointId="point-2";QCOMPARE(wait(h.api.anchorReplay(h.replayRequest())).status,503);h.state->anchorRows.clear();h.replay();auto r=h.replayRequest();r.query="projectId=project-1&pointId=point-1&startOrdinal=1&endOrdinal=3";QCOMPARE(wait(h.api.anchorReplay(r)).status,503);h.state->replayReport->transitions.first().recordId="forged";QCOMPARE(wait(h.api.anchorReplay(h.replayRequest())).status,503);}
void checkpointReplayKeepsStrictQueryAndReadOnlyGet(){Harness h;for(const auto &suffix:{QStringLiteral("&reportVersion=2"),QStringLiteral("&pointId=point-1"),QStringLiteral("&limit=100")}){auto r=h.checkpointRequest();r.query+=suffix;QCOMPARE(wait(h.api.checkpointReplay(r)).status,400);}auto r=h.checkpointRequest();r.query="projectId=project-1&pointId=point-1&startOrdinal=2&endOrdinal=1";QCOMPARE(wait(h.api.checkpointReplay(r)).status,400);r=h.checkpointRequest();r.body="{}";QCOMPARE(wait(h.api.checkpointReplay(r)).status,400);r=h.checkpointRequest();r.method="POST";QCOMPARE(wait(h.api.checkpointReplay(r)).status,400);QCOMPARE(h.state->factories.load(),0);}
void checkpointReplayRequiresSameBindingPointBeforeStorage(){Harness h;auto r=h.checkpointRequest();r.headers.remove("cookie");QCOMPARE(wait(h.api.checkpointReplay(r)).status,401);h.state->authorization.bindings={binding(QStringLiteral("alarm.read"),identity::ScopeType::Point,QStringLiteral("point-2")),binding(QStringLiteral("alarm.ack"),identity::ScopeType::Point,QStringLiteral("point-1"))};QCOMPARE(wait(h.api.checkpointReplay(h.checkpointRequest())).status,403);QCOMPARE(h.state->factories.load(),0);QCOMPARE(h.state->checkpointReads.load(),0);}
void checkpointReplayPreservesFrozenConfirmationAndActualOccurrenceWithoutV1Changes(){Harness h;h.checkpoints();h.state->project.status=project::ProjectStatus::PendingActivation;h.state->project.activeRevisionId.clear();const auto r=wait(h.api.checkpointReplay(h.checkpointRequest()));QCOMPARE(r.status,200);const auto body=json(r);QCOMPARE(body.value("schemaVersion").toInt(),2);QVERIFY(!body.value("complete").toBool());QVERIFY(!body.value("installable").toBool());const auto result=body.value("rules").toArray().first().toObject();const auto checkpoint=result.value("startCheckpoint").toObject();QCOMPARE(checkpoint.value("provenance").toString(),QStringLiteral("postBoundary"));const auto originalState=checkpoint.value("state").toObject();QVERIFY(originalState.value("active").toBool());QVERIFY(originalState.value("acknowledged").toBool());QCOMPARE(originalState.value("acknowledgedBy").toString(),QStringLiteral("user-original"));QCOMPARE(originalState.value("acknowledgementId").toString(),QStringLiteral("ack-original"));const auto conversion=body.value("transitions").toArray().first().toObject();QCOMPARE(conversion.value("occurrenceOrigin").toString(),QStringLiteral("checkpoint"));QCOMPARE(conversion.value("occurrenceId"),originalState.value("occurrenceId"));QVERIFY(!r.body.contains("checkpointBytes"));const auto v1=json(wait(h.api.anchorReplay(h.replayRequest())));QCOMPARE(v1.value("schemaVersion").toInt(),1);QVERIFY(!v1.value("rules").toArray().first().toObject().contains("startCheckpoint"));QCOMPARE(h.state->saves.load(),0);QCOMPARE(h.state->acks.load(),0);}
void checkpointReplayRechecksLatestAuthorizationAndEnabledProject(){for(bool baseline:{false,true}){Harness h;h.checkpoints();h.state->revokeDuringRead=!baseline;h.state->revokeDuringBaseline=baseline;const auto r=wait(h.api.checkpointReplay(h.checkpointRequest()));QCOMPARE(r.status,403);QCOMPARE(h.state->checkpointReads.load(),1);QVERIFY(!r.body.contains("ack-original"));}Harness h;h.checkpoints();h.state->disableDuringRecovery=true;QCOMPARE(wait(h.api.checkpointReplay(h.checkpointRequest())).status,404);}
void checkpointReplayMissingLegacyStateReturnsExplicitGapWithoutLiveSubstitution(){Harness h;h.checkpoints(true);const auto r=wait(h.api.checkpointReplay(h.checkpointRequest()));QCOMPARE(r.status,200);const auto result=json(r).value("rules").toArray().first().toObject();QVERIFY(result.value("startCheckpoint").isNull());QVERIFY(result.value("endCheckpoint").isNull());QVERIFY(result.value("candidateState").isNull());QVERIFY(r.body.contains("StateCheckpointMissing"));QVERIFY(json(r).value("transitions").toArray().isEmpty());QCOMPARE(h.state->saves.load(),0);QCOMPARE(h.state->acks.load(),0);}
void checkpointReplayRejectsCorruptStateAndSeparatesMissingConflictCapacity(){Harness h;QCOMPARE(wait(h.api.checkpointReplay(h.checkpointRequest())).status,404);h.state->replayError=persistence::DbError{persistence::DbErrorCode::Conflict,{},{},false};QCOMPARE(wait(h.api.checkpointReplay(h.checkpointRequest())).status,409);h.state->replayError=persistence::DbError{persistence::DbErrorCode::CapacityExceeded,{},{},false};QCOMPARE(wait(h.api.checkpointReplay(h.checkpointRequest())).status,413);h.state->replayError.reset();h.checkpoints();h.state->checkpointReport->rules.first().startCheckpoint->runtime.state.acknowledgedBy="forged-actor";QCOMPARE(wait(h.api.checkpointReplay(h.checkpointRequest())).status,503);}
void checkpointReplayPreservesNonHashOriginalOccurrenceButRejectsForgedEventOccurrence(){Harness h;h.checkpoints();auto starts=h.state->checkpointReport->startCheckpoints;auto &record=starts.first();auto object=QJsonDocument::fromJson(record.runtime.checkpointBytes.mid(40)).object();auto archived=object.value("state").toObject();archived["occurrenceId"]="occ-original";object["state"]=archived;const auto body=QJsonDocument(object).toJson(QJsonDocument::Compact);record.runtime.checkpointBytes=record.runtime.checkpointBytes.first(8)+QCryptographicHash::hash(body,QCryptographicHash::Sha256)+body;record.runtime.state.occurrenceId="occ-original";record.checkpointId=alarm::alarmRecoveryCheckpointId(record.anchor,record.runtime);QVERIFY(alarm::validateAlarmRecoveryCheckpointRecord(record,h.state->checkpointReport->start));auto prepared=alarm::AlarmCheckpointReplay::prepare(h.state->checkpointReport->start,h.state->checkpointReport->end,starts,h.state->checkpointReport->endCheckpoints,h.state->checkpointReport->inputEvents,{200,0});QVERIFY(prepared);h.state->checkpointReport=prepared.takeValue();const auto response=wait(h.api.checkpointReplay(h.checkpointRequest()));QCOMPARE(response.status,200);const auto conversions=json(response).value("transitions").toArray();QCOMPARE(conversions.first().toObject().value("occurrenceId").toString(),QStringLiteral("occ-original"));QCOMPARE(conversions.first().toObject().value("occurrenceOrigin").toString(),QStringLiteral("checkpoint"));h.state->checkpointReport->transitions.last().occurrenceId="invalid-event-occurrence";QCOMPARE(wait(h.api.checkpointReplay(h.checkpointRequest())).status,503);}
void historyRejectsMalformedStrictGetBeforeStorage(){Harness h;const QString base=QStringLiteral("projectId=project-1&pointId=point-1&fromSeconds=100&fromNanos=0&throughSeconds=300&throughNanos=0");const QStringList queries={
    QStringLiteral("projectId=project-1&pointId=point-1"),base+QStringLiteral("&projectId=project-1"),base+QStringLiteral("&revisionId=revision-original"),base+QStringLiteral("&ruleId="),base+QStringLiteral("&configRevision="),base+QStringLiteral("&timeBasis=source"),base+QStringLiteral("&transitionKind=all"),base+QStringLiteral("&afterOrdinal=01"),base+QStringLiteral("&afterOrdinal=18446744073709551615"),base+QStringLiteral("&limit=0"),base+QStringLiteral("&limit=101"),
    QStringLiteral("projectId=project-1&pointId=point-1&fromSeconds=-0&fromNanos=0&throughSeconds=300&throughNanos=0"),QStringLiteral("projectId=project-1&pointId=point-1&fromSeconds=-9223372036854775809&fromNanos=0&throughSeconds=300&throughNanos=0"),QStringLiteral("projectId=project-1&pointId=point-1&fromSeconds=100&fromNanos=1000000000&throughSeconds=300&throughNanos=0"),QStringLiteral("projectId=project-1&pointId=point-1&fromSeconds=100&fromNanos=0&throughSeconds=2678500&throughNanos=1"),QStringLiteral("projectId=project-1&pointId=point-1&fromSeconds=100&fromNanos=0&throughSeconds=100&throughNanos=0")};
    for(const auto &query:queries){auto r=h.historyRequest();r.query=query;QCOMPARE(wait(h.api.history(r)).status,400);}auto r=h.historyRequest();r.method=QStringLiteral("POST");QCOMPARE(wait(h.api.history(r)).status,400);r=h.historyRequest();r.body="{}";QCOMPARE(wait(h.api.history(r)).status,400);QCOMPARE(h.state->factories.load(),0);QCOMPARE(h.state->historyReads.load(),0);
}
void historyRequiresSessionAndSameBindingTargetBeforeStorage(){Harness h;auto r=h.historyRequest();r.headers.remove("cookie");QCOMPARE(wait(h.api.history(r)).status,401);h.state->authorization.bindings={binding(QStringLiteral("alarm.read"),identity::ScopeType::Point,QStringLiteral("point-2")),binding(QStringLiteral("alarm.ack"),identity::ScopeType::Point,QStringLiteral("point-1"))};QCOMPARE(wait(h.api.history(h.historyRequest())).status,403);QCOMPARE(h.state->factories.load(),0);QCOMPARE(h.state->historyReads.load(),0);}
void historyKeepsOriginalRuleConfirmationAndThreeTimesAcrossRevision(){Harness h;h.retained();h.state->project.status=project::ProjectStatus::PendingActivation;h.state->project.activeRevisionId.clear();const auto response=wait(h.api.history(h.historyRequest(QStringLiteral("&configRevision=revision-original&ruleId=rule-retained"))));QCOMPARE(response.status,200);const auto body=json(response);QCOMPARE(body.size(),9);QVERIFY(!body.contains("configRevision"));QCOMPARE(body.value("events").toArray().size(),2);QCOMPARE(body.value("scannedCount").toInt(),3);QCOMPARE(body.value("scannedThroughOrdinal").toString(),QStringLiteral("3"));QVERIFY(body.value("nextAfterOrdinal").isNull());QCOMPARE(body.value("ordering").toString(),QStringLiteral("ordinal"));const auto first=body.value("events").toArray().first().toObject();QCOMPARE(first.size(),3);QCOMPARE(first.value("rule").toObject().value("configRevision").toString(),QStringLiteral("revision-original"));const auto input=first.value("transition").toObject().value("point").toObject();QCOMPARE(input.value("sourceTime").toObject().value("trust").toString(),QStringLiteral("untrusted"));QCOMPARE(input.value("receivedTime").toObject().value("seconds").toString(),QStringLiteral("101"));QCOMPARE(input.value("quality").toObject().value("raw").toObject().value("bits").toString(),QStringLiteral("18446744073709551615"));const auto ack=body.value("events").toArray().last().toObject().value("transition").toObject();QCOMPARE(ack.value("operatorId").toString(),QStringLiteral("user-original"));QCOMPARE(ack.value("processedTime").toObject().value("seconds").toString(),QStringLiteral("220"));QVERIFY(!response.body.contains("checkpoint"));QCOMPARE(h.state->saves.load(),0);QCOMPARE(h.state->acks.load(),0);QCOMPARE(h.state->recoveryReads.load(),0);QVERIFY(!h.state->wrongThread.load());}
void historyTimeBasisUsesProcessingOrRetainedInputAndSameMillisecond(){Harness h;h.retained();auto r=h.historyRequest(QStringLiteral("&transitionKind=acknowledged"));r.query.replace("fromSeconds=100","fromSeconds=200");const auto processed=json(wait(h.api.history(r)));QCOMPARE(processed.value("events").toArray().size(),1);r.query+="&timeBasis=received";QVERIFY(json(wait(h.api.history(r))).value("events").toArray().isEmpty());r=h.historyRequest(QStringLiteral("&timeBasis=received&configRevision=revision-original"));r.query.replace("fromSeconds=100","fromSeconds=101");r.query.replace("throughSeconds=300","throughSeconds=102");const auto received=json(wait(h.api.history(r)));QCOMPARE(received.value("events").toArray().size(),2);QCOMPARE(received.value("events").toArray()[0].toObject().value("ordinal").toString(),QStringLiteral("2"));QCOMPARE(received.value("events").toArray()[1].toObject().value("ordinal").toString(),QStringLiteral("3"));}
void historyEmptyMatchPageCanContinueScannedCursor(){Harness h;h.state->historyPage=alarm::AlarmTransitionPage{{},256,256,256};const auto response=wait(h.api.history(h.historyRequest()));QCOMPARE(response.status,200);const auto body=json(response);QVERIFY(body.value("events").toArray().isEmpty());QCOMPARE(body.value("scannedCount").toInt(),256);QCOMPARE(body.value("nextAfterOrdinal").toString(),QStringLiteral("256"));h.state->historyPage=alarm::AlarmTransitionPage{{},0,256,std::nullopt};const auto next=json(wait(h.api.history(h.historyRequest(QStringLiteral("&afterOrdinal=256")))));QCOMPARE(next.value("scannedThroughOrdinal").toString(),QStringLiteral("256"));QVERIFY(next.value("nextAfterOrdinal").isNull());}
void historyRechecksAuthorizationAndEnabledProjectBeforeResponse(){for(bool baseline:{false,true}){Harness h;h.retained();h.state->revokeDuringRead=!baseline;h.state->revokeDuringBaseline=baseline;const auto r=wait(h.api.history(h.historyRequest()));QCOMPARE(r.status,403);QCOMPARE(h.state->historyReads.load(),1);QVERIFY(!r.body.contains("retained-confirmation"));}Harness h;h.retained();h.state->disableDuringRecovery=true;QCOMPARE(wait(h.api.history(h.historyRequest())).status,404);}
void snapshotExportAuthorizationCompletenessAndRevocation(){
    Harness h;h.retained();
    QCOMPARE(wait(h.api.historySnapshotExport(h.historyRequest())).status,403);
    h.state->authorization.bindings={binding("alarm.read"),binding("alarm.export")};
    QCOMPARE(wait(h.api.historySnapshotExport(h.historyRequest())).status,403);
    auto grant=binding("alarm.read");grant.permissions.insert("alarm.export");h.state->authorization.bindings={grant};
    QCOMPARE(wait(h.api.historySnapshotExport(h.historyRequest("&afterOrdinal=1"))).status,400);
    QCOMPARE(wait(h.api.historySnapshotExport(h.historyRequest("&limit=1"))).status,400);
    auto response=wait(h.api.historySnapshotExport(h.historyRequest()));QCOMPARE(response.status,200);
    QCOMPARE(json(response).value("schemaVersion").toInt(),2);
    QCOMPARE(json(response).value("recordCount").toInt(),3);
    QVERIFY(response.headers.contains({QByteArrayLiteral("Content-Disposition"),QByteArrayLiteral("attachment; filename=\"alarm-history-snapshot.json\"")}));
    h.state->historyPage=alarm::AlarmTransitionPage{{},256,256,256};
    QCOMPARE(wait(h.api.historySnapshotExport(h.historyRequest())).status,503);
    h.state->historyPage.reset();h.state->revokeExportDuringRead=true;
    response=wait(h.api.historySnapshotExport(h.historyRequest()));QCOMPARE(response.status,403);
    QVERIFY(!response.body.contains("retained-confirmation"));
}
void historyExportRequiresBothActionsOnOneBinding(){
    Harness h;h.retained();
    QCOMPARE(wait(h.api.historyExport(h.historyRequest())).status,403);
    auto read=binding(QStringLiteral("alarm.read"),identity::ScopeType::Point,QStringLiteral("point-1"));
    auto download=binding(QStringLiteral("alarm.export"),identity::ScopeType::Point,QStringLiteral("point-1"));
    h.state->authorization.bindings={read,download};
    QCOMPARE(wait(h.api.historyExport(h.historyRequest())).status,403);
    download.permissions.insert(QStringLiteral("alarm.read"));download.scopeId="point-2";
    h.state->authorization.bindings={read,download};
    QCOMPARE(wait(h.api.historyExport(h.historyRequest())).status,403);
    QCOMPARE(h.state->historyReads.load(),0);QCOMPARE(h.state->factories.load(),0);
    download.scopeId="point-1";h.state->authorization.bindings={download};
    const auto response=wait(h.api.historyExport(h.historyRequest()));QCOMPARE(response.status,200);
    QVERIFY(response.headers.contains({QByteArrayLiteral("Content-Disposition"),QByteArrayLiteral("attachment; filename=\"alarm-history-page.json\"")}));
    QCOMPARE(json(response),json(wait(h.api.history(h.historyRequest()))));
    QCOMPARE(h.state->saves.load(),0);QCOMPARE(h.state->acks.load(),0);
}
void historyExportRechecksExportPermissionEvenWhenReadRemains(){
    Harness h;h.retained();auto grant=binding(QStringLiteral("alarm.read"));grant.permissions.insert(QStringLiteral("alarm.export"));h.state->authorization.bindings={grant};
    h.state->revokeExportDuringRead=true;
    const auto response=wait(h.api.historyExport(h.historyRequest()));QCOMPARE(response.status,403);
    QCOMPARE(h.state->historyReads.load(),1);QVERIFY(!response.body.contains("retained-confirmation"));
    QCOMPARE(wait(h.api.history(h.historyRequest())).status,200);
}
void historyExportRechecksRevocationAndRejectsInvalidRequests(){
    for(bool baseline:{false,true}){
        Harness h;h.retained();auto grant=binding(QStringLiteral("alarm.read"));grant.permissions.insert(QStringLiteral("alarm.export"));h.state->authorization.bindings={grant};
        h.state->revokeDuringRead=!baseline;h.state->revokeDuringBaseline=baseline;
        const auto response=wait(h.api.historyExport(h.historyRequest()));QCOMPARE(response.status,403);
        QVERIFY(!response.body.contains("retained-confirmation"));
        for(const auto &header:response.headers)QVERIFY(header.first.toLower()!="content-disposition");
    }
    Harness h;auto r=h.historyRequest();r.headers.remove("cookie");QCOMPARE(wait(h.api.historyExport(r)).status,401);
    r=h.historyRequest();r.query+="&limit=101";QCOMPARE(wait(h.api.historyExport(r)).status,400);
    r=h.historyRequest();r.method="POST";QCOMPARE(wait(h.api.historyExport(r)).status,400);
}
void historyRejectsBadScopeOrderCountersAndPrivateStorageDiagnostics(){Harness h;h.retained();alarm::AlarmTransitionPage page{h.state->events,3,3,std::nullopt};h.state->historyPage=page;h.state->historyPage->records[0].ordinal=0;QCOMPARE(wait(h.api.history(h.historyRequest())).status,503);h.state->historyPage=page;h.state->historyPage->records[0].rule.pointId="point-2";QCOMPARE(wait(h.api.history(h.historyRequest())).status,503);h.state->historyPage=page;h.state->historyPage->scannedCount=0;QCOMPARE(wait(h.api.history(h.historyRequest())).status,503);h.state->historyPage=page;h.state->historyPage->nextAfterOrdinal=2;QCOMPARE(wait(h.api.history(h.historyRequest())).status,503);h.state->historyPage=page;h.state->historyPage->records[2].transition.operatorId.clear();QCOMPARE(wait(h.api.history(h.historyRequest())).status,503);h.state->replayError=persistence::DbError{persistence::DbErrorCode::Unavailable,QStringLiteral("private SQL diagnostic"),{},false};const auto response=wait(h.api.history(h.historyRequest()));QCOMPARE(response.status,503);QVERIFY(!response.body.contains("private SQL diagnostic"));}
void capsPendingRequestsAndDrainsWorkerOwnership(){QSemaphore gate;Harness h;h.state->gate=&gate;QList<QFuture<transport::HttpResponse>> requests;for(int i=0;i<app::AlarmHttpApi::MaximumInFlight;++i)requests.append(h.api.draft(h.request()));QCOMPARE(h.api.inFlight(),app::AlarmHttpApi::MaximumInFlight);QCOMPARE(wait(h.api.draft(h.request())).status,503);QCOMPARE(h.api.rejectedCount(),quint64(1));gate.release(int(app::AlarmHttpApi::MaximumInFlight));for(auto request:requests)QCOMPARE(wait(request).status,200);QTRY_COMPARE(h.api.inFlight(),qsizetype(0));QVERIFY(!h.state->wrongThread.load());}
};
QTEST_GUILESS_MAIN(AlarmHttpApiTest)
#include "test_alarm_http_api.moc"
