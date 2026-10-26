#include "powercommscada/app/CalculationRuntime.h"
#include "powercommscada/persistence/mysql/MySqlCalculationRepository.h"
#include "powercommscada/app/RealtimePointHttpApi.h"
#include <QFutureWatcher>
#include <QPromise>
#include <QRunnable>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <algorithm>
#include <QUuid>

namespace powercommscada::app {
namespace {
using LoadResult=persistence::DbResult<QVector<project::CalculationConfiguration>>;
LoadResult load(const AppConfig::IdentitySettings &settings,const std::shared_ptr<const ISecretProvider> &secrets) {
    const auto unavailable=[] {return LoadResult::failure({persistence::DbErrorCode::Unavailable,
        QStringLiteral("中心计算配置不可用"),QStringLiteral("CALCULATION_LOAD_UNAVAILABLE"),false});};
    if(!settings.enabled||!secrets)return unavailable();
    QString password;
    struct Wipe {QString &secret;~Wipe(){secret.fill(QChar{});}} wipe{password};
    if(!settings.mysql.allowEmptyPassword){auto secret=secrets->resolve(settings.mysql.passwordSecretRef);
        if(!secret.succeeded())return unavailable();password=QString::fromUtf8(secret.value->bytes());}
    persistence::mysql::MySqlProbeConfig config;
    config.host=settings.mysql.host;config.port=settings.mysql.port;config.databaseName=settings.mysql.databaseName;
    config.username=settings.mysql.username;config.connectOptions=settings.mysql.connectOptions;
    auto repository=persistence::mysql::MySqlCalculationRepository::connect(config,password);
    if(!repository)return LoadResult::failure(repository.error());
    return repository.value()->publishedConfigurations();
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
QJsonObject calculatedPointJson(const CalculatedPointView &view) {
    const auto &result=view.result;
    // Reuse only the typed value/quality encoder; acquisition identifiers are
    // never emitted for a central calculation.
    realtime::PointState temporary;temporary.pointId=result.pointId;
    temporary.quality=result.quality;temporary.receivedTime=result.calculatedAt;
    if(result.value)temporary.value=*result.value;
    const auto encoded=pointStateJson(temporary);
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
    return {{"schemaVersion",1},{"sourceKind","calculated"},{"projectId",view.projectId},
        {"configRevision",view.revisionId},{"pointId",result.pointId},{"definitionSha256",result.definitionSha256},
        {"executionId",view.executionId},{"sequence",QString::number(view.sequence)},
        {"availability",result.succeeded()?QStringLiteral("current"):QStringLiteral("unavailable")},
        {"value",result.value?encoded["value"]:QJsonValue::Null},{"quality",encoded["quality"]},
        {"sourceTime",QJsonValue::Null},{"calculatedAt",encoded["receivedTime"]},
        {"dependencies",dependencies},{"evidence",inputs},{"errorCode",result.errorCode}};
}
CalculationRuntime::CalculationRuntime(AppConfig::IdentitySettings settings,std::shared_ptr<const ISecretProvider> secrets,
    Reader reader,Admission admit,Loader loader,QObject *parent):QObject(parent),m_settings(std::move(settings)),
    m_secrets(std::move(secrets)),m_reader(std::move(reader)),m_admit(std::move(admit)) {
    m_loader=loader?std::move(loader):Loader{[settings=m_settings,secrets=m_secrets]{return load(settings,secrets);}};
    m_pool.setMaxThreadCount(1);m_pool.setExpiryTimeout(-1);m_reloadTimer.setInterval(1000);m_expiryTimer.setInterval(50);
    connect(&m_reloadTimer,&QTimer::timeout,this,&CalculationRuntime::reload);
    connect(&m_expiryTimer,&QTimer::timeout,this,[this]{if(!m_running||!m_loaded)return;
        refreshBaselines();for(auto it=m_configs.cbegin();it!=m_configs.cend();++it)calculate(it.key());});
}
CalculationRuntime::~CalculationRuntime(){stop();m_pool.waitForDone();}
void CalculationRuntime::start(){if(m_running)return;m_running=true;m_loaded=false;m_overflow=false;++m_generation;
    m_executionId=QUuid::createUuid().toString(QUuid::WithoutBraces);m_sequences.clear();
    m_clock.start();m_reloadTimer.start();m_expiryTimer.start();reload();}
void CalculationRuntime::invalidate(QStringView projectId){
    for(qsizetype i=m_pending.size();i>0;--i)if(projectId.isEmpty()||m_pending[i-1].batch.identity.projectId==projectId){m_pendingUpdates-=m_pending[i-1].batch.updates.size();m_pendingBytes-=m_pending[i-1].bytes;m_pending.removeAt(i-1);}
    for(auto it=m_executionFences.begin();it!=m_executionFences.end();++it)if(projectId.isEmpty()||it.key()==projectId)it.value()->store(false);
    if(projectId.isEmpty()){m_projectExecutions.clear();m_executionFences.clear();m_resultBoundaries.clear();m_baselineProjects.clear();m_inputs.clear();m_results.clear();m_baselines.clear();m_baselineNext.clear();}
    else{m_resultBoundaries.remove(projectId.toString());m_baselineProjects.remove(projectId.toString());m_projectExecutions.remove(projectId.toString());m_executionFences.remove(projectId.toString());m_inputs.remove(projectId.toString());m_results.remove(projectId.toString());
        for(auto it=m_baselines.begin();it!=m_baselines.end();)if(it.key().startsWith(projectId.toString()+QLatin1Char('/'))){m_baselineNext.remove(it.key());it=m_baselines.erase(it);}else ++it;}
}
std::function<bool()> CalculationRuntime::executionGuard(QStringView projectId,QStringView revisionId,QStringView executionId)const{
    const auto config=m_configs.constFind(projectId.toString());const auto fence=m_executionFences.value(projectId.toString());
    if(!m_running||!fence||config==m_configs.cend()||config->revisionId!=revisionId||m_projectExecutions.value(projectId.toString())!=executionId)return []{return false;};
    return [fence]{return fence->load();};
}
void CalculationRuntime::stop(){invalidate();m_running=false;m_loaded=false;++m_generation;m_reloadTimer.stop();m_expiryTimer.stop();
    m_pending.clear();m_pendingUpdates=0;m_pendingBytes=0;m_dependencies.clear();m_inputs.clear();m_results.clear();m_baselines.clear();m_baselineNext.clear();}
void CalculationRuntime::reload(){
    if(!m_running||m_loading)return;m_loading=true;const auto generation=m_generation;
    auto promise=std::make_shared<QPromise<LoadResult>>();promise->start();
    auto *watcher=new QFutureWatcher<LoadResult>(this);
    connect(watcher,&QFutureWatcher<LoadResult>::finished,this,[this,watcher,generation]{
        auto loaded=watcher->result();watcher->deleteLater();m_loading=false;
        if(!m_running||generation!=m_generation)return;
        if(!loaded){m_loaded=false;invalidate();return;}
        QHash<QString,rules::CalculationConfiguration> next;
        QHash<QString,QHash<QString,QSet<QString>>> dependencies;qsizetype definitionCount=0;
        for(const auto &config:loaded.value()) {
            if(!rules::Calculations::validate(config)||next.contains(config.projectId)
                || (definitionCount+=config.definitions.size())>rules::Calculations::MaximumDefinitions){m_loaded=false;invalidate();return;}
            next.insert(config.projectId,config);
            for(const auto &definition:config.definitions)for(const auto &input:definition.inputs)
                if(!input.nodeId.isEmpty())dependencies[config.projectId][input.nodeId].insert(input.pointId);
        }
        for(auto it=m_configs.cbegin();it!=m_configs.cend();++it)
            if(!next.contains(it.key())||rules::Calculations::encode(next[it.key()])!=rules::Calculations::encode(it.value())){
                invalidate(it.key());
                for(auto key=m_baselines.begin();key!=m_baselines.end();)
                    if(key.key().startsWith(it.key()+QLatin1Char('/')))key=m_baselines.erase(key);else ++key;}
        m_configs=std::move(next);m_dependencies=std::move(dependencies);m_loaded=true;
        for(auto it=m_configs.cbegin();it!=m_configs.cend();++it)if(!m_executionFences.contains(it.key())){
            m_executionFences.insert(it.key(),std::make_shared<std::atomic_bool>(true));
            m_projectExecutions.insert(it.key(),QUuid::createUuid().toString(QUuid::WithoutBraces));m_baselineProjects.insert(it.key());}
        refreshBaselines();
        for(auto it=m_configs.cbegin();it!=m_configs.cend();++it)calculate(it.key());
    });
    watcher->setFuture(promise->future());
    m_pool.start(QRunnable::create([promise,loader=m_loader]{promise->addResult(loader());promise->finish();}));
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
            continue;}
        QSet<QString> nodes;for(const auto &definition:config.definitions)for(const auto &input:definition.inputs)
            if(!input.nodeId.isEmpty())nodes.insert(input.nodeId);
        for(const auto &node:nodes){
            const auto snapshot=m_reader?m_reader(node,config.projectId):nullptr;
            const auto key=config.projectId+QLatin1Char('/')+node;
            if(!snapshot||snapshot.availability()!=realtime::PartitionAvailability::Current
                ||snapshot.identity().configRevision!=config.revisionId){
                for(auto &sample:m_inputs[config.projectId])if(sample.nodeId==node)sample.current=false;
                if(m_baselines.remove(key))if(const auto fence=m_executionFences.value(config.projectId))fence->store(false);
                m_baselineNext.remove(key);calculate(config.projectId);continue;}
            auto identity=snapshot.identity().instanceId+QLatin1Char('/')+snapshot.identity().streamId
                +QLatin1Char('/')+QString::number(snapshot.sessionEpoch())+QLatin1Char('/')+snapshot.snapshotId();
            for(const auto &definition:config.definitions)for(const auto &input:definition.inputs)
                if(input.nodeId==node){const auto point=snapshot.point(input.pointId);
                    identity+=QLatin1Char('/')+input.pointId+QLatin1Char(':')+(!point?QStringLiteral("missing"):QString::number(point->sourceGeneration));}
            if(m_baselines.value(key)==identity)continue;
            const auto oldFence=m_executionFences.value(config.projectId);
            if(m_baselines.contains(key)||!oldFence||!oldFence->load()){
                if(oldFence)oldFence->store(false);
                m_executionFences.insert(config.projectId,std::make_shared<std::atomic_bool>(true));
                m_projectExecutions.insert(config.projectId,QUuid::createUuid().toString(QUuid::WithoutBraces));
            }
            m_baselines[key]=identity;m_baselineNext[key]=snapshot.nextSequence();m_baselineProjects.insert(config.projectId);
            for(const auto &definition:config.definitions)for(const auto &input:definition.inputs){
                if(input.nodeId!=node)continue;const auto found=snapshot.point(input.pointId);
                if(!found){m_inputs[config.projectId].remove(input.pointId);continue;}
                m_inputs[config.projectId].insert(input.pointId,{found->value,found->quality,config.revisionId,node,
                    snapshot.identity().streamId,found->sourceGeneration,snapshot.nextSequence(),m_clock.elapsed(),true,
                    found->sourceTime,found->receivedTime,true});
            }
        }
        // Establish and emit the baseline before any newly queued increment can
        // be observed as live. This also closes unavailable source evidence.
        calculate(config.projectId);
    }
}
void CalculationRuntime::observe(const realtime::PointPartitionBatch &batch){
    if(!m_running||!m_loaded||!m_configs.contains(batch.identity.projectId))return;
    const auto &config=m_configs[batch.identity.projectId];
    if(config.revisionId!=batch.identity.configRevision||!m_admit||!m_admit(config.projectId,config.revisionId))return;
    if(!m_executionFences.contains(config.projectId))return;
    if(m_overflow)return; // Only a new published configuration/start may clear a lost FIFO proof.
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
        ++m_rejected;m_overflow=true;for(const auto &fence:m_executionFences)fence->store(false);m_pending.clear();m_pendingUpdates=0;m_pendingBytes=0;
        for(auto &points:m_inputs)for(auto &sample:points)sample.current=false;
        for(auto it=m_configs.cbegin();it!=m_configs.cend();++it)calculate(it.key());return;}
    m_pendingUpdates+=selected.updates.size();m_pendingBytes+=bytes;
    m_pending.enqueue({std::move(selected),m_clock.elapsed(),bytes});
    if(!m_draining){m_draining=true;QMetaObject::invokeMethod(this,&CalculationRuntime::drain,Qt::QueuedConnection);}
}
void CalculationRuntime::drain(){
    int budget=1;
    while(m_running&&budget>0&&!m_pending.isEmpty()){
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
            ||currentPoint->sourceGeneration!=update.point.sourceGeneration)continue;
        const auto baselineKey=config->projectId+QLatin1Char('/')+batch.identity.nodeId;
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
        calculate(config->projectId);
    }
    if(m_running&&!m_pending.isEmpty())QMetaObject::invokeMethod(this,&CalculationRuntime::drain,Qt::QueuedConnection);
    else m_draining=false;
}
void CalculationRuntime::calculate(QStringView projectId){
    const auto config=m_configs.constFind(projectId.toString());if(config==m_configs.cend()||!m_executionFences.contains(projectId.toString()))return;
    if(!m_admit||!m_admit(projectId,config->revisionId)){m_results.remove(projectId.toString());return;}
    const bool boundary=m_baselineProjects.remove(projectId.toString());
    auto next=rules::Calculations::evaluate(*config,m_inputs.value(projectId.toString()),m_clock.elapsed(),utcNow());
    for(auto it=next.cbegin();it!=next.cend();++it){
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
    return CalculatedPointView{projectId.toString(),config->revisionId,*result,m_projectExecutions.value(projectId.toString()),
        m_sequences.value(projectId.toString()+QLatin1Char('/')+pointId.toString()),m_resultBoundaries.value(projectId.toString()).value(pointId.toString())};
}
}
