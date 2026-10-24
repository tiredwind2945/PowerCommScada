#include "powercommscada/rules/Calculation.h"
#include "powercommscada/app/CalculationHistoryWriter.h"
#include "powercommscada/persistence/mysql/MySqlHistorySampleRepository.h"
#include "powercommscada/persistence/mysql/MySqlLogicalPointRepository.h"
#include <QJsonDocument>
#include <QMutexLocker>
#include <QRunnable>
#include <QUuid>
#include <QDateTime>
#include <QThread>
#include "powercommscada/persistence/mysql/MySqlRetentionTaskRepository.h"
namespace powercommscada::app {
namespace {
using WriteResult=persistence::DbResult<void>;
WriteResult unavailable(){return WriteResult::failure({persistence::DbErrorCode::Unavailable,{},"CALCULATED_HISTORY_UNAVAILABLE",true});}
bool retryable(const persistence::DbError &error){
    return error.retryable||error.code==persistence::DbErrorCode::Unavailable
        ||error.code==persistence::DbErrorCode::Timeout||error.code==persistence::DbErrorCode::CommitResultUnknown;
}
}

CalculationHistoryWriter::CalculationHistoryWriter(AppConfig::IdentitySettings settings,std::shared_ptr<const ISecretProvider> secrets,QObject *parent,Writer writer)
    :QObject(parent),m_settings(std::move(settings)),m_secrets(std::move(secrets)),m_writer(std::move(writer)),m_runId(QUuid::createUuid().toString(QUuid::WithoutBraces)) {
    m_pool.setMaxThreadCount(1);m_pool.setExpiryTimeout(-1);m_retry.setInterval(1000);
    connect(&m_retry,&QTimer::timeout,this,&CalculationHistoryWriter::dispatch);m_retry.start();
}
CalculationHistoryWriter::~CalculationHistoryWriter(){stop();}
bool CalculationHistoryWriter::submit(QJsonObject value){
    if(QThread::currentThread()!=thread()){QMutexLocker lock(&m_mutex);++m_rejected;m_failed=true;if(m_localLossCode.isEmpty())m_localLossCode="CALCULATED_HISTORY_WRONG_THREAD";m_lastFailureCode=m_localLossCode;return false;}
    history::HistorySample sample;const auto size=QJsonDocument(value).toJson(QJsonDocument::Compact).size();
    if(!history::HistorySampleCodec::fromCalculated(value,&sample)){QMutexLocker lock(&m_mutex);++m_rejected;m_failed=true;if(m_localLossCode.isEmpty())m_localLossCode="CALCULATED_HISTORY_SAMPLE_INVALID";m_lastFailureCode=m_localLossCode;return false;}
    {QMutexLocker lock(&m_mutex);if(m_stopping||std::tie(sample.point.receivedTime.seconds,sample.point.receivedTime.nanos)<std::tie(m_minimumAcceptedAt.seconds,m_minimumAcceptedAt.nanos)||m_queue.size()>=MaximumRecords||size>MaximumBytes-m_bytes){++m_rejected;m_failed=true;if(m_localLossCode.isEmpty())m_localLossCode=m_stopping?"CALCULATED_HISTORY_SUBMIT_WHILE_STOPPED":std::tie(sample.point.receivedTime.seconds,sample.point.receivedTime.nanos)<std::tie(m_minimumAcceptedAt.seconds,m_minimumAcceptedAt.nanos)?"CALCULATED_HISTORY_TIME_BEFORE_BARRIER":"CALCULATED_HISTORY_RAM_CAPACITY";m_lastFailureCode=m_localLossCode;return false;}
        m_queue.enqueue(std::move(value));m_bytes+=size;}
    dispatch();return true;
}
void CalculationHistoryWriter::dispatch(){
    std::optional<QJsonObject> next;{QMutexLocker lock(&m_mutex);if(m_stopping||m_busy||(m_writer&&m_queue.isEmpty()))return;
        // The ordered QObject thread freezes the oldest RAM value's time.
        // Values produced later in the same whole-graph emission may share it.
        // Only an empty-queue barrier can use wall time; a worker never does.
        if(!m_writer){realtime::UtcInstant safe;if(m_queue.isEmpty()){const auto now=QDateTime::currentDateTimeUtc();safe={now.toSecsSinceEpoch(),quint32(now.time().msec()*1000000)};}else{const auto at=m_queue.head()["calculatedAt"].toObject();safe={at["seconds"].toString().toLongLong(),quint32(at["nanos"].toInt())};}if(std::tie(safe.seconds,safe.nanos)<std::tie(m_minimumAcceptedAt.seconds,m_minimumAcceptedAt.nanos)){m_clockRegressed=true;m_failed=true;m_lastFailureCode="CALCULATED_HISTORY_CLOCK_REGRESSED";}else m_minimumAcceptedAt=safe;}
        m_busy=true;if(!m_queue.isEmpty())next=m_queue.head();}
    m_pool.start(QRunnable::create([this,next]{
        if(!m_writer){const auto cycle=durableCycle(next);const bool permanent=!cycle.rejected.isEmpty();
            {QMutexLocker lock(&m_mutex);m_busy=false;m_failed=!cycle.result||!m_localLossCode.isEmpty();if(!m_localLossCode.isEmpty())m_lastFailureCode=m_localLossCode;else if(!cycle.result)m_lastFailureCode=cycle.result.error().diagnosticCode;if(permanent)++m_rejected;if(cycle.accepted&&next&&!m_queue.isEmpty()){m_bytes-=QJsonDocument(m_queue.dequeue()).toJson(QJsonDocument::Compact).size();}}
            if(permanent)QMetaObject::invokeMethod(this,[this,value=cycle.rejected,code=cycle.result.error().diagnosticCode]{emit sampleRejected(value["projectId"].toString(),value["pointId"].toString(),code);},Qt::QueuedConnection);
            if(cycle.accepted)QMetaObject::invokeMethod(this,&CalculationHistoryWriter::dispatch,Qt::QueuedConnection);return;
        }
        const auto result=m_writer(*next);const bool permanent=!result&&!retryable(result.error());const bool retired=bool(result)||permanent;
        {QMutexLocker lock(&m_mutex);m_busy=false;m_failed=!result;if(!result)m_lastFailureCode=result.error().diagnosticCode;if(permanent)++m_rejected;if(retired&&!m_queue.isEmpty()){m_bytes-=QJsonDocument(m_queue.dequeue()).toJson(QJsonDocument::Compact).size();}}
        if(permanent)QMetaObject::invokeMethod(this,[this,value=*next,code=result.error().diagnosticCode]{emit sampleRejected(value["projectId"].toString(),value["pointId"].toString(),code);},Qt::QueuedConnection);
        if(retired)QMetaObject::invokeMethod(this,&CalculationHistoryWriter::dispatch,Qt::QueuedConnection);
    }));
}
CalculationHistoryWriter::DurableCycle CalculationHistoryWriter::durableCycle(const std::optional<QJsonObject> &value,bool seal){
    DurableCycle cycle{unavailable(),false,{}};if(!m_settings.enabled||!m_secrets)return cycle;QString password;struct Wipe{QString&p;~Wipe(){p.fill(QChar{});}}wipe{password};if(!m_settings.mysql.allowEmptyPassword){auto secret=m_secrets->resolve(m_settings.mysql.passwordSecretRef);if(!secret.succeeded())return cycle;password=QString::fromUtf8(secret.value->bytes());}
    persistence::mysql::MySqlProbeConfig config;config.host=m_settings.mysql.host;config.port=m_settings.mysql.port;config.databaseName=m_settings.mysql.databaseName;config.username=m_settings.mysql.username;config.connectOptions=m_settings.mysql.connectOptions;
    auto connected=persistence::mysql::MySqlRetentionTaskRepository::connect(config,password);if(!connected){cycle.result=WriteResult::failure(connected.error());return cycle;}auto &repository=*connected.value();auto begun=repository.producerBegin(m_runId);if(!begun){cycle.result=WriteResult::failure(begun.error());return cycle;}
    const auto rememberPermanent=[&](const persistence::DbError &failure){if(!retryable(failure))(void)repository.producerFault(m_runId,failure.diagnosticCode);};
    QString localLoss;{QMutexLocker lock(&m_mutex);localLoss=m_localLossCode;if(localLoss.isEmpty()&&m_clockRegressed)localLoss="CALCULATED_HISTORY_CLOCK_REGRESSED";}if(!localLoss.isEmpty()){const auto fault=repository.producerFault(m_runId,localLoss);if(!fault){cycle.result=fault;return cycle;}}

    if(localLoss.isEmpty()){realtime::UtcInstant floor;{QMutexLocker lock(&m_mutex);floor=m_minimumAcceptedAt;}const auto barrier=repository.producerBarrier(m_runId,floor);if(!barrier){rememberPermanent(barrier.error());cycle.result=barrier;return cycle;}}
    std::optional<persistence::DbError> enqueueFailure;
    if(value){auto enqueued=repository.producerEnqueue(m_runId,*value);if(!enqueued){cycle.result=WriteResult::failure(enqueued.error());if(!retryable(enqueued.error())){repository.producerFault(m_runId,enqueued.error().diagnosticCode);cycle.rejected=*value;cycle.accepted=true;return cycle;}enqueueFailure=enqueued.error();}else cycle.accepted=true;}
    auto pending=repository.producerPending(1);if(!pending){rememberPermanent(pending.error());cycle.result=WriteResult::failure(pending.error());return cycle;}
    if(!pending.value().isEmpty()){const auto record=pending.value().first();const auto sample=record["payload"].toObject()["sample"].toObject();const auto written=write(sample);if(!written&&retryable(written.error())){cycle.result=written;return cycle;}const auto retired=repository.producerRetire(m_runId,record["recordId"].toString(),written?(m_lastWriteFiltered?u"filtered":u"committed"):u"rejected",written?QString{}:written.error().diagnosticCode);if(!retired){rememberPermanent(retired.error());cycle.result=retired;return cycle;}if(!written){cycle.result=written;cycle.rejected=sample;return cycle;}}
    auto remaining=repository.producerPending(1);if(!remaining){rememberPermanent(remaining.error());cycle.result=WriteResult::failure(remaining.error());return cycle;}if(remaining.value().isEmpty()){
        realtime::UtcInstant watermark;bool quiet=false;{QMutexLocker lock(&m_mutex);quiet=m_queue.isEmpty()||(cycle.accepted&&value&&m_queue.size()==1);if(quiet)watermark=m_minimumAcceptedAt;}
        if(quiet&&localLoss.isEmpty()){auto advanced=repository.producerAdvance(m_runId,watermark,seal);if(!advanced){rememberPermanent(advanced.error());cycle.result=advanced;return cycle;}}
    }
    if(!localLoss.isEmpty()||begun.value()["payload"].toObject()["state"]==QJsonValue("interrupted")){const auto original=begun.value()["payload"].toObject()["lastFailureCode"].toString();cycle.result=WriteResult::failure({persistence::DbErrorCode::Conflict,{},!localLoss.isEmpty()?localLoss:original.isEmpty()?QStringLiteral("CALCULATED_PRODUCER_PREVIOUS_RUN_UNSEALED"):original,false});return cycle;}cycle.result=enqueueFailure?WriteResult::failure(*enqueueFailure):WriteResult::success();return cycle;
}

persistence::DbResult<void> CalculationHistoryWriter::write(const QJsonObject &value){
    m_lastWriteFiltered=false;history::HistorySample sample;if(!history::HistorySampleCodec::fromCalculated(value,&sample)||!m_settings.enabled||!m_secrets)return unavailable();
    QString password;struct Wipe {QString &p;~Wipe(){p.fill(QChar{});}} wipe{password};
    if(!m_settings.mysql.allowEmptyPassword){auto secret=m_secrets->resolve(m_settings.mysql.passwordSecretRef);if(!secret.succeeded())return unavailable();password=QString::fromUtf8(secret.value->bytes());}
    persistence::mysql::MySqlProbeConfig config;config.host=m_settings.mysql.host;config.port=m_settings.mysql.port;config.databaseName=m_settings.mysql.databaseName;config.username=m_settings.mysql.username;config.connectOptions=m_settings.mysql.connectOptions;
    auto points=persistence::mysql::MySqlLogicalPointRepository::connect(config,password);if(!points)return WriteResult::failure(points.error());
    const auto metadata=points.value()->find(sample.identity.configRevision,sample.point.pointId);if(!metadata)return WriteResult::failure(metadata.error());
    if(!metadata.value()||!metadata.value()->historyPolicy||metadata.value()->historyPolicy->inputSource!=history::HistoryInputSource::Realtime){m_previous.remove(sample.identity.projectId+QLatin1Char('/')+sample.point.pointId);m_lastWriteFiltered=true;return WriteResult::success();}
    const auto policy=*metadata.value()->historyPolicy;const auto key=sample.identity.projectId+QLatin1Char('/')+sample.point.pointId;
    const auto previous=m_previous.constFind(key);
    const bool record=previous==m_previous.cend()||previous->policy!=policy
        ||previous->sample.identity.configRevision!=sample.identity.configRevision
        ||previous->sample.calculated->value("executionId")!=value["executionId"]
        ||previous->sample.calculated->value("definitionSha256")!=value["definitionSha256"]
        ||previous->sample.calculated->value("value").isNull()!=value["value"].isNull()
        ||history::historyRecordRequired(previous->sample.point,sample.point,policy);
    if(!record){m_lastWriteFiltered=true;return WriteResult::success();}
    auto repository=persistence::mysql::MySqlHistorySampleRepository::connect(config,password);if(!repository)return WriteResult::failure(repository.error());
    const auto appended=repository.value()->appendBatch({sample});if(!appended)return WriteResult::failure(appended.error());
    if(!m_previous.contains(key)&&m_previous.size()>=rules::Calculations::MaximumDefinitions)m_previous.erase(m_previous.begin());
    m_previous.insert(key,{std::move(sample),policy});return WriteResult::success();
}
void CalculationHistoryWriter::resume(){{QMutexLocker lock(&m_mutex);if(m_busy)return;if(m_stopping)m_runId=QUuid::createUuid().toString(QUuid::WithoutBraces);m_stopping=false;}m_retry.start();}
void CalculationHistoryWriter::stop(){m_retry.stop();{QMutexLocker lock(&m_mutex);m_stopping=true;}m_pool.waitForDone();
    if(!m_writer){m_pool.start(QRunnable::create([this]{for(qsizetype i=0;i<MaximumRecords;++i){std::optional<QJsonObject> next;{QMutexLocker lock(&m_mutex);if(!m_queue.isEmpty())next=m_queue.head();}if(!next)break;const auto cycle=durableCycle(next);{QMutexLocker lock(&m_mutex);if(cycle.accepted&&!m_queue.isEmpty()){m_bytes-=QJsonDocument(m_queue.dequeue()).toJson(QJsonDocument::Compact).size();}if(!cycle.result){m_failed=true;m_lastFailureCode=cycle.result.error().diagnosticCode;}if(!cycle.accepted)break;}}const auto final=durableCycle({},true);if(!final.result){QMutexLocker lock(&m_mutex);m_failed=true;m_lastFailureCode=final.result.error().diagnosticCode;}}));m_pool.waitForDone();}
    QMutexLocker lock(&m_mutex);if(!m_queue.isEmpty()){m_failed=true;m_lastFailureCode="CALCULATED_HISTORY_STOPPED_WITH_PENDING";}
}

bool CalculationHistoryWriter::healthy()const{QMutexLocker lock(&m_mutex);return !m_stopping&&!m_failed&&!m_rejected;}
QString CalculationHistoryWriter::lastFailureCode()const{QMutexLocker lock(&m_mutex);return m_lastFailureCode;}
quint64 CalculationHistoryWriter::rejectedCount()const{QMutexLocker lock(&m_mutex);return m_rejected;}
}
