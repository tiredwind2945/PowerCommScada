#include "powercommscada/app/CalculationRuntime.h"
#include "powercommscada/realtime/PointStateJson.h"
#include <QFutureWatcher>
#include <QPromise>
#include <QRunnable>
#include <QJsonArray>
#include <QJsonDocument>
#include <QCryptographicHash>
#include <QSet>
#include <algorithm>
#include <QUuid>

namespace powercommscada::app {
namespace {
using LoadResult=persistence::DbResult<QVector<rules::CalculationConfiguration>>;
bool sameCoverage(const realtime::PointPartitionView &a,const realtime::PointPartitionView &b) {
    if(!a||!b)return false;
    const auto &x=a.identity();const auto &y=b.identity();
    return x.projectId==y.projectId&&x.nodeId==y.nodeId&&x.instanceId==y.instanceId
        &&x.configRevision==y.configRevision&&x.streamId==y.streamId
        &&a.sessionEpoch()==b.sessionEpoch()&&a.snapshotId()==b.snapshotId()
        &&a.catalogDigest()==b.catalogDigest();
}
bool closesExecution(const realtime::PointEvidenceChange &change) {
    return change.kind!=realtime::PointEvidenceKind::Observation
        ||(change.observation&&(change.observation->quality.validity!=realtime::Validity::Good
            ||change.observation->quality.freshness!=realtime::Freshness::Fresh));
}
qsizetype batchBytes(const realtime::PointPartitionBatch &batch) {
    // Charge a conservative fixed object overhead and every owned UTF-16 string.
    // Keep the charge until the complete FIFO batch has drained.
    qsizetype bytes=512;
    for(const auto *text:{&batch.identity.projectId,&batch.identity.nodeId,&batch.identity.instanceId,
                         &batch.identity.configRevision,&batch.identity.streamId})bytes+=text->size()*2;
    for(const auto &update:batch.updates){
        bytes+=512+(update.point.pointId.size()+update.point.bindingId.size()+update.point.channelId.size())*2;
        if(update.point.quality.raw)bytes+=update.point.quality.raw->protocol.size()*2;
        if(const auto value=std::get_if<QString>(&update.point.value))bytes+=value->size()*2;
        if(const auto value=std::get_if<realtime::EnumerationValue>(&update.point.value))bytes+=value->code.size()*2;
        if(bytes>16*1024*1024)return bytes;
    }
    return bytes;
}
realtime::UtcInstant utcNow() {
    const auto ms=QDateTime::currentMSecsSinceEpoch();return {ms/1000,quint32((ms%1000)*1000000)};
}
}
QJsonObject calculatedPointSummaryJson(const CalculatedPointView &view) {
    const auto &result=view.result;
    // Reuse only the typed value/quality encoder; acquisition identifiers are
    // never emitted for a central calculation.
    realtime::PointState temporary;temporary.pointId=result.pointId;
    temporary.quality=result.quality;temporary.receivedTime=result.calculatedAt;
    if(result.value)temporary.value=*result.value;
    const auto encoded=pointStateJson(temporary);
    return {{"schemaVersion",1},{"sourceKind","calculated"},{"projectId",view.projectId},
        {"configRevision",view.revisionId},{"pointId",result.pointId},{"definitionSha256",result.definitionSha256},
        {"executionId",view.executionId},{"sequence",QString::number(view.sequence)},
        {"availability",result.succeeded()?QStringLiteral("current"):QStringLiteral("unavailable")},
        {"value",result.value?encoded["value"]:QJsonValue::Null},{"quality",encoded["quality"]},
        {"sourceTime",QJsonValue::Null},{"calculatedAt",encoded["receivedTime"]},{"errorCode",result.errorCode}};
}
QJsonObject calculatedPointJson(const CalculatedPointView &view) {
    const auto &result=view.result;
    QJsonArray dependencies;for(const auto &id:result.dependencies)if(id!=result.pointId)dependencies.append(id);
    QJsonArray inputs;
    auto ids=result.evidence.keys();std::sort(ids.begin(),ids.end());
    for(const auto &id:ids){const auto &sample=result.evidence[id];
        realtime::PointState raw;raw.value=sample.value;raw.quality=sample.quality;raw.sourceTime=sample.sourceTime;raw.receivedTime=sample.receivedTime;
        const auto original=pointStateJson(raw);
        inputs.append(QJsonObject{
        {"pointId",id},{"nodeId",sample.nodeId},{"streamId",sample.streamId},
        {"sourceGeneration",QString::number(sample.sourceGeneration)},
        {"evidenceKind",sample.snapshotBoundary?QStringLiteral("snapshotBoundary"):QStringLiteral("increment")},
        {sample.snapshotBoundary?QStringLiteral("nextSequence"):QStringLiteral("sequence"),QString::number(sample.sequence)},
        {"value",original["value"]},{"quality",original["quality"]},{"sourceTime",original["sourceTime"]},{"receivedTime",original["receivedTime"]}});}
    auto summary=calculatedPointSummaryJson(view);summary.insert("dependencies",dependencies);summary.insert("evidence",inputs);return summary;
}
CalculationRuntime::CalculationRuntime(Reader reader,Admission admit,Loader loader,QObject *parent)
    :QObject(parent),m_reader(std::move(reader)),m_admit(std::move(admit)),m_loader(std::move(loader)) {
    Q_ASSERT(m_loader);
    m_pool.setMaxThreadCount(1);m_pool.setExpiryTimeout(-1);m_reloadTimer.setInterval(1000);m_expiryTimer.setInterval(50);
    connect(&m_reloadTimer,&QTimer::timeout,this,&CalculationRuntime::reload);
    connect(&m_expiryTimer,&QTimer::timeout,this,[this]{if(!m_running||!m_loaded)return;
        refreshBaselines();});
}
CalculationRuntime::~CalculationRuntime(){stop();m_pool.waitForDone();}
void CalculationRuntime::start(){if(m_running)return;m_running=true;m_loaded=false;m_overflow=false;++m_generation;
    m_executionId=QUuid::createUuid().toString(QUuid::WithoutBraces);m_sequences.clear();
    m_clock.start();m_reloadTimer.start();m_expiryTimer.start();reload();}
void CalculationRuntime::invalidate(QStringView projectId){
    for(qsizetype i=m_pending.size();i>0;--i)if(projectId.isEmpty()||m_pending[i-1].batch.identity.projectId==projectId){m_pendingUpdates-=m_pending[i-1].remaining();m_pendingBytes-=m_pending[i-1].bytes;m_pending.removeAt(i-1);}
    for(auto it=m_executionFences.begin();it!=m_executionFences.end();++it)if(projectId.isEmpty()||it.key()==projectId)it.value()->store(false);
    for (auto project=m_outputExecutions.begin();project!=m_outputExecutions.end();++project)
        if(projectId.isEmpty()||project.key()==projectId)
            for(const auto &execution:project.value())if(execution.fence)execution.fence->store(false);
    if(projectId.isEmpty()){m_coverage.clear();m_pendingBoundaries.clear();m_outputExecutions.clear();m_executionFences.clear();m_resultBoundaries.clear();m_baselineOutputs.clear();m_inputs.clear();m_results.clear();m_baselines.clear();m_baselineNext.clear();}
    else{m_coverage.remove(projectId.toString());m_pendingBoundaries.remove(projectId.toString());m_resultBoundaries.remove(projectId.toString());m_baselineOutputs.remove(projectId.toString());m_outputExecutions.remove(projectId.toString());m_executionFences.remove(projectId.toString());m_inputs.remove(projectId.toString());m_results.remove(projectId.toString());
        for(auto it=m_baselines.begin();it!=m_baselines.end();)if(it.key().startsWith(projectId.toString()+QLatin1Char('/'))){m_baselineNext.remove(it.key());it=m_baselines.erase(it);}else ++it;}
}
std::function<bool()> CalculationRuntime::executionGuard(QStringView projectId,QStringView revisionId,QStringView executionId,QStringView pointId)const{
    const auto config=m_configs.constFind(projectId.toString());
    const auto projectFence=m_executionFences.value(projectId.toString());
    if(!m_running||!projectFence||config==m_configs.cend()||config->revisionId!=revisionId)
        return []{return false;};
    const auto outputs=m_outputExecutions.constFind(projectId.toString());
    if(outputs==m_outputExecutions.cend())return []{return false;};
    std::shared_ptr<std::atomic_bool> outputFence;
    if(!pointId.isEmpty()){
        const auto output=outputs->constFind(pointId.toString());
        if(output!=outputs->cend()&&output->id==executionId)outputFence=output->fence;
    }else{
        // Compatibility for callers holding only the unique execution identity.
        for(const auto &output:*outputs)if(output.id==executionId){outputFence=output.fence;break;}
    }
    if(!outputFence)return []{return false;};
    return [projectFence,outputFence]{return projectFence->load()&&outputFence->load();};
}
void CalculationRuntime::resetOutputs(const QString &project,const QSet<QString> &outputs){
    auto &executions=m_outputExecutions[project];
    for(const auto &id:outputs){
        auto &execution=executions[id];
        if(execution.fence)execution.fence->store(false);
        execution={QUuid::createUuid().toString(QUuid::WithoutBraces),std::make_shared<std::atomic_bool>(m_pendingBoundaries.value(project).value(id)==0)};
        m_baselineOutputs[project].insert(id);
    }
}
void CalculationRuntime::stop(){invalidate();m_running=false;m_loaded=false;++m_generation;m_reloadTimer.stop();m_expiryTimer.stop();
    m_pending.clear();m_pendingUpdates=0;m_pendingBytes=0;m_dependencies.clear();m_inputs.clear();m_results.clear();m_baselines.clear();m_baselineNext.clear();
    if(m_workerStateUsed)m_pool.start([loader=m_loader]{loader.resetWorkerState();});
    m_pool.waitForDone();m_workerStateUsed=false;m_loading=false;
}
void CalculationRuntime::reload(){
    if(!m_running||m_loading)return;m_loading=true;const auto generation=m_generation;
    auto promise=std::make_shared<QPromise<LoadResult>>();promise->start();
    auto *watcher=new QFutureWatcher<LoadResult>(this);
    connect(watcher,&QFutureWatcher<LoadResult>::finished,this,[this,watcher,generation]{
        auto loaded=watcher->result();watcher->deleteLater();
        if(!m_running||generation!=m_generation)return;m_loading=false;
        if(!loaded){m_loaded=false;invalidate();return;}
        QHash<QString,rules::CalculationConfiguration> next;
        QHash<QString,rules::CalculationPlan> plans;
        QHash<QString,QByteArray> digests;
        QHash<QString,QHash<QString,QSet<QString>>> dependencies;qsizetype definitionCount=0;
        for(const auto &config:loaded.value()) {
            const auto encoded=rules::Calculations::encode(config);
            if(encoded.isEmpty()||next.contains(config.projectId)
                || (definitionCount+=config.definitions.size())>rules::Calculations::MaximumDefinitions){m_loaded=false;invalidate();return;}
            const auto digest=QCryptographicHash::hash(encoded,QCryptographicHash::Sha256);
            if(m_configDigests.value(config.projectId)==digest&&m_plans.contains(config.projectId))
                plans.insert(config.projectId,m_plans.value(config.projectId));
            else {
                const auto plan=rules::Calculations::prepare(config);
                if(!plan){m_loaded=false;invalidate();return;}
                plans.insert(config.projectId,*plan);
            }
            next.insert(config.projectId,config);digests.insert(config.projectId,digest);
            for(const auto &definition:config.definitions)for(const auto &input:definition.inputs)
                if(!input.nodeId.isEmpty())dependencies[config.projectId][input.nodeId].insert(input.pointId);
        }
        for(auto it=m_configs.cbegin();it!=m_configs.cend();++it)
            if(!next.contains(it.key())||digests.value(it.key())!=m_configDigests.value(it.key())){
                invalidate(it.key());
                for(auto key=m_baselines.begin();key!=m_baselines.end();)
                    if(key.key().startsWith(it.key()+QLatin1Char('/')))key=m_baselines.erase(key);else ++key;}
        m_configs=std::move(next);m_plans=std::move(plans);m_configDigests=std::move(digests);m_dependencies=std::move(dependencies);m_loaded=true;
        for(auto it=m_configs.cbegin();it!=m_configs.cend();++it)if(!m_executionFences.contains(it.key())){
            m_executionFences.insert(it.key(),std::make_shared<std::atomic_bool>(true));
            QSet<QString> outputs;for(const auto &definition:it->definitions)outputs.insert(definition.pointId);
            resetOutputs(it.key(),outputs);}
        refreshBaselines();
    });
    watcher->setFuture(promise->future());
    m_workerStateUsed=true;
    m_pool.start(QRunnable::create([promise,loader=m_loader]{promise->addResult(loader());promise->finish();}));
}
bool CalculationRuntime::refreshInput(const rules::CalculationConfiguration &config,const QString &node,
    const QString &pointId,const realtime::PointPartitionView &snapshot,qint64 acceptedAt){
    const bool current=snapshot&&snapshot.availability()==realtime::PartitionAvailability::Current
        &&!snapshot.sequenceExhausted()
        &&snapshot.identity().projectId==config.projectId&&snapshot.identity().nodeId==node
        &&snapshot.identity().configRevision==config.revisionId;
    const auto key=config.projectId+QLatin1Char('/')+node+QLatin1Char('/')+pointId;
    auto found=current?snapshot.point(pointId):std::nullopt;
    if(found&&(!found->sourceGeneration
        ||snapshot.sourceGenerations().value(found->bindingId)!=found->sourceGeneration))found.reset();
    const auto identity=found?snapshot.identity().instanceId+QLatin1Char('/')+snapshot.identity().streamId
        +QLatin1Char('/')+QString::number(snapshot.sessionEpoch())+QLatin1Char('/')+snapshot.snapshotId()
        +QLatin1Char('/')+found->bindingId+QLatin1Char('/')+found->channelId
        +QLatin1Char('/')+QString::number(found->sourceGeneration)
        +QLatin1Char('/')+QString::number(snapshot.evidence(pointId)->baselineSequence):QStringLiteral("missing");
    if(m_baselines.contains(key)&&m_baselines.value(key)==identity)return false;
    m_baselines[key]=identity;
    if(!found){m_inputs[config.projectId].remove(pointId);m_baselineNext.remove(key);return true;}
    m_baselineNext[key]=snapshot.nextSequence();
    m_inputs[config.projectId].insert(pointId,{found->value,found->quality,config.revisionId,node,
        snapshot.identity().streamId,found->sourceGeneration,snapshot.nextSequence(),acceptedAt,true,
        found->sourceTime,found->receivedTime,true});
    return true;
}
void CalculationRuntime::refreshBaselines(){
    if(m_overflow)return;
    for(auto it=m_configs.cbegin();it!=m_configs.cend();++it){
        const auto &config=it.value();
        if(!m_executionFences.contains(config.projectId))continue;
        if(!m_admit||!m_admit(config.projectId,config.revisionId)){
            m_inputs.remove(config.projectId);m_results.remove(config.projectId);
            if(const auto fence=m_executionFences.value(config.projectId))fence->store(false);
            for(auto key=m_baselines.begin();key!=m_baselines.end();)
                if(key.key().startsWith(config.projectId+QLatin1Char('/'))){m_baselineNext.remove(key.key());key=m_baselines.erase(key);}else ++key;
            continue;
        }
        const auto oldProjectFence=m_executionFences.value(config.projectId);
        if(!oldProjectFence||!oldProjectFence->load()){
            m_executionFences.insert(config.projectId,std::make_shared<std::atomic_bool>(true));
            QSet<QString> outputs;for(const auto &definition:config.definitions)outputs.insert(definition.pointId);
            resetOutputs(config.projectId,outputs);
        }
        QSet<realtime::PointDependencySource> changed;
        const auto dependencies=m_dependencies.constFind(config.projectId);
        if(dependencies==m_dependencies.cend())continue;
        for(auto node=dependencies->cbegin();node!=dependencies->cend();++node){
            auto snapshot=m_reader?m_reader(node.key(),config.projectId):nullptr;
            const auto coverage=m_coverage.value(config.projectId).value(node.key());
            if(coverage.consumed){
                const auto consumed=coverage.consumed->readView();
                // Latest values may already include many queued lifecycle
                // records. Only the consumed prefix is a calculation baseline.
                snapshot=sameCoverage(snapshot,consumed)&&snapshot.availability()==realtime::PartitionAvailability::Current
                    ?consumed:consumed.asStale();
            }
            for(const auto &pointId:node.value())
                if(refreshInput(config,node.key(),pointId,snapshot,m_clock.elapsed()))changed.insert({node.key(),pointId});
        }
        resetOutputs(config.projectId,m_plans.value(config.projectId).affectedOutputs(changed));
        // Only affected outputs get a new baseline/execution. Expiry is still
        // evaluated on the monotonic clock without refreshing unchanged inputs.
        calculate(config.projectId,changed);
    }
}
void CalculationRuntime::loseQueue(){
    ++m_rejected;m_overflow=true;
    for(const auto &fence:m_executionFences)fence->store(false);
    m_pending.clear();m_pendingUpdates=0;m_pendingBytes=0;m_pendingBoundaries.clear();m_coverage.clear();
    for(auto &points:m_inputs)for(auto &sample:points)sample.current=false;
    for(auto it=m_configs.cbegin();it!=m_configs.cend();++it)calculate(it.key());
}
bool CalculationRuntime::evidence(const realtime::PointEvidenceBatch &batch,const realtime::PointPartitionView &before,std::shared_ptr<realtime::EvidenceCommit> commit){
    Q_ASSERT(thread()==QThread::currentThread());
    const auto project=batch.identity.projectId,node=batch.identity.nodeId;
    if(!m_running||!m_loaded||m_overflow)return false;
    const auto config=m_configs.constFind(project);
    if(config==m_configs.cend())return true; // No published calculation graph for this project.
    const auto reject=[&]{++m_rejected;invalidate(project);return false;};
    if(config->revisionId!=batch.identity.configRevision||!m_admit||!m_admit(project,config->revisionId)
        ||!m_executionFences.contains(project)||!before||before.catalogDigest().isEmpty()
        ||before.availability()!=realtime::PartitionAvailability::Current)return reject();
    auto cursor=m_coverage.value(project).value(node);
    if(!cursor.admitted){
        for(const auto &queued:m_pending)
            if(queued.batch.identity.projectId==project&&queued.batch.identity.nodeId==node)return reject();
        cursor.admitted=std::make_shared<realtime::PointPartitionStore>();
        const auto snapshot=before.materializeSnapshot();
        if(!snapshot||!cursor.admitted->installSnapshot(*snapshot))return reject();
        cursor.consumed=cursor.admitted->fork();
    }else if(!sameCoverage(before,cursor.admitted->readView())
        ||before.nextSequence()!=cursor.admitted->readView().nextSequence())return reject();
    // Keep both cursors unchanged on malformed input, including a late failure
    // after valid records. No downstream execution may observe a valid prefix.
    auto candidate=cursor.admitted->fork();
    if(!candidate->applyEvidence(batch))return reject();
    realtime::PointPartitionBatch observations{batch.identity,batch.sessionEpoch,{}};
    qsizetype bytes=512;
    for(const auto &change:batch.changes){
        bytes+=512+change.scopeId.size()*2;
        if(change.observation)observations.updates.append({change.sequence,*change.observation});
    }
    bytes+=batchBytes(observations)+batch.catalogDigest.size();
    if(m_pending.size()>=128||batch.changes.size()>8192-m_pendingUpdates||bytes>16*1024*1024-m_pendingBytes){loseQueue();return false;}
    const auto dependencies=m_dependencies.value(project).value(node);
    QHash<QString,qsizetype> boundaries;
    QHash<QString,quint64> generations;
    for(const auto &change:batch.changes){
        if(!closesExecution(change))continue;
        QVector<QString> affected;
        if(change.kind==realtime::PointEvidenceKind::Baseline&&change.observation){
            const auto &point=*change.observation;
            const auto generation=generations.value(point.bindingId,before.sourceGenerations().value(point.bindingId));
            affected=point.sourceGeneration>generation?before.affectedPoints(change):QVector<QString>{point.pointId};
            generations.insert(point.bindingId,point.sourceGeneration);
        }else affected=before.affectedPoints(change);
        QSet<realtime::PointDependencySource> sources;
        for(const auto &id:affected)if(dependencies.contains(id))sources.insert({node,id});
        for(const auto &id:m_plans.value(project).affectedOutputs(sources))++boundaries[id];
    }
    // Close only affected output proofs synchronously, before the producer can
    // make a recovered final view available to concurrent control checks.
    for(auto it=boundaries.cbegin();it!=boundaries.cend();++it){
        m_pendingBoundaries[project][it.key()]+=it.value();
        const auto execution=m_outputExecutions.value(project).value(it.key());
        if(execution.fence)execution.fence->store(false);
    }
    cursor.admitted=std::move(candidate);m_coverage[project].insert(node,cursor);
    m_pendingUpdates+=batch.changes.size();m_pendingBytes+=bytes;
    m_pending.enqueue({{batch.identity,batch.sessionEpoch,{}},m_clock.elapsed(),bytes,batch,std::move(commit)});
    if(!m_draining){m_draining=true;QMetaObject::invokeMethod(this,&CalculationRuntime::drain,Qt::QueuedConnection);}
    return true;
}
void CalculationRuntime::drainEvidence(){
    auto &queued=m_pending.head();
    if(queued.commit){
        const auto state=queued.commit->state();
        if(state==realtime::EvidenceCommit::State::Pending)return;
        if(state==realtime::EvidenceCommit::State::Aborted){invalidate(queued.batch.identity.projectId);return;}
    }
    if(queued.evidence->changes.isEmpty()){m_pendingBytes-=queued.bytes;m_pending.dequeue();return;}
    const auto identity=queued.batch.identity;
    const auto project=identity.projectId,node=identity.nodeId;
    const auto acceptedAt=queued.acceptedAt;
    const auto cursor=m_coverage.value(project).value(node);
    const auto config=m_configs.constFind(project);
    const auto current=m_reader?m_reader(node,project):nullptr;
    if(!cursor.consumed||config==m_configs.cend()||config->revisionId!=identity.configRevision
        ||!m_admit||!m_admit(project,config->revisionId)
        ||current.availability()!=realtime::PartitionAvailability::Current
        ||current.sequenceExhausted()
        ||!sameCoverage(current,cursor.consumed->readView())){invalidate(project);return;}
    const auto change=queued.evidence->changes.takeFirst();--m_pendingUpdates;
    const auto before=cursor.consumed->readView();
    const auto dependencies=m_dependencies.value(project).value(node);
    QSet<realtime::PointDependencySource> sources;
    for(const auto &id:before.affectedPoints(change))if(dependencies.contains(id))sources.insert({node,id});
    if(!cursor.consumed->applyEvidence({identity,queued.batch.sessionEpoch,queued.evidence->catalogDigest,{change}})){
        loseQueue();return;
    }
    const auto outputs=m_plans.value(project).affectedOutputs(sources);
    if(closesExecution(change))for(const auto &id:outputs){
        auto &count=m_pendingBoundaries[project][id];
        if(count<=0){loseQueue();return;}
        --count;
    }
    if(change.kind==realtime::PointEvidenceKind::Observation){
        if(sources.isEmpty())return;
        const auto &point=*change.observation;
        // A consumer starting after a new snapshot must seed that prefix
        // before its first observation; never label its first input an edge.
        if(refreshInput(*config,node,point.pointId,before,acceptedAt))
            resetOutputs(project,outputs);
        if(closesExecution(change)){
            const auto baselines=m_baselineOutputs.value(project);
            resetOutputs(project,outputs);
            // A true bad-quality sample is still a live observation. Retiring
            // its prior execution proof must not suppress quality transitions.
            m_baselineOutputs[project]=baselines;
        }
        m_inputs[project].insert(point.pointId,{point.value,point.quality,config->revisionId,node,
            identity.streamId,point.sourceGeneration,change.sequence,acceptedAt,true,
            point.sourceTime,point.receivedTime,false});
    }else{
        const auto after=cursor.consumed->readView();
        for(const auto &source:sources)refreshInput(*config,node,source.pointId,after,acceptedAt);
        // Even repeated unavailable records retain their boundary semantics.
        // A new fence is never enabled while another queued boundary affects it.
        resetOutputs(project,outputs);
    }
    calculate(project,sources);
}
void CalculationRuntime::observe(const realtime::PointPartitionBatch &batch){
    if(!m_running||!m_loaded||!m_configs.contains(batch.identity.projectId))return;
    const auto &config=m_configs[batch.identity.projectId];
    if(config.revisionId!=batch.identity.configRevision||!m_admit||!m_admit(config.projectId,config.revisionId))return;
    if(!m_executionFences.contains(config.projectId))return;
    if(m_overflow)return; // Only a new published configuration/start may clear a lost FIFO proof.
    if(m_coverage.value(config.projectId).contains(batch.identity.nodeId)){++m_rejected;invalidate(config.projectId);return;}
    realtime::PointPartitionBatch selected{batch.identity,batch.sessionEpoch,{}};
    const auto projectInputs=m_dependencies.constFind(config.projectId);
    if(projectInputs!=m_dependencies.cend()){
        const auto sourceInputs=projectInputs->constFind(batch.identity.nodeId);
        if(sourceInputs!=projectInputs->cend())for(const auto &update:batch.updates)
            if(sourceInputs->contains(update.point.pointId))selected.updates.append(update);
    }
    // Unrelated inputs cannot change this calculation graph. Preserve every
    // related observation (including repeated values and quality changes) in
    // its original order and sequence. Explicit empty batches still request
    // the existing baseline refresh; the periodic refresh also remains active.
    if(!batch.updates.isEmpty()&&selected.updates.isEmpty())return;
    const auto bytes=batchBytes(selected);
    if(m_pending.size()>=128||selected.updates.size()>8192-m_pendingUpdates||bytes>16*1024*1024-m_pendingBytes){
        loseQueue();return;}
    m_pendingUpdates+=selected.updates.size();m_pendingBytes+=bytes;
    m_pending.enqueue({std::move(selected),m_clock.elapsed(),bytes});
    if(!m_draining){m_draining=true;QMetaObject::invokeMethod(this,&CalculationRuntime::drain,Qt::QueuedConnection);}
}
void CalculationRuntime::drain(){
    int budget=1;
    while(m_running&&budget>0&&!m_pending.isEmpty()){
        if(m_pending.head().evidence){drainEvidence();--budget;continue;}
        refreshBaselines();
        if(m_pending.isEmpty())break;
        auto &queued=m_pending.head();auto &batch=queued.batch;
        if(batch.updates.isEmpty()){m_pendingBytes-=queued.bytes;m_pending.dequeue();continue;}
        const auto update=batch.updates.takeFirst();--m_pendingUpdates;--budget;
        const auto config=m_configs.constFind(batch.identity.projectId);
        if(config==m_configs.cend()||config->revisionId!=batch.identity.configRevision)continue;
        if(!m_admit||!m_admit(config->projectId,config->revisionId))continue;
        const auto current=m_reader?m_reader(batch.identity.nodeId,config->projectId):nullptr;
        const auto currentPoint=current.point(update.point.pointId);
        if(!current||current.availability()!=realtime::PartitionAvailability::Current
            ||current.identity().projectId!=batch.identity.projectId||current.identity().nodeId!=batch.identity.nodeId
            ||current.identity().instanceId!=batch.identity.instanceId||current.identity().configRevision!=batch.identity.configRevision
            ||current.identity().streamId!=batch.identity.streamId||current.sessionEpoch()!=batch.sessionEpoch
            ||!currentPoint
            ||currentPoint->bindingId!=update.point.bindingId||currentPoint->channelId!=update.point.channelId
            ||current.sourceGenerations().value(update.point.bindingId)!=update.point.sourceGeneration
            ||currentPoint->sourceGeneration!=update.point.sourceGeneration)continue;
        const auto baselineKey=config->projectId+QLatin1Char('/')+batch.identity.nodeId+QLatin1Char('/')+update.point.pointId;
        if(!m_baselineNext.contains(baselineKey)||update.sequence<m_baselineNext.value(baselineKey))continue;
        const auto previous=m_inputs.value(config->projectId).value(update.point.pointId);
        if(previous.nodeId==batch.identity.nodeId&&previous.streamId==batch.identity.streamId
            &&previous.sourceGeneration==update.point.sourceGeneration&&!previous.snapshotBoundary
            &&update.sequence<=previous.sequence)continue;
        const auto projectInputs=m_dependencies.constFind(config->projectId);
        if(projectInputs==m_dependencies.cend())continue;
        const auto sourceInputs=projectInputs->constFind(batch.identity.nodeId);
        if(sourceInputs==projectInputs->cend()||!sourceInputs->contains(update.point.pointId))continue;
        m_inputs[config->projectId].insert(update.point.pointId,{update.point.value,update.point.quality,config->revisionId,
            batch.identity.nodeId,batch.identity.streamId,update.point.sourceGeneration,update.sequence,queued.acceptedAt,true,
            update.point.sourceTime,update.point.receivedTime,false});
        calculate(config->projectId,{{batch.identity.nodeId,update.point.pointId}});
    }
    if(m_running&&!m_pending.isEmpty())QMetaObject::invokeMethod(this,&CalculationRuntime::drain,Qt::QueuedConnection);
    else m_draining=false;
}
void CalculationRuntime::calculate(QStringView projectId){
    QSet<realtime::PointDependencySource> changed;
    const auto dependencies=m_dependencies.value(projectId.toString());
    for(auto node=dependencies.cbegin();node!=dependencies.cend();++node)
        for(const auto &point:node.value())changed.insert({node.key(),point});
    calculate(projectId,changed);
}
void CalculationRuntime::calculate(QStringView projectId,const QSet<realtime::PointDependencySource> &sourceChanges){
    const auto config=m_configs.constFind(projectId.toString());if(config==m_configs.cend()||!m_executionFences.contains(projectId.toString()))return;
    if(!m_admit||!m_admit(projectId,config->revisionId)){m_results.remove(projectId.toString());return;}
    const auto boundaries=m_baselineOutputs.take(projectId.toString());
    QSet<QString> evaluated;
    auto next=rules::Calculations::evaluateIncremental(m_plans.value(projectId.toString()),m_inputs.value(projectId.toString()),m_clock.elapsed(),utcNow(),m_results.value(projectId.toString()),sourceChanges,&evaluated);
    evaluated.unite(boundaries);
    for(const auto &id:evaluated){
        const auto it=next.constFind(id);if(it==next.cend())continue;
        const bool boundary=boundaries.contains(it.key());
        const auto previous=m_results.value(projectId.toString()).value(it.key());
        auto oldJson=calculatedPointJson({projectId.toString(),config->revisionId,previous});oldJson.remove("calculatedAt");
        auto newJson=calculatedPointJson({projectId.toString(),config->revisionId,it.value()});newJson.remove("calculatedAt");
        if(boundary||oldJson!=newJson){m_results[projectId.toString()].insert(it.key(),it.value());m_resultBoundaries[projectId.toString()].insert(it.key(),boundary);
            ++m_sequences[projectId.toString()+QLatin1Char('/')+it.key()];emit changed(projectId.toString(),it.key());}
    }
}
QVector<CalculatedPointView> CalculationRuntime::preview(const rules::CalculationConfiguration &draft) const {
    if(!m_running||!rules::Calculations::validate(draft))return {};
    QHash<QString,rules::CalculationObservation> inputs;QString inputRevision;
    for(const auto &definition:draft.definitions)for(const auto &input:definition.inputs){
        if(input.nodeId.isEmpty())continue;const auto snapshot=m_reader?m_reader(input.nodeId,draft.projectId):nullptr;
        if(!snapshot||snapshot.availability()!=realtime::PartitionAvailability::Current||!m_admit
            ||!m_admit(draft.projectId,snapshot.identity().configRevision))continue;
        if(inputRevision.isEmpty())inputRevision=snapshot.identity().configRevision;
        if(inputRevision!=snapshot.identity().configRevision)continue;
        const auto found=snapshot.point(input.pointId);if(!found)continue;
        inputs.insert(input.pointId,{found->value,found->quality,inputRevision,input.nodeId,snapshot.identity().streamId,
            found->sourceGeneration,snapshot.nextSequence(),m_clock.elapsed(),true,found->sourceTime,found->receivedTime,true});
    }
    auto configuration=draft;if(!inputRevision.isEmpty())configuration.revisionId=inputRevision;
    const auto results=rules::Calculations::evaluate(configuration,inputs,m_clock.elapsed(),utcNow());
    QVector<CalculatedPointView> views;for(const auto &definition:draft.definitions)if(results.contains(definition.pointId))
        views.append({draft.projectId,configuration.revisionId,results[definition.pointId],m_executionId,1});return views;
}
std::optional<CalculatedPointView> CalculationRuntime::point(QStringView projectId,QStringView pointId) const {
    if(!m_running||!m_loaded||!m_executionFences.contains(projectId.toString()))return {};
    const auto config=m_configs.constFind(projectId.toString());
    if(config==m_configs.cend()||!m_admit||!m_admit(projectId,config->revisionId))return {};
    const auto project=m_results.constFind(projectId.toString());if(project==m_results.cend())return {};
    const auto result=project->constFind(pointId.toString());if(result==project->cend())return {};
    return CalculatedPointView{projectId.toString(),config->revisionId,*result,m_outputExecutions.value(projectId.toString()).value(pointId.toString()).id,
        m_sequences.value(projectId.toString()+QLatin1Char('/')+pointId.toString()),m_resultBoundaries.value(projectId.toString()).value(pointId.toString())};
}
}
