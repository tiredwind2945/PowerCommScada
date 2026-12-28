#include "powercommscada/rules/Calculation.h"
#include "powercommscada/app/CalculationHistoryWriter.h"
#include "powercommscada/persistence/mysql/MySqlHistorySampleRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include "powercommscada/persistence/mysql/MySqlRetentionTaskRepository.h"
#include <QJsonDocument>
#include <QMutexLocker>
#include <QRunnable>
#include <QUuid>
#include <QDateTime>
#include <QThread>
#include <QElapsedTimer>
#include <QLoggingCategory>
#include <QMap>
#include <QScopeGuard>
#include <algorithm>
#include <type_traits>

namespace powercommscada::app {
Q_LOGGING_CATEGORY(calculationHistoryTiming,"powercommscada.history.calculationTiming",QtWarningMsg)
namespace {
using WriteResult=persistence::DbResult<void>;
using Producer=persistence::mysql::MySqlRetentionTaskRepository;
WriteResult unavailable(){return WriteResult::failure({persistence::DbErrorCode::Unavailable,{},"CALCULATED_HISTORY_UNAVAILABLE",true});}
bool retryable(const persistence::DbError &error){
    return error.retryable||error.code==persistence::DbErrorCode::Unavailable
        ||error.code==persistence::DbErrorCode::Timeout||error.code==persistence::DbErrorCode::CommitResultUnknown;
}
bool admissionBoundaryFailure(const persistence::DbError &error){
    // These errors precede per-sample enqueue validation. Combining the two
    // SQL operations must not turn a broken barrier into a rejected RAM item.
    const auto &code=error.diagnosticCode;
    return code.startsWith("RETENTION_PRODUCER_WATERMARK_")
        ||code.startsWith("RETENTION_PRODUCER_RECEIPT")
        ||code.startsWith("HISTORY_RETENTION_GUARD_")
        ||code==u"RETENTION_PRODUCER_RUN_CHANGED"||code==u"RETENTION_RECORD_INVALID"
        ||code==u"RETENTION_RECORD_UNAVAILABLE"||code==u"RETENTION_THREAD_INVALID"
        ||code==u"RETENTION_BEGIN_FAILED";
}
realtime::UtcInstant calculatedAt(const QJsonObject &value){
    const auto at=value["calculatedAt"].toObject();return {at["seconds"].toString().toLongLong(),quint32(at["nanos"].toInt())};
}
bool before(realtime::UtcInstant a,realtime::UtcInstant b){return std::tie(a.seconds,a.nanos)<std::tie(b.seconds,b.nanos);}
qint64 ageMilliseconds(realtime::UtcInstant at){
    return qMax(qint64(0),QDateTime::currentMSecsSinceEpoch()-at.seconds*1000-qint64(at.nanos/1000000));
}
}

CalculationHistoryWriter::CalculationHistoryWriter(AppConfig::IdentitySettings settings,std::shared_ptr<const ISecretProvider> secrets,QObject *parent,Writer writer)
    :QObject(parent),m_settings(std::move(settings)),m_secrets(std::move(secrets)),m_writer(std::move(writer)),m_runId(QUuid::createUuid().toString(QUuid::WithoutBraces)) {
    m_pool.setMaxThreadCount(1);m_pool.setExpiryTimeout(-1);m_retry.setInterval(1000);
    m_collect.setSingleShot(true);
    m_collect.setTimerType(Qt::PreciseTimer);
    m_collect.setInterval(20);
    connect(&m_collect,&QTimer::timeout,this,&CalculationHistoryWriter::scheduleDispatch);
    m_retry.setTimerType(Qt::PreciseTimer);
    connect(&m_retry,&QTimer::timeout,this,[this]{
        if(!m_collect.isActive())scheduleDispatch();
    });
    m_retry.start();
}
CalculationHistoryWriter::~CalculationHistoryWriter(){stop();}
bool CalculationHistoryWriter::submit(QJsonObject value){
    if(QThread::currentThread()!=thread()){QMutexLocker lock(&m_mutex);++m_rejected;m_failed=true;if(m_localLossCode.isEmpty())m_localLossCode="CALCULATED_HISTORY_WRONG_THREAD";m_lastFailureCode=m_localLossCode;return false;}
    history::HistorySample sample;const auto size=QJsonDocument(value).toJson(QJsonDocument::Compact).size();
    if(!history::HistorySampleCodec::fromCalculated(value,&sample)){QMutexLocker lock(&m_mutex);++m_rejected;m_failed=true;if(m_localLossCode.isEmpty())m_localLossCode="CALCULATED_HISTORY_SAMPLE_INVALID";m_lastFailureCode=m_localLossCode;return false;}
    bool collect=false;
    {QMutexLocker lock(&m_mutex);
        if(m_stopping||before(sample.point.receivedTime,m_minimumAcceptedAt)||m_queue.size()>=MaximumRecords||size>MaximumBytes-m_bytes){
            ++m_rejected;m_failed=true;if(m_localLossCode.isEmpty())m_localLossCode=m_stopping?"CALCULATED_HISTORY_SUBMIT_WHILE_STOPPED":before(sample.point.receivedTime,m_minimumAcceptedAt)?"CALCULATED_HISTORY_TIME_BEFORE_BARRIER":"CALCULATED_HISTORY_RAM_CAPACITY";m_lastFailureCode=m_localLossCode;return false;
        }
        m_queue.enqueue({std::move(value),size});m_bytes+=size;++m_accepted;
        // Adjacent graph emissions may arrive on separate event-loop turns.
        // Never postpone an existing retry, backlog, capacity or stop fence.
        collect=!m_busy&&!m_dispatchScheduled&&!m_failed&&!m_durablePending
            &&m_queue.size()<MaximumBatch&&m_bytes<MaximumBytes/2;
    }
    if(collect){
        if(!m_collect.isActive())m_collect.start();
        return true;
    }
    scheduleDispatch();return true;
}
void CalculationHistoryWriter::scheduleDispatch(){
    m_collect.stop();
    {QMutexLocker lock(&m_mutex);if(m_stopping||m_busy||m_dispatchScheduled)return;m_dispatchScheduled=true;}
    // Do not advance the admission floor in the middle of a graph emission.
    QMetaObject::invokeMethod(this,&CalculationHistoryWriter::dispatch,Qt::QueuedConnection);
}
void CalculationHistoryWriter::setAdmissionFloorLocked(){
    // Only the ordered QObject thread establishes a new admission barrier.
    // An undispatched prefix must start at its own time, even on shutdown.
    const auto now=QDateTime::currentDateTimeUtc();
    const auto safe=m_queue.isEmpty()
        ?realtime::UtcInstant{now.toSecsSinceEpoch(),quint32(now.time().msec()*1000000)}
        :calculatedAt(m_queue.head().value);
    if(before(safe,m_minimumAcceptedAt)){
        m_clockRegressed=true;
        m_failed=true;
        m_lastFailureCode="CALCULATED_HISTORY_CLOCK_REGRESSED";
    }else m_minimumAcceptedAt=safe;
}
void CalculationHistoryWriter::dispatch(){
    QVector<QJsonObject> next;
    {QMutexLocker lock(&m_mutex);m_dispatchScheduled=false;if(m_stopping||m_busy||(m_writer&&m_queue.isEmpty()))return;
        if(!m_writer)setAdmissionFloorLocked();
        // Admission may protect a larger FIFO prefix in a single durable
        // transaction. The actual history plan and its retries stay at 32.
        const bool burst = !m_writer && m_localLossCode.isEmpty() && !m_clockRegressed
            && m_queue.size() >= 2 * MaximumBatch;
        const auto limit = burst ? Producer::MaximumProducerAdmission : MaximumBatch;
        m_busy=true;const auto count=qMin(limit,m_queue.size());next.reserve(count);
        for(qsizetype i=0;i<count;++i)next.append(m_queue[i].value);
    }
    m_pool.start(QRunnable::create([this,next]{
        DurableCycle cycle{WriteResult::success()};
        if(!m_writer)cycle=durableCycle(next);
        else for(const auto &value:next){
            const auto written=m_writer(value);
            if(!written&&retryable(written.error())){cycle.result=written;break;}
            ++cycle.accepted;++cycle.removed;++cycle.retired;
            if(written)++cycle.committed;
            else {cycle.result=written;cycle.rejected.append({value,written.error().diagnosticCode});}
        }
        finishCycle(cycle);
        bool more=false,arrivedDuringIdle=false;
        {
            QMutexLocker lock(&m_mutex);
            more=!m_stopping&&(cycle.more||!m_queue.isEmpty());
            arrivedDuringIdle=next.isEmpty()&&cycle.result&&!m_queue.isEmpty();
        }
        // A failed head retries on the bounded timer/new input. Successful SQL
        // retirement continues even with no RAM input, so old inboxes drain.
        if(more&&(arrivedDuringIdle||cycle.accepted||cycle.retired||cycle.removed))
            QMetaObject::invokeMethod(this,&CalculationHistoryWriter::scheduleDispatch,Qt::QueuedConnection);
        else if(!m_writer&&cycle.result&&cycle.retired&&cycle.statusKnown&&!cycle.pending){
            // A drained retirement has already advanced the durable floor.
            // Start the idle period there, not at a fixed phase in every second.
            QMetaObject::invokeMethod(this,[this]{
                QMutexLocker lock(&m_mutex);
                if(!m_stopping&&!m_busy&&!m_dispatchScheduled&&m_queue.isEmpty()
                    &&m_durableStatusKnown&&!m_durablePending&&!m_failed)m_retry.start();
            },Qt::QueuedConnection);
        }
    }));
}
void CalculationHistoryWriter::finishCycle(const DurableCycle &cycle){
    {
        QMutexLocker lock(&m_mutex);m_busy=false;
        if(!cycle.result){m_failed=true;++m_failedCycles;m_lastFailureCode=cycle.result.error().diagnosticCode;}
        if(!m_localLossCode.isEmpty()){m_failed=true;m_lastFailureCode=m_localLossCode;}
        m_rejected+=quint64(cycle.rejected.size());m_durablyAccepted+=quint64(cycle.accepted-cycle.released);
        m_retired+=quint64(cycle.retired);m_committed+=quint64(cycle.committed);m_filtered+=quint64(cycle.filtered);
        m_durableStatusKnown=cycle.statusKnown;m_durablePending=cycle.pending;m_durableBytes=cycle.pendingBytes;
        m_oldestDurableAt=cycle.oldestDurableAt;
        for(qsizetype i=cycle.released;i<cycle.removed&&!m_queue.isEmpty();++i)m_bytes-=m_queue.dequeue().bytes;
    }
    for(const auto &rejected:cycle.rejected)
        QMetaObject::invokeMethod(this,[this,rejected]{emit sampleRejected(rejected.sample["projectId"].toString(),rejected.sample["pointId"].toString(),rejected.code);},Qt::QueuedConnection);
}

persistence::DbResult<CalculationHistoryWriter::WritePlan> CalculationHistoryWriter::prepareWrite(
    const QVector<QJsonObject> &records,QJsonObject *timing)
{
    using R=persistence::DbResult<WritePlan>;
    using Points=persistence::mysql::MySqlLogicalPointRepository;
    static_assert(MaximumBatch<=Points::MaximumCalculatedHistoryPointsPerRead);
    static_assert(MaximumBatch<=Producer::MaximumProducerBatch);
    static_assert(Producer::MaximumProducerAdmission<=MaximumRecords);
    struct Batch { QSet<QString> ids; Points::CalculatedHistoryPolicies metadata; };
    QMap<QPair<QString,QString>,Batch> byRevision;
    QVector<history::HistorySample> samples;samples.reserve(records.size());
    for(const auto &record:records){
        const auto value=record["payload"].toObject()["sample"].toObject();history::HistorySample sample;
        if(!history::HistorySampleCodec::fromCalculated(value,&sample))return R::failure({persistence::DbErrorCode::InvalidData,{},"RETENTION_PRODUCER_SAMPLE_INVALID",false});
        byRevision[{sample.identity.projectId,sample.identity.configRevision}].ids.insert(sample.point.pointId);
        samples.append(std::move(sample));
    }
    for(auto it=byRevision.begin();it!=byRevision.end();++it){
        QElapsedTimer lookup;if(timing)lookup.start();
        auto result=m_points->calculatedHistoryPolicies(it.key().first,it.key().second,it->ids);
        if(timing){
            auto &stages=*timing;
            stages["metadataMicros"]=QString::number(stages.value("metadataMicros").toString().toLongLong()+lookup.nsecsElapsed()/1000);
            stages["metadataRevisions"]=stages.value("metadataRevisions").toInt()+1;
            stages["metadataPointIds"]=stages.value("metadataPointIds").toInt()+qint64(it->ids.size());
        }
        if(!result)return R::failure(result.error());
        it->metadata=result.takeValue();
    }
    // Only point metadata is shared. Select and retire every record in the
    // original order, including changes within the same point and timestamp.
    WritePlan plan;plan.records=records;plan.previous=m_previous;
    for(qsizetype i=0;i<samples.size();++i){
        auto &sample=samples[i];const auto &value=*sample.calculated;
        const auto inputId=records[i]["recordId"].toString();const auto key=sample.identity.projectId+QLatin1Char('/')+sample.point.pointId;
        const auto &metadata=byRevision.constFind({sample.identity.projectId,sample.identity.configRevision})->metadata;
        const auto rejected=metadata.rejected.constFind(sample.point.pointId);
        if(rejected!=metadata.rejected.cend()){
            plan.retirements.append({inputId,"rejected",rejected->diagnosticCode});plan.rejected.append({value,rejected->diagnosticCode});continue;
        }
        const auto found=metadata.policies.constFind(sample.point.pointId);
        if(found==metadata.policies.cend()){
            plan.previous.remove(key);plan.retirements.append({inputId,"filtered",{}});continue;
        }
        const auto &policy=*found;const auto previous=plan.previous.constFind(key);
        const bool recordRequired=previous==plan.previous.cend()||previous->policy!=policy
            ||previous->sample.identity.configRevision!=sample.identity.configRevision
            ||previous->sample.calculated->value("executionId")!=value["executionId"]
            ||previous->sample.calculated->value("definitionSha256")!=value["definitionSha256"]
            ||previous->sample.calculated->value("value").isNull()!=value["value"].isNull()
            ||history::historyRecordRequired(previous->sample.point,sample.point,policy);
        if(!recordRequired){plan.retirements.append({inputId,"filtered",{}});continue;}
        plan.retirements.append({inputId,"committed",{}});plan.samples.append(sample);
        if(!plan.previous.contains(key)&&plan.previous.size()>=rules::Calculations::MaximumDefinitions)plan.previous.erase(plan.previous.begin());
        plan.previous.insert(key,{std::move(sample),policy});
    }
    return R::success(std::move(plan));
}

void CalculationHistoryWriter::resetRepositories(){
    m_history.reset();m_points.reset();m_producer.reset();
}

CalculationHistoryWriter::DurableCycle CalculationHistoryWriter::durableCycle(const QVector<QJsonObject> &values,bool seal){
    DurableCycle cycle{unavailable()};
    const auto discardFailed=qScopeGuard([&]{if(!cycle.result)resetRepositories();});
    const bool reportTiming=calculationHistoryTiming().isDebugEnabled();QElapsedTimer clock;clock.start();QJsonObject stages;
    const auto measured=[&](const char *stage,auto operation){
        const auto start=clock.nsecsElapsed();auto result=operation();
        if(reportTiming)stages[QLatin1String(stage)]=QString::number(stages[QLatin1String(stage)].toString().toLongLong()+(clock.nsecsElapsed()-start)/1000);
        return result;
    };
    const auto timingReport=qScopeGuard([&]{
        if(!reportTiming)return;
        stages["totalMicros"]=QString::number(clock.nsecsElapsed()/1000);
        stages["inputRecords"]=qint64(values.size());stages["acceptedRecords"]=qint64(cycle.accepted);
        stages["retiredRecords"]=qint64(cycle.retired);stages["committedRecords"]=qint64(cycle.committed);
        stages["filteredRecords"]=qint64(cycle.filtered);stages["succeeded"]=bool(cycle.result);
        qCDebug(calculationHistoryTiming).noquote()<<"CALCULATION_HISTORY_TIMING"<<QJsonDocument(stages).toJson(QJsonDocument::Compact);
    });
    if(!m_settings.enabled||!m_secrets)return cycle;
    QString password;struct Wipe{QString&p;~Wipe(){p.fill(QChar{});}}wipe{password};
    if(!m_settings.mysql.allowEmptyPassword){auto secret=m_secrets->resolve(m_settings.mysql.passwordSecretRef);if(!secret.succeeded())return cycle;password=QString::fromUtf8(secret.value->bytes());}
    persistence::mysql::MySqlProbeConfig config;config.host=m_settings.mysql.host;config.port=m_settings.mysql.port;config.databaseName=m_settings.mysql.databaseName;config.username=m_settings.mysql.username;config.connectOptions=m_settings.mysql.connectOptions;
    // Idle barriers need only the producer. Open metadata and history sessions
    // lazily and discard all three on any failure, keeping exact retry evidence.
    const auto ensureConnected=[&](auto &slot)->WriteResult{
        if(slot)return WriteResult::success();
        using Repository=typename std::decay_t<decltype(slot)>::element_type;
        auto connected=measured("connectMicros",[&]{return Repository::connect(config,password);});
        if(!connected)return WriteResult::failure(connected.error());
        slot=connected.takeValue();
        if(reportTiming)stages["connectionsOpened"]=stages.value("connectionsOpened").toInt()+1;
        return WriteResult::success();
    };
    if(auto connected=ensureConnected(m_producer);!connected){cycle.result=connected;return cycle;}
    auto &repository=*m_producer;auto begun=measured("beginMicros",[&]{return repository.producerBegin(m_runId);});
    if(!begun){cycle.result=WriteResult::failure(begun.error());return cycle;}
    const auto state=begun.value()["payload"].toObject();cycle.statusKnown=true;
    cycle.pending=state["pendingCount"].toString().toULongLong();cycle.pendingBytes=state["pendingBytes"].toString().toULongLong();
    const auto refreshStatus=[&]{
        const auto current=measured("statusMicros",[&]{return repository.producerState(m_runId);});
        if(!current){cycle.statusKnown=false;return;}
        const auto payload=current.value()["payload"].toObject();cycle.statusKnown=true;
        cycle.pending=payload["pendingCount"].toString().toULongLong();cycle.pendingBytes=payload["pendingBytes"].toString().toULongLong();cycle.more=cycle.pending>0;
        if(cycle.pending){
            const auto oldest=measured("pendingMicros",[&]{return repository.producerPending(1);});
            if(!oldest||oldest.value().isEmpty()){cycle.statusKnown=false;return;}
            cycle.oldestDurableAt=calculatedAt(oldest.value().first()["payload"].toObject()["sample"].toObject());
        }else cycle.oldestDurableAt.reset();
    };
    const auto fail=[&](const persistence::DbError &error){
        cycle.result=WriteResult::failure(error);if(!retryable(error))(void)repository.producerFault(m_runId,error.diagnosticCode);
        refreshStatus();return cycle;
    };
    const auto preparePlan=[&](const QVector<QJsonObject> &records){
        if(auto connected=ensureConnected(m_points);!connected)
            return persistence::DbResult<WritePlan>::failure(connected.error());
        return measured("prepareMicros",[&]{return prepareWrite(records,reportTiming?&stages:nullptr);});
    };
    std::optional<realtime::UtcInstant> retireFloor;
    bool advancedAtRetirement=false;
    const auto finishPlan=[&]() -> WriteResult {
        if(!m_writePlan)return WriteResult::success();
        if(!m_writePlan->appended&&!m_writePlan->samples.isEmpty()){
            if(auto connected=ensureConnected(m_history);!connected)return connected;
            auto appended=measured("appendMicros",[&]{return m_history->appendBatch(m_writePlan->samples);});
            if(!appended){
                if(retryable(appended.error()))return appended; // Keep the exact original batch for unknown commit.
                if(m_writePlan->records.size()>1){
                    // A permanent per-sample error must not discard the other
                    // projects' samples. Retry the first FIFO record alone.
                    const auto first=m_writePlan->records.first();m_writePlan.reset();
                    auto prepared=preparePlan({first});if(!prepared)return WriteResult::failure(prepared.error());
                    m_writePlan=prepared.takeValue();return appended;
                }
                const auto value=m_writePlan->records.first()["payload"].toObject()["sample"].toObject();
                m_writePlan->samples.clear();m_writePlan->previous=m_previous;
                m_writePlan->retirements[0].disposition="rejected";m_writePlan->retirements[0].errorCode=appended.error().diagnosticCode;
                m_writePlan->rejected={{value,appended.error().diagnosticCode}};
            }
        }
        m_writePlan->appended=true;
        QVector<Producer::ProducerRetirement> retirements;retirements.reserve(m_writePlan->retirements.size());
        for(const auto &input:m_writePlan->retirements)retirements.append({input.inputId,input.disposition,input.errorCode});
        const auto retired=measured("retireMicros",[&]{
            if(!retireFloor)return repository.producerRetireBatch(m_runId,retirements);
            auto advanced=repository.producerRetireAndAdvanceIfDrained(m_runId,retirements,*retireFloor);
            if(!advanced)return WriteResult::failure(advanced.error());
            advancedAtRetirement=advanced.value();
            if(reportTiming)stages["advancedAtRetirement"]=advancedAtRetirement;
            return WriteResult::success();
        });
        if(!retired)return retired; // In particular, never rebuild committed as filtered after unknown retirement.
        cycle.retired+=m_writePlan->retirements.size();cycle.rejected+=m_writePlan->rejected;
        for(const auto &input:m_writePlan->retirements){if(input.disposition==u"committed")++cycle.committed;else if(input.disposition==u"filtered")++cycle.filtered;}
        m_previous=std::move(m_writePlan->previous);m_writePlan.reset();return WriteResult::success();
    };
    // Reconcile the exact old plan BEFORE a new barrier can expire its receipts.
    // previousPlanMicros includes its nested append/retire measurements.
    if(m_writePlan){auto finished=measured("previousPlanMicros",finishPlan);if(!finished)return fail(finished.error());}
    QString localLoss;realtime::UtcInstant floor;bool idle=false;
    {
        QMutexLocker lock(&m_mutex);
        localLoss=m_localLossCode;if(localLoss.isEmpty()&&m_clockRegressed)localLoss="CALCULATED_HISTORY_CLOCK_REGRESSED";
        floor=m_minimumAcceptedAt;
        idle=!m_stopping&&m_queue.isEmpty()&&values.isEmpty()&&!seal&&localLoss.isEmpty()
            &&!cycle.pending&&!cycle.pendingBytes&&!cycle.retired&&!m_writePlan&&state["state"]==QJsonValue("running");
    }
    // Dispatch already installed this admission floor on the owner thread.
    // Every concurrent submit must be at or after it. A locked database
    // recheck must also establish an empty durable inbox before advancing.
    if(idle){
        auto advanced=measured("idleAdvanceMicros",[&]{return repository.producerAdvanceIfIdle(m_runId,floor);});
        if(!advanced)return fail(advanced.error());
        if(advanced.value()){cycle.result=WriteResult::success();return cycle;}
    }
    if(!localLoss.isEmpty()){auto fault=repository.producerFault(m_runId,localLoss);if(!fault)return fail(fault.error());}
    else if(values.isEmpty()){auto barrier=measured("barrierEnqueueMicros",[&]{return repository.producerBarrier(m_runId,floor);});if(!barrier)return fail(barrier.error());}
    std::optional<persistence::DbError> enqueueFailure;
    QVector<QJsonObject> confirmedPending;
    if(!values.isEmpty()){
        Producer::ProducerAdmission admission;
        auto enqueued=measured("barrierEnqueueMicros",[&]{return localLoss.isEmpty()
            ?repository.producerBarrierAndEnqueueBatch(m_runId,floor,values,&admission)
            :repository.producerEnqueueBatch(m_runId,values,&admission);});
        if(!enqueued){
            if(enqueued.error().code==persistence::DbErrorCode::CommitResultUnknown)return fail(enqueued.error());
            if(localLoss.isEmpty()&&admissionBoundaryFailure(enqueued.error()))return fail(enqueued.error());
            if(!retryable(enqueued.error())){
                // The batch was rolled back. Identify and retire only its first
                // invalid RAM item, preserving all later samples for another run.
                enqueued=measured("barrierEnqueueMicros",[&]{return localLoss.isEmpty()
                    ?repository.producerBarrierAndEnqueueBatch(m_runId,floor,{values.first()},&admission)
                    :repository.producerEnqueueBatch(m_runId,{values.first()},&admission);});
                if(!enqueued){
                    if(retryable(enqueued.error())||(localLoss.isEmpty()&&admissionBoundaryFailure(enqueued.error())))return fail(enqueued.error());
                    cycle.removed=1;cycle.rejected.append({values.first(),enqueued.error().diagnosticCode});return fail(enqueued.error());
                }
            }else enqueueFailure=enqueued.error(); // A full inbox can still drain below.
        }
        if(enqueued){
            // The committed inbox owns this exact prefix even if the later
            // history write blocks or fails. Never release on an unknown COMMIT.
            cycle.accepted=cycle.removed=cycle.released=enqueued.value().size();
            cycle.pending=admission.pendingCount;cycle.pendingBytes=admission.pendingBytes;
            cycle.more=cycle.pending>0;
            if(admission.entirePendingBatch){
                // This exact ordering was confirmed under the producer lock.
                // Retirement consumes at most the first plan, even if all
                // four groups have already left the in-memory queue.
                confirmedPending=enqueued.takeValue();
                if(confirmedPending.size()>MaximumBatch)confirmedPending.resize(MaximumBatch);
            }
            bool prioritizeAdmission=false;
            {
                QMutexLocker lock(&m_mutex);
                for(qsizetype i=0;i<cycle.released;++i)m_bytes-=m_queue.dequeue().bytes;
                m_durablyAccepted+=quint64(cycle.released);
                m_durablePending=cycle.pending;m_durableBytes=cycle.pendingBytes;m_durableStatusKnown=true;
                if(!confirmedPending.isEmpty())
                    m_oldestDurableAt=calculatedAt(values.first());
                cycle.oldestDurableAt=m_oldestDurableAt;
                // A stalled destination must not strand the next full RAM
                // batch. Bound the priority window so continuous arrivals
                // cannot starve history, including large durable records.
                constexpr auto priorityRows=history::RetentionTaskBudget::ProducerPendingRecords/8;
                constexpr auto priorityBytes=history::RetentionTaskBudget::ProducerPendingBytes/8;
                prioritizeAdmission=!m_stopping&&!seal&&localLoss.isEmpty()&&m_localLossCode.isEmpty()
                    &&state["state"]==QJsonValue("running")&&!cycle.retired
                    &&cycle.accepted>0&&m_queue.size()>=MaximumBatch
                    &&cycle.pending>0&&cycle.pending<priorityRows&&cycle.pendingBytes<priorityBytes;
            }
            if(reportTiming){
                stages["admissionOnly"]=prioritizeAdmission;
                stages["reusedPendingBatch"]=!confirmedPending.isEmpty()&&!prioritizeAdmission&&!cycle.retired;
            }
            if(prioritizeAdmission){cycle.result=WriteResult::success();return cycle;}
        }
    }
    if(!cycle.retired){
        if(confirmedPending.isEmpty()){
            auto pending=measured("pendingMicros",[&]{return repository.producerPending(MaximumBatch);});if(!pending)return fail(pending.error());
            confirmedPending=pending.takeValue();
        }
        if(!confirmedPending.isEmpty()){
            cycle.oldestDurableAt=calculatedAt(confirmedPending.first()["payload"].toObject()["sample"].toObject());
            auto prepared=preparePlan(confirmedPending);if(!prepared)return fail(prepared.error());
            if(!seal&&!enqueueFailure&&localLoss.isEmpty()&&prepared.value().rejected.isEmpty()){
                QMutexLocker lock(&m_mutex);
                if(!m_stopping&&m_queue.isEmpty()&&m_localLossCode.isEmpty())retireFloor=floor;
            }
            m_writePlan=prepared.takeValue();const auto finished=finishPlan();if(!finished)return fail(finished.error());
        }
    }
    if(advancedAtRetirement){
        cycle.pending=cycle.pendingBytes=0;cycle.more=false;
    }else refreshStatus();
    if(!cycle.statusKnown)return fail({persistence::DbErrorCode::Unavailable,{},"RETENTION_PRODUCER_STATUS_UNAVAILABLE",true});
    if(!cycle.pending){
        bool quiet=false;{QMutexLocker lock(&m_mutex);quiet=m_queue.size()==cycle.removed-cycle.released;}
        if(quiet&&!advancedAtRetirement&&!m_writePlan&&localLoss.isEmpty()){
            auto advanced=measured("advanceMicros",[&]{return repository.producerAdvance(m_runId,floor,seal);});if(!advanced)return fail(advanced.error());
        }
        cycle.oldestDurableAt.reset();
    }
    if(!localLoss.isEmpty()||state["state"]==QJsonValue("interrupted")){
        const auto original=state["lastFailureCode"].toString();
        cycle.result=WriteResult::failure({persistence::DbErrorCode::Conflict,{},!localLoss.isEmpty()?localLoss:original.isEmpty()?QStringLiteral("CALCULATED_PRODUCER_PREVIOUS_RUN_UNSEALED"):original,false});
    }else if(enqueueFailure)cycle.result=WriteResult::failure(*enqueueFailure);
    else if(!cycle.rejected.isEmpty())cycle.result=WriteResult::failure({persistence::DbErrorCode::Conflict,{},cycle.rejected.first().code,false});
    else cycle.result=WriteResult::success();
    return cycle;
}

void CalculationHistoryWriter::resume(){
    {QMutexLocker lock(&m_mutex);if(m_busy)return;if(m_stopping)m_runId=QUuid::createUuid().toString(QUuid::WithoutBraces);m_stopping=false;}
    m_retry.start();scheduleDispatch();
}
void CalculationHistoryWriter::stop(){
    m_collect.stop();
    m_retry.stop();
    {
        QMutexLocker lock(&m_mutex);
        if(m_stopping)return;
        m_stopping=true;
        // An active job already has its own barrier. Never move that floor
        // while an admission or its exact retry can still be in progress.
        if(!m_writer&&!m_busy)setAdmissionFloorLocked();
    }
    if(!m_writer){
        m_pool.start(QRunnable::create([this]{
            const auto release=qScopeGuard([this]{resetRepositories();});
            // The fixed existing RAM + durable capacities bound stop work.
            constexpr qsizetype attempts=MaximumRecords+qsizetype(history::RetentionTaskBudget::ProducerPendingRecords)+2;
            bool retried=false;
            for(qsizetype i=0;i<attempts;++i){
                QVector<QJsonObject> next;{QMutexLocker lock(&m_mutex);const auto count=qMin(MaximumBatch,m_queue.size());for(qsizetype j=0;j<count;++j)next.append(m_queue[j].value);}
                const auto cycle=durableCycle(next);finishCycle(cycle);
                bool empty=false;{QMutexLocker lock(&m_mutex);empty=m_queue.isEmpty();}
                if(empty&&cycle.statusKnown&&!cycle.pending&&!m_writePlan)break;
                if(!cycle.accepted&&!cycle.retired&&!cycle.removed){
                    // One retry on the same charged prefix, including a
                    // lost COMMIT reply. No input may be skipped for sealing.
                    if(!retried&&!cycle.result&&retryable(cycle.result.error())){
                        retried=true;
                        continue;
                    }
                    break;
                }
            }
            {QMutexLocker lock(&m_mutex);if(!m_queue.isEmpty()||m_writePlan)return;}
            const auto final=durableCycle({},true);finishCycle(final);
        }));
    }
    m_pool.waitForDone();
    QMutexLocker lock(&m_mutex);
    if(!m_queue.isEmpty()||(!m_writer&&(!m_durableStatusKnown||m_durablePending||m_writePlan))){m_failed=true;m_lastFailureCode="CALCULATED_HISTORY_STOPPED_WITH_PENDING";}
}

bool CalculationHistoryWriter::pointAckPressure(bool held) const
{
    // Calculated outputs may still be generated after we withhold a point
    // acknowledgement. Reserve half the RAM budget for this asynchronous tail.
    QMutexLocker lock(&m_mutex);
    const auto busy = [held](qsizetype used, qsizetype limit) {
        return held ? used > limit / 4 : used >= limit / 2;
    };
    return m_stopping || busy(m_queue.size(), MaximumRecords) || busy(m_bytes, MaximumBytes);
}

bool CalculationHistoryWriter::healthy()const{QMutexLocker lock(&m_mutex);return !m_stopping&&!m_failed&&!m_rejected;}
QString CalculationHistoryWriter::lastFailureCode()const{QMutexLocker lock(&m_mutex);return m_lastFailureCode;}
quint64 CalculationHistoryWriter::rejectedCount()const{QMutexLocker lock(&m_mutex);return m_rejected;}
QJsonObject CalculationHistoryWriter::statistics()const{
    QMutexLocker lock(&m_mutex);qint64 oldest=m_oldestDurableAt?ageMilliseconds(*m_oldestDurableAt):0;
    if(!m_queue.isEmpty())oldest=qMax(oldest,ageMilliseconds(calculatedAt(m_queue.head().value)));
    return {{"ramPending",QString::number(m_queue.size())},{"ramBytes",QString::number(m_bytes)},
        {"durablePending",QString::number(m_durablePending)},{"durableBytes",QString::number(m_durableBytes)},
        {"durableStatusKnown",m_durableStatusKnown},{"accepted",QString::number(m_accepted)},
        {"durablyAccepted",QString::number(m_durablyAccepted)},{"retired",QString::number(m_retired)},
        {"committed",QString::number(m_committed)},{"filtered",QString::number(m_filtered)},
        {"rejected",QString::number(m_rejected)},{"failedCycles",QString::number(m_failedCycles)},
        {"oldestPendingMilliseconds",QString::number(oldest)},{"busy",m_busy}};
}
}
