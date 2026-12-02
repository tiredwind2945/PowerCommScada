#include "powercommscada/app/RecoveryObservationComposition.h"
#include "powercommscada/persistence/mysql/MySqlRecoveryObservationRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include "powercommscada/persistence/mysql/MySqlStatisticsRepository.h"
#include "powercommscada/statistics/PumpFeedbackEvidence.h"
#include <QDebug>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QLoggingCategory>
#include <QThreadStorage>
#include <QUuid>
#include <algorithm>
namespace powercommscada::app {
namespace {
Q_LOGGING_CATEGORY(inputTiming, "powercommscada.recovery.inputTiming", QtWarningMsg)
// Each synchronous invocation uses only its current worker's repositories.
// No database/query is captured in a completion callback or shared with another
// thread. ForwardIngress drains/exits its pool before releasing this factory.
struct InputWorkerRepositories {
    std::unique_ptr<persistence::mysql::MySqlLogicalPointRepository> points;
    std::unique_ptr<persistence::mysql::MySqlRecoveryObservationRepository> inbox;
    std::unique_ptr<persistence::mysql::MySqlStatisticsRepository> stats;
    QByteArray credentialFingerprint;
    const QByteArray salt=QUuid::createUuid().toRfc4122();
    void reset(){stats.reset();inbox.reset();points.reset();credentialFingerprint.clear();}
};
struct InputWorkerState { QThreadStorage<InputWorkerRepositories *> repositories; };
void observationRejected(const char *stage,QString code={}){
 if(code.isEmpty()||code.size()>96||std::any_of(code.cbegin(),code.cend(),[](QChar c){return !(c>=u'A'&&c<=u'Z')&&!(c>=u'0'&&c<=u'9')&&c!=u'_';}))code=QStringLiteral("UNAVAILABLE");
 qWarning().noquote()<<"RECOVERY_OBSERVATION_REJECTED"<<stage<<code;
}
bool persistPumpStatistics(persistence::mysql::MySqlStatisticsRepository &repository,
                           const PowerComm::ForwardWire::Recovery::ValidatedGroup &group, QString *error) {
    const auto &frame=group.frames().first().object();
    const auto ctx=group.records().first().toObject()["context"].toObject();
    const auto project=ctx["projectId"].toString(), node=ctx["nodeId"].toString();
    auto loaded=repository.publishedPumpPlan(project,ctx["configRevision"].toString(),node);
    if (!loaded) { *error=loaded.error().diagnosticCode; return false; }
    if (!loaded.value()) return true;
    const auto &published=*loaded.value();
    const auto &plan=published.plan;
    const auto id=statistics::pumpRunId(plan,published.enabledFromNanos);
    auto run=repository.find(project,id);
    if (!run) { *error=run.error().diagnosticCode; return false; }
    if (!run.value()) { *error=QStringLiteral("PUMP_STATISTICS_RUN_MISSING"); return false; }
    QJsonObject position;
    for (const auto &v : run.value()->checkpoint["consumer"].toObject()["positions"].toArray())
        if (v.toObject()["nodeId"]==node) position=v.toObject();
    if (!position.isEmpty() && position["streamId"]!=frame["streamId"]) {
        // Previously closed capture streams can be resent after the active capture
        // advances. Only the raw inbox checks/acknowledges those deliveries.
        auto seen=repository.hasInputStream(project,id,node,frame["streamId"].toString());
        if (!seen) { *error=seen.error().diagnosticCode; return false; }
        if (seen.value()) return true;
    }
    auto version=run.value()->rowVersion;
    const auto rows=group.records();
    for (qsizetype start=0; start<rows.size(); start+=128) {
        QJsonArray slice;
        for (auto i=start;i<std::min(start+128,rows.size());++i) slice.append(rows[i]);
        statistics::EvidenceBatch batch;
        if (!statistics::projectPumpFeedback(plan,published.enabledFromNanos,frame,slice,position,&batch,error)) return false;
        if (batch.records.isEmpty()) continue;
        auto result=repository.commit(plan,id,batch,version);
        if (!result) { *error=result.error().diagnosticCode; return false; }
        version=result.value().rowVersion;
        const auto &last=batch.records.last().input;
        position={{"streamId",batch.streamId},{"epoch",batch.epoch},{"captureSessionId",batch.captureSessionId},
            {"nextSequence",QString::number(result.value().nextSequence)},{"lastUtcNanos",QString::number(last.utcNanos)},
            {"lastMonotonicNanos",QString::number(last.monotonicNanos)}};
    }
    return true;
}

}

RecoveryObservationInputPersister createMySqlRecoveryObservationPersister(const AppConfig::IdentitySettings &settings,std::shared_ptr<const ISecretProvider> secrets,std::function<bool(const QJsonObject &)> committed){
    auto persist=createMySqlValidatedRecoveryObservationPersister(settings,std::move(secrets),std::move(committed));
    if(!persist)return {};
    return [persist=std::move(persist)](const QByteArray &payload)->RecoveryObservationInputResult{
        const auto batch=PowerComm::ForwardWire::Recovery::ValidatedBatch::fromBytes(payload);
        if(!batch){observationRejected("batch_shape_or_budget");return std::nullopt;}
        return persist(*batch);
    };
}
ValidatedRecoveryObservationPersister createMySqlValidatedRecoveryObservationPersister(const AppConfig::IdentitySettings &settings,std::shared_ptr<const ISecretProvider> secrets,std::function<bool(const QJsonObject &)> committed){
    auto persist=createMySqlRecoveryObservationGroupPersister(settings,std::move(secrets),std::move(committed));
    if(!persist)return {};
    return [persist=std::move(persist)](const PowerComm::ForwardWire::Recovery::ValidatedBatch &batch){
        return persist(PowerComm::ForwardWire::Recovery::ValidatedGroup(batch));
    };
}
ValidatedRecoveryObservationGroupPersister createMySqlRecoveryObservationGroupPersister(const AppConfig::IdentitySettings &settings,std::shared_ptr<const ISecretProvider> secrets,std::function<bool(const QJsonObject &)> committed,bool pumpStatistics){
    if(!settings.enabled||!secrets)return {};
    auto state=std::make_shared<InputWorkerState>();
    return [settings,secrets=std::move(secrets),committed=std::move(committed),state,pumpStatistics](const PowerComm::ForwardWire::Recovery::ValidatedGroup &input)->RecoveryObservationInputResult{
        QElapsedTimer timing;const bool timed=inputTiming().isDebugEnabled();if(timed)timing.start();
        if(!settings.enabled||!secrets){observationRejected("configuration");return std::nullopt;}
        const auto &batch=input.frames().first().object();
        const auto receivedNanos=timed?timing.nsecsElapsed():0;
        if(!state->repositories.hasLocalData())state->repositories.setLocalData(new InputWorkerRepositories);
        auto &worker=*state->repositories.localData();
        struct ResetOnFailure { InputWorkerRepositories &worker;bool success=false;~ResetOnFailure(){if(!success)worker.reset();} } reset{worker};
        QString password;struct Wipe{QString &v;~Wipe(){v.detach();for(auto &c:v)c=QChar{};v.clear();}}wipe{password};
        if(!settings.mysql.allowEmptyPassword){const auto secret=secrets->resolve(settings.mysql.passwordSecretRef);if(!secret.succeeded()){observationRejected("secret");return std::nullopt;}password=QString::fromUtf8(secret.value->bytes());}
        QCryptographicHash credentialHash(QCryptographicHash::Sha256);credentialHash.addData(worker.salt);
        credentialHash.addData(QByteArrayView(reinterpret_cast<const char *>(password.utf16()),password.size()*sizeof(QChar)));
        const auto fingerprint=credentialHash.result();if(worker.credentialFingerprint!=fingerprint)worker.reset();
        persistence::mysql::MySqlProbeConfig c;c.host=settings.mysql.host;c.port=settings.mysql.port;c.databaseName=settings.mysql.databaseName;c.username=settings.mysql.username;c.connectOptions=settings.mysql.connectOptions;
        if(!worker.points){auto points=persistence::mysql::MySqlLogicalPointRepository::connect(c,password);if(!points){observationRejected("source_connection",points.error().diagnosticCode);return std::nullopt;}worker.points=points.takeValue();}
        if(!worker.inbox){auto inbox=persistence::mysql::MySqlRecoveryObservationRepository::connect(c,password);if(!inbox){observationRejected("inbox_connection",inbox.error().diagnosticCode);return std::nullopt;}worker.inbox=inbox.takeValue();}
        worker.credentialFingerprint=fingerprint;
        const auto connectedNanos=timed?timing.nsecsElapsed():0;
        QHash<QString,QHash<QString,integration::forward_::PublishedInputBinding>> originals;
        const auto &rows=input.records();
        for(const auto &v:rows){const auto r=v.toObject(),ctx=r["context"].toObject();const auto revision=ctx["configRevision"].toString();
            if(!originals.contains(revision)){auto bindings=worker.points->publishedForwardInputBindings(batch["projectId"].toString(),revision,batch["nodeId"].toString(),true);if(!bindings){
                if(bindings.error().diagnosticCode==QStringLiteral("POINT_REVISION_NOT_ACTIVE")){
                    qWarning()<<"RECOVERY_OBSERVATION_SOURCE_DEFERRED"<<revision;
                    return RecoveryObservationInputResult::deferPublishedSource();
                }
                observationRejected("published_sources",bindings.error().diagnosticCode);return std::nullopt;
            }originals.insert(revision,bindings.takeValue());}
            if(r["kind"]==QJsonValue("gap"))continue;
            if(r["kind"]==QJsonValue("clockFence")||r["kind"]==QJsonValue("sourceValidity")){
                const auto bindings=originals.constFind(revision);const auto sources=r["fence"].toObject()["sources"].toArray();if(sources.size()!=bindings->size()){observationRejected("fence_source_count");return std::nullopt;}
                for(const auto &v:sources){const auto source=v.toObject();const auto binding=bindings->constFind(source["pointId"].toString());if(binding==bindings->cend()||!binding->enabled||binding->bindingId!=source["bindingId"].toString()||binding->channelId!=source["channelId"].toString()){observationRejected("fence_source_binding");return std::nullopt;}}continue;
            }
            const auto point=r["point"].toObject();const auto bindings=originals.constFind(revision);const auto binding=bindings->constFind(point["pointId"].toString());
            if(binding==bindings->cend()||!binding->enabled||binding->bindingId!=point["bindingId"].toString()||binding->channelId!=point["channelId"].toString()){observationRejected("point_source_binding");return std::nullopt;}
            const auto quality=point["quality"].toObject(),raw=quality["raw"].toObject();const auto kind=point["value"].toObject()["kind"].toString();
            if(!raw.isEmpty()&&raw["protocol"]!=QJsonValue(binding->sourceProtocol)){observationRejected("point_source_protocol");return std::nullopt;}
            if(binding->sourceProtocol=="iec61850"){
                if(kind!=binding->valueKind||(!raw.isEmpty()&&raw["bits"].toString().toULongLong()>8191)||(raw.isEmpty()&&quality["validity"]==QJsonValue("good"))){observationRejected("iec61850_point_shape");return std::nullopt;}
            }else if(binding->sourceProtocol=="iec104"){
                const auto type=binding->typeId;const bool compatible=((type==1||type==2||type==30)&&kind=="singlePoint")||((type==3||type==4||type==31)&&kind=="doublePoint")
                    ||((type==11||type==12||type==15||type==35||type==37)&&kind=="int64")||((type==9||type==10||type==13||type==14||type==34||type==36)&&kind=="float64");if(!compatible){observationRejected("iec104_point_type");return std::nullopt;}
            }else{observationRejected("unsupported_source_protocol");return std::nullopt;}
        }
        const auto validatedNanos=timed?timing.nsecsElapsed():0;
        const auto receipt=worker.inbox->persistGroup(input);if(!receipt){observationRejected("inbox_persist",receipt.error().diagnosticCode);return std::nullopt;}
        const auto persistedNanos=timed?timing.nsecsElapsed():0;
        // The consumer retains its original single-frame budget and FIFO. An
        // uncertain/failed handoff cannot acknowledge any part of this group.
        if(committed)for(const auto &frame:input.frames())if(!committed(frame.object())){observationRejected("live_consumer");return std::nullopt;}
        if(pumpStatistics && batch["schemaVersion"]==2) {
            if(!worker.stats) {
                auto stats=persistence::mysql::MySqlStatisticsRepository::connect(c,password);
                if(!stats){observationRejected("statistics_connection",stats.error().diagnosticCode);return std::nullopt;}
                worker.stats=stats.takeValue();
            }
            QString error;
            if(!persistPumpStatistics(*worker.stats,input,&error)){observationRejected("statistics_commit",error);return std::nullopt;}
        }
        if(timed)qCDebug(inputTiming)<<"RECOVERY_INPUT_TIMING"<<"frames"<<input.frameCount()<<"records"<<rows.size()
            <<"handoff_us"<<receivedNanos/1000<<"connect_us"<<(connectedNanos-receivedNanos)/1000<<"validate_us"<<(validatedNanos-connectedNanos)/1000
            <<"persist_us"<<(persistedNanos-validatedNanos)/1000<<"consumer_us"<<(timing.nsecsElapsed()-persistedNanos)/1000;
        reset.success=true;return receipt.value();
    };
}
RecoveryObservationBoundaryPersister createMySqlRecoveryObservationBoundaryPersister(const AppConfig::IdentitySettings &settings,std::shared_ptr<const ISecretProvider> secrets){
    return [settings,secrets=std::move(secrets)](const QJsonObject &boundary)->persistence::DbResult<bool>{
        const auto unavailable=[](){return persistence::DbResult<bool>::failure({persistence::DbErrorCode::Unavailable,{},QStringLiteral("OBSERVATION_BOUNDARY_UNAVAILABLE"),true});};
        if(!settings.enabled||!secrets)return unavailable();QString password;struct Wipe{QString &v;~Wipe(){v.detach();for(auto &c:v)c=QChar{};v.clear();}}wipe{password};
        if(!settings.mysql.allowEmptyPassword){const auto secret=secrets->resolve(settings.mysql.passwordSecretRef);if(!secret.succeeded())return unavailable();password=QString::fromUtf8(secret.value->bytes());}
        persistence::mysql::MySqlProbeConfig c;c.host=settings.mysql.host;c.port=settings.mysql.port;c.databaseName=settings.mysql.databaseName;c.username=settings.mysql.username;c.connectOptions=settings.mysql.connectOptions;
        auto inbox=persistence::mysql::MySqlRecoveryObservationRepository::connect(c,password);if(!inbox){observationRejected("boundary_connection",inbox.error().diagnosticCode);return unavailable();}auto result=inbox.value()->appendBoundary(boundary);if(!result)observationRejected("boundary_persist",result.error().diagnosticCode);return result;
    };
}
}
