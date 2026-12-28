#include "powercommscada/project/AutomaticHistoryPackageCodec.h"
#include "powercommscada/project/StatisticsPackageCodec.h"
#include "powercommscada/project/RuntimeBundlePackageCodec.h"
#include "powercommscada/identity/ScopeGraph.h"
#include "powercommscada/project/PartitionCheckpointPackageCodec.h"
#include "powercommscada/project/HistoryRetentionPackageCodec.h"
#include "powercommscada/project/RetentionTaskPackageCodec.h"
#include "powercommscada/project/RetentionCatalogProof.h"
#include "powercommscada/project/RecoveryObservationCoverageProof.h"
#include "powercommscada/project/ObservationMonoPackageCodec.h"
#include "powercommscada/alarm/ObservationMonoCheckpoint.h"
#include "powercommscada/alarm/ObservationRecovery.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include "powercommscada/project/PublicationBatchPackageCodec.h"
#include "powercommscada/project/PackageRecoverySourceCatalog.h"
#include "powercommscada/project/PackageRecoveryIsolation.h"
#include "../package/PackageSensitiveKeyPrivate.h"
#include "powercommscada/project/ProductionPackagePayloadValidator.h"
#include "powercommscada/project/HistorySamplePackageCodec.h"
#include "powercommscada/project/EventHistorySamplePackageCodec.h"
#include "powercommscada/project/PointCheckpointPackageCodec.h"
#include "powercommscada/project/AlarmRecoveryAnchorPackageCodec.h"
#include "powercommscada/project/AlarmRecoveryCheckpointPackageCodec.h"
#include "powercommscada/project/RecoveryObservationPackageCodec.h"
#include "powercommscada/project/AlarmRuntimePackageCodec.h"
#include "powercommscada/project/AlarmRulePackageCodec.h"
#include "powercommscada/integration/forward/EventBatch.h"
#include "powercommscada/integration/forward/EventHistorySampleCodec.h"
#include "powercommscada/screens/ScreenScene.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <limits>
#include <map>

namespace powercommscada::project {
namespace {
using Key = PackageRecoveryEntityKey;
using Class = PackageRecoveryEntityClass;
using Ref = PackageRecoveryReferenceKind;
bool fail(QString *error, const char *code) { if(error)*error=QString::fromLatin1(code);return false; }
QByteArray json(const QJsonValue &v) {
    return v.isObject()?QJsonDocument(v.toObject()).toJson(QJsonDocument::Compact):QJsonDocument(v.toArray()).toJson(QJsonDocument::Compact);
}
QByteArray digest(const QJsonValue &v) { return QCryptographicHash::hash(json(v),QCryptographicHash::Sha256).toHex(); }
QString tuple(const QJsonArray &v) { return QString::fromLatin1(digest(v)); }
QString text(const QJsonObject&o,const char*k){return o.value(QLatin1String(k)).toString();}
quint64 number(const QJsonObject&o,const char*k){return text(o,k).toULongLong();}
Key project(QString p){return {QStringLiteral("project"),{},{},std::move(p),{}};}
Key revision(QString p,QString r){return {QStringLiteral("revision"),std::move(p),{},std::move(r),{}};}
Key scoped(QString kind,QString p,QString r,QString local={},QString container={}){return {std::move(kind),std::move(p),std::move(r),std::move(local),std::move(container)};}
Key global(QString kind,QString id){return {std::move(kind),{},{},std::move(id),{}};}
Key archive(QString participant,QString p={},QString r={}){return scoped(QStringLiteral("archive"),std::move(p),std::move(r),std::move(participant));}
QString stable(const Key&k){return packageRecoveryEntityKeyString({k.kind,k.projectId,{},k.localId,k.containerId});}
struct Hash {
    quint64 count=0,bytes=0;
    QCryptographicHash digest{QCryptographicHash::Sha256};
};
struct Stream {
    PackageRecoveryStreamSummary summary;
    QCryptographicHash digest{QCryptographicHash::Sha256};
};
struct RelationRequirement { QByteArray sha256; const char *reason; };
struct Binding {QString point,channel,node;bool enabled=false;};
struct BindingRequirement {QString project,revision,point,binding,channel,node;bool required=true;};
} // namespace

class PackageRecoveryCatalogProjector::Impl {
public:
    PackageParticipantRegistry registry;
    PackageRecoveryCatalogLimits limits;
    PackageRecoveryCatalog catalog;
    bool failed=false,finished=false,valid=true;
    quint64 metadataBytes=0;
    QMap<QString,int> entities,references;
    QMap<QString,QSet<QString>> stableRevisions;
    QMap<QString,QString> revisionStatus,channelNodes;
    QMap<QString,Binding> bindings;
    QSet<QString> calculationOutputs, acquiredPoints;
    QMap<QString,BindingRequirement> bindingRequirements;
    QMap<QString,QString> systemProjects;
    QMap<QString,QString> bindingSystemProjects;
    QMap<QString,QByteArray> ruleFingerprints;
    QMap<QString,QByteArray> requiredRuleFingerprints;
    // Transient, bounded hashes only. These are never per-row planning items
    // and never change the canonical catalog of a valid legacy source.
    QMap<QString,QByteArray> relationFacts;
    QMap<QString,RelationRequirement> relationRequirements;
    QSet<QString> publishedRevisionsRequired,historicalPublishedRevisions;
    QMap<QString,quint64> lastOrdinal;
    QMap<QString,QString> scopeHeadVersions,scopeHeadRevisions;
    QSet<QString> scopeLegacyExactPoints;
    QMap<QString,QMap<QString,QJsonObject>> scopeCurrentPoints;
    QMap<QString,QSet<QString>> scopeCurrentPointVersions;
    QMap<QString,QVector<QPair<QString,QString>>> scopeGraphResources;
    QSet<QString> nodes,secrets,checks;
    QSet<int> authorizationPayloadVersions;
    std::map<QString,std::unique_ptr<Hash>> hashes;
    std::map<QString,std::unique_ptr<Stream>> streams;
    struct MonoRuntimeRequirement{QString key,stream,capture;QByteArray sha,staleSha;};
    QVector<MonoRuntimeRequirement> monoRuntimeRequirements;QMap<QString,QPair<QString,QString>> runtimeSources;QMap<QString,QByteArray> runtimeCores;
    QMap<QString,alarm::ObservationMonoBoundary> monoBoundaries;
    struct MonoRequirement{alarm::ObservationMonoCheckpoint checkpoint;bool bound=false;};
    QVector<MonoRequirement> monoRequirements;QSet<QString> monoHeadStreams;
    struct StagingProof {bool declared=false;QString revision,state,actor,decisionActor;quint64 taskVersion=0,decisionVersion=0;int expectedCount=0;QJsonObject expectedCounts,counts;QSet<int> sequences;QSet<QString> points;QJsonObject preparation;quint64 preparedVersion=0;int preparedCount=0,preparedLast=0,preparedPoints=0;};
    QMap<QString,StagingProof> stagingProofs;
    struct BaselineProof { int declared=-1,actual=0; };
    QMap<QString,BaselineProof> baselineProofs;
    struct AssignmentSegments { int total=0,rows=0;QString version;QMap<int,QPair<QString,QString>> ranges; };
    QMap<QString,AssignmentSegments> assignmentSegments;
    struct ReportProof {bool declared=false;QString state,sha;int expected=0,rows=0,next=0;std::shared_ptr<QCryptographicHash> hash=std::make_shared<QCryptographicHash>(QCryptographicHash::Sha256);};
    QMap<QString,ReportProof> reportProofs;
    RetentionCatalogProof retentionProof;
    QMap<QString,quint64> eventDeclaredLowers;
    QMap<QString,alarm::RecoveryObservationStream> observationHeads;
    struct ObservationProgress {QJsonObject context;quint64 next=1,store=0,mono=0;bool closed=false;quint64 first=0;QJsonObject firstRecord;};
    QMap<QString,ObservationProgress> observationProgress;
    struct ObservationPosition {QJsonObject context;quint64 store=0,mono=0;bool terminal=false;QJsonObject archived;QByteArray recordSha256;quint64 recordBytes=0;};
    struct ObservationInterval {QString stream;quint64 from=0,through=0;QByteArray sha256;};
    QMap<QString,ObservationInterval> observationIntervals;
    QMap<QString,ObservationPosition> observationPositions;
    QVector<alarm::RecoveryObservationBoundaryRecord> observationBoundaries;
    bool charge(quint64 bytes,QString *error){
        if(bytes>limits.maximumMetadataBytes-metadataBytes)return fail(error,"RECOVERY_METADATA_LIMIT");
        metadataBytes+=bytes;return true;
    }
    void check(const char *code){checks.insert(QString::fromLatin1(code));}
    bool relationCapacity(QString *error) {
        if(quint64(relationFacts.size())+quint64(relationRequirements.size())>=limits.maximumDistinctReferences)
            return fail(error,"RECOVERY_RELATION_LIMIT");
        return charge(384,error);
    }
    bool fact(const QJsonArray &key,const QByteArray &value,QString *error) {
        const auto encoded=tuple(key);
        if(relationFacts.contains(encoded))return fail(error,"RECOVERY_NATURAL_KEY_DUPLICATE");
        if(!relationCapacity(error))return false;
        relationFacts.insert(encoded,value);return true;
    }
    bool relation(const QJsonArray &key,const QByteArray &value,const char *reason,QString *error) {
        const auto encoded=tuple(key);const auto found=relationRequirements.constFind(encoded);
        if(found!=relationRequirements.cend())return found->sha256==value||fail(error,reason);
        if(!relationCapacity(error))return false;
        relationRequirements.insert(encoded,{value,reason});return true;
    }
    bool eventRelation(QString p,QString n,QString s,const QJsonObject &event,QString *error) {
        return relation({"event.input",p,n,s,text(event,"sequence")},digest(event),
            "RECOVERY_EVENT_SOURCE_CONTENT_MISMATCH",error);
    }
    bool eventCheckpointRelations(const Key &from,const QString &p,const QString &n,const QString &streamId,const QString &consumer,const QByteArray &bytes,QString *error){const auto state=QJsonDocument::fromJson(bytes).object();if(consumer==u"history-events-v1"){for(const auto &event:state["points"].toArray()){const auto e=event.toObject();if(!eventRelation(p,n,streamId,e,error)||!pointProvenance(from,p,text(e,"effectiveConfigRevision"),text(e,"pointId"),text(e,"bindingId"),text(e,"channelId"),n,error))return false;}}else if(consumer==u"alarm-events-v1"){for(const auto &entry:state["rules"].toArray()){alarm::AlarmRule rule;if(!alarm::decodeAlarmRule(json(entry.toObject()["rule"]),&rule)||!pointProvenance(from,rule.projectId,rule.configRevision,rule.pointId,rule.bindingId,rule.channelId,rule.nodeId,error)||!requireRuleFingerprint(scoped(QStringLiteral("alarm_rule"),rule.projectId,rule.configRevision,rule.ruleId),alarm::alarmRuleFingerprint(rule),error))return false;}}else return fail(error,"RECOVERY_RETENTION_UNKNOWN_EVENT_CONSUMER");return true;}
    bool monoCheckpointRelations(const Key &from,const alarm::ObservationMonoCheckpoint &checkpoint,QString *error,bool requireBound=false){
        const auto encoded=alarm::encodeObservationMonoCheckpoint(checkpoint);if(encoded.isEmpty()||monoRequirements.size()>=limits.maximumDistinctReferences||!charge(quint64(encoded.size())*2+1024,error))return fail(error,"RECOVERY_MONO_REQUIREMENT_LIMIT");monoRequirements.append({checkpoint,requireBound});
        namespace W=PowerComm::ForwardWire::Recovery;if(!relation({"observation.raw",checkpoint.streamId,text(checkpoint.lastFence,"sequence")},W::digest(checkpoint.lastFence),"RECOVERY_MONO_FENCE_CONTENT_MISMATCH",error))return false;
        for(auto it=checkpoint.points.cbegin();it!=checkpoint.points.cend();++it){const auto origin=checkpoint.origins.value(it.key());const auto &point=it.value();if(origin.sequence){QJsonObject original{{"schemaVersion",2},{"streamId",checkpoint.streamId},{"sequence",QString::number(origin.sequence)},{"context",checkpoint.context},{"kind","observation"},{"storeSequence",QString::number(origin.storeSequence)},{"monotonicNanos",QString::number(origin.monotonicNanos)},{"point",point},{"reason",""},{"fence",QJsonValue::Null}};if(!W::record(original)||!relation({"observation.raw",checkpoint.streamId,QString::number(origin.sequence)},W::digest(original),"RECOVERY_MONO_POINT_CONTENT_MISMATCH",error))return false;}if(!pointProvenance(from,text(checkpoint.context,"projectId"),text(checkpoint.context,"configRevision"),text(point,"pointId"),text(point,"bindingId"),text(point,"channelId"),text(checkpoint.context,"nodeId"),error))return false;}
        for(const auto &runtime:checkpoint.states){const auto &rule=runtime.rule;if(!pointProvenance(from,rule.projectId,rule.configRevision,rule.pointId,rule.bindingId,rule.channelId,rule.nodeId,error)||!requireRuleFingerprint(scoped(QStringLiteral("alarm_rule"),rule.projectId,rule.configRevision,rule.ruleId),alarm::alarmRuleFingerprint(rule),error))return false;}return true;
    }
    bool observationInterval(const QString &stream,quint64 from,quint64 through,const QByteArray &sha256,QString *error){if(!from||through<from||through-from>10000||sha256.size()!=64)return fail(error,"RECOVERY_MONO_INPUT_INTERVAL_INVALID");const auto key=tuple({stream,QString::number(from),QString::number(through)});const auto found=observationIntervals.constFind(key);if(found!=observationIntervals.cend())return found->sha256==sha256||fail(error,"RECOVERY_MONO_INPUT_COMMITMENT_CONFLICT");if(observationIntervals.size()>=limits.maximumDistinctReferences||!charge(512+stream.size()*3,error))return fail(error,"RECOVERY_MONO_INPUT_INTERVAL_LIMIT");observationIntervals.insert(key,{stream,from,through,sha256});return true;}
    bool requireRuleFingerprint(const Key &key,const QByteArray &fingerprint,QString *error){
        const auto id=packageRecoveryEntityKeyString(key);const auto existing=requiredRuleFingerprints.constFind(id);
        if(existing!=requiredRuleFingerprints.cend())return *existing==fingerprint||fail(error,"RECOVERY_RULE_FINGERPRINT_MISMATCH");
        if(requiredRuleFingerprints.size()>=limits.maximumEntities||!charge(256+id.size()*3,error))return fail(error,"RECOVERY_REFERENCE_LIMIT");
        requiredRuleFingerprints.insert(id,fingerprint);return true;
    }
    bool entity(const Key&k,QStringView participant,const QJsonObject&o,Class cls,QString *error,const char *row="rowVersion"){
        if(!validatePackageRecoveryEntityKey(k))return fail(error,"RECOVERY_ENTITY_KEY_INVALID");
        const auto encoded=packageRecoveryEntityKeyString(k);
        if(entities.contains(encoded))return fail(error,"RECOVERY_ENTITY_DUPLICATE");
        if(catalog.entities.size()>=limits.maximumEntities||!charge(512+encoded.toUtf8().size()+participant.size()*3,error))return fail(error,"RECOVERY_ENTITY_LIMIT");
        const bool has=row&&o.contains(QLatin1String(row));const auto version=has?number(o,row):0;
        if(has&&!version)return fail(error,"RECOVERY_ENTITY_ROW_VERSION_INVALID");
        const auto content=packageRecoveryEntityContentSha256(k.kind,o);
        entities.insert(encoded,catalog.entities.size());stableRevisions[stable(k)].insert(k.revisionId);
        catalog.entities.append({k,participant.toString(),cls,content,has,version});return true;
    }
    bool ref(const Key&from,const Key&to,Ref kind,QString *error){
        if(!validatePackageRecoveryEntityKey(from)||!validatePackageRecoveryEntityKey(to))return fail(error,"RECOVERY_REFERENCE_KEY_INVALID");
        const auto encoded=QString::fromUtf8(json(QJsonArray{packageRecoveryEntityKeyString(from),packageRecoveryEntityKeyString(to),packageRecoveryReferenceKindName(kind)}));
        const auto found=references.constFind(encoded);
        if(found!=references.cend()){
            auto &count=catalog.references[*found].occurrenceCount;if(count==std::numeric_limits<quint64>::max())return fail(error,"RECOVERY_REFERENCE_COUNT_OVERFLOW");++count;return true;
        }
        if(catalog.references.size()>=limits.maximumDistinctReferences||!charge(768+encoded.toUtf8().size(),error))return fail(error,"RECOVERY_REFERENCE_LIMIT");
        references.insert(encoded,catalog.references.size());catalog.references.append({from,to,kind,1});return true;
    }
    bool required(const Key&from,const Key&to,bool enabled,QString *error){
        if(!enabled)check("DISABLED_CONFIGURATION_REFERENCES_REVIEW_REQUIRED");
        return ref(from,to,enabled?Ref::Required:Ref::HistoricalProvenance,error);
    }
    bool parent(const Key&from,QString p,QString r,QString *error,bool enabled=true){
        return required(from,project(p),enabled,error)&&(r.isEmpty()||required(from,revision(p,r),enabled,error));
    }
    bool historical(const Key &from, QString p, QString r, QString point, QString binding, QString channel, QString *error) {
        if(!p.isEmpty()&&!ref(from,project(p),Ref::HistoricalProvenance,error))return false;
        if(!r.isEmpty()&&!ref(from,revision(p,r),Ref::HistoricalProvenance,error))return false;
        if(!point.isEmpty()&&!ref(from,scoped(QStringLiteral("logical_point"),p,r,point),Ref::HistoricalProvenance,error))return false;
        if(!binding.isEmpty()&&!ref(from,scoped(QStringLiteral("source_binding"),p,r,binding,point),Ref::HistoricalProvenance,error))return false;
        return channel.isEmpty()||ref(from,scoped(QStringLiteral("channel"),p,r,channel),Ref::HistoricalProvenance,error);
    }
    bool node(const Key&from,QString n,QString *error){
        if(n.isEmpty())return true;
        if(!nodes.contains(n)){
            if(nodes.size()>=limits.maximumStreams||!charge(256+n.size()*3,error))return fail(error,"RECOVERY_NODE_LIMIT");nodes.insert(n);
        }
        check("EXTERNAL_NODE_TRUST_REVIEW_REQUIRED");return ref(from,global(QStringLiteral("forward_node"),n),Ref::ExternalTrust,error);
    }
    bool pointRefs(const Key&from,QString p,QString r,QString point,QString binding,QString channel,QString n,QString *error,bool enabled=true){
        if(enabled&&!r.isEmpty()&&(from.kind==u"archive"||from.kind==u"point_checkpoint"||from.kind==u"alarm_runtime_state"||from.kind==u"alarm_recovery_anchor"||from.kind==u"alarm_recovery_checkpoint"))
            publishedRevisionsRequired.insert(packageRecoveryEntityKeyString(revision(p,r)));
        if(!parent(from,p,r,error,enabled))return false;
        if(!point.isEmpty()&&!required(from,scoped(QStringLiteral("logical_point"),p,r,point),enabled,error))return false;
        if(!binding.isEmpty()&&!required(from,scoped(QStringLiteral("source_binding"),p,r,binding,point),enabled,error))return false;
        if(!channel.isEmpty()&&!required(from,scoped(QStringLiteral("channel"),p,r,channel),enabled,error))return false;
        // Defer relation checks until all typed records have arrived; source
        // record order is not a proof of reference ownership.
        if(enabled&&!binding.isEmpty()){
            const auto k=tuple(QJsonArray{p,r,point,binding,channel,n});
            if(!bindingRequirements.contains(k)){
                if(bindingRequirements.size()>=limits.maximumDistinctReferences||!charge(768,error))return fail(error,"RECOVERY_REFERENCE_LIMIT");
                bindingRequirements.insert(k,{p,r,point,binding,channel,n});
            }else bindingRequirements[k].required=true;
        }
        return node(from,n,error);
    }
    bool pointProvenance(const Key &from,QString p,QString r,QString point,QString binding,QString channel,QString n,QString *error){
        check("HISTORICAL_PROVENANCE_REVIEW_REQUIRED");
        if(!historical(from,p,r,point,binding,channel,error)||!node(from,n,error))return false;
        if(!r.isEmpty())historicalPublishedRevisions.insert(packageRecoveryEntityKeyString(revision(p,r)));
        if(!binding.isEmpty()||!channel.isEmpty()){
            const auto k=tuple(QJsonArray{p,r,point,binding,channel,n});
            if(!bindingRequirements.contains(k)){
                if(bindingRequirements.size()>=limits.maximumDistinctReferences||!charge(768,error))return fail(error,"RECOVERY_REFERENCE_LIMIT");
                bindingRequirements.insert(k,{p,r,point,binding,channel,n,false});
            }
        }
        return true;
    }
    bool stream(QString participant,QString p,QString n,QString streamId,QString consumer,QString instance,
                quint64 epoch,quint64 sequence,quint64 next,QByteArrayView payload,QString *error){
        const auto encoded=tuple(QJsonArray{participant,p,n,streamId,consumer,instance,QString::number(epoch)});
        auto found=streams.find(encoded);
        if(found==streams.end()){
            if(streams.size()>=limits.maximumStreams||!charge(1024+participant.size()*3+p.size()*3+n.size()*3+streamId.size()*3,error))return fail(error,"RECOVERY_STREAM_LIMIT");
            auto value=std::make_unique<Stream>();value->summary={participant,p,n,streamId,consumer,instance,epoch,0,0,0,0,{}};
            found=streams.emplace(encoded,std::move(value)).first;
        }
        auto &value=*found->second;auto &s=value.summary;
        if(sequence){
            // history_samples' SQL primary key excludes pointId. A second
            // point at the same stream sequence is still a duplicate row.
            if(s.lastSequence&&sequence<=s.lastSequence)return fail(error,"RECOVERY_STREAM_SEQUENCE_DUPLICATE_OR_UNORDERED");
            if((participant==u"event.inputs"||participant==u"alarm.recoveryObservations")&&s.lastSequence&&sequence!=s.lastSequence+1)return fail(error,"RECOVERY_EVENT_STREAM_GAP");
            if(!s.firstSequence)s.firstSequence=sequence;s.lastSequence=sequence;
        }
        if(next){if(s.nextSequence)return fail(error,"RECOVERY_STREAM_CHECKPOINT_DUPLICATE");s.nextSequence=next;}
        if(s.recordCount==std::numeric_limits<quint64>::max())return fail(error,"RECOVERY_STREAM_COUNT_OVERFLOW");++s.recordCount;
        value.digest.addData(payload);value.digest.addData(QByteArrayView("\n",1));return true;
    }
    bool ordinal(QStringView participant,quint64 value,QString *error){
        if(!value||value<=lastOrdinal.value(participant.toString()))return fail(error,"RECOVERY_ARCHIVE_ORDER_INVALID");
        lastOrdinal[participant.toString()]=value;return true;
    }
    bool append(QStringView participant,QByteArrayView bytes,QString *error);
    bool close(quint32 source,bool verify,PackageRecoveryCatalog *out,QString *error);
};

quint64 PackageRecoveryCatalogProjector::metadataBytesUsed()const{return m_impl->metadataBytes;}

bool PackageRecoveryCatalogProjector::Impl::append(QStringView participant,QByteArrayView bytes,QString *error){
    const auto o=QJsonDocument::fromJson(bytes.toByteArray()).object();
    const auto p=text(o,"projectId"),r=text(o,"revisionId");
    const auto payload=participant.toString();
    if(participant.startsWith(u"statistics.")) {
        std::optional<QJsonObject> decoded;
        if(!StatisticsPackageCodec::decode(participant.mid(11),bytes,ProjectPackageImportMode::BackupRestore,&decoded)||!decoded)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto row=decoded->value("record").toObject();const auto cp=text(row,"project_id"),runId=text(row,"run_id"),cr=text(row,"revision_id");
        const auto from=archive(payload,cp,cr);
        check("RESTORED_STATISTICS_REQUIRES_FRESH_COVERAGE");
        if(!historical(from,cp,cr,{},{},{},error))return false;
        if(participant==u"statistics.runs") {
            if(!fact({"statistics.run.exists",cp,runId},QByteArray("1"),error)
                ||!fact({"statistics.run.plan",cp,runId},text(row,"plan_sha256").toLatin1(),error))return false;
            const auto plan=row["plan_bytes"].toObject();
            for(const auto &value:plan["sources"].toArray()) {
                const auto source=value.toObject();
                if(!pointProvenance(from,cp,cr,text(source,"pointId"),text(source,"bindingId"),text(source,"channelId"),text(source,"nodeId"),error))return false;
            }
            for(const auto &value:plan["devices"].toArray()) {
                const auto device=value.toObject();
                if(!ref(from,scoped(QStringLiteral("equipment"),cp,cr,text(device,"equipmentId")),Ref::HistoricalProvenance,error)
                    ||!fact({"statistics.run.device",cp,runId,text(device,"equipmentId")},QByteArray("1"),error))return false;
            }
        } else if(participant==u"statistics.batches") {
            const auto input=row["input_bytes"].toObject();
            if(!relation({"statistics.run.plan",cp,runId},text(input,"planSha256").toLatin1(),"RECOVERY_STATISTICS_PLAN_MISMATCH",error)
                ||!node(from,text(row,"node_id"),error))return false;
        } else if(participant==u"statistics.intervals"||participant==u"statistics.edges") {
            if(!relation({"statistics.run.exists",cp,runId},QByteArray("1"),"RECOVERY_STATISTICS_RUN_MISSING",error)
                ||!relation({"statistics.run.device",cp,runId,text(row,"equipment_id")},QByteArray("1"),"RECOVERY_STATISTICS_DEVICE_MISSING",error))return false;
        }
        return true;
    }
    for(const auto kind:{u"batch",u"node",u"operation"})if(participant==PublicationBatchPackageCodec::descriptor(kind).participantId){
        std::optional<QJsonObject> decoded;if(!PublicationBatchPackageCodec::decode(kind,bytes,ProjectPackageImportMode::BackupRestore,&decoded)||!decoded)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto row=*decoded;const auto cp=text(row,"projectId"),batch=text(row,"batchId"),cr=text(row,"revisionId");
        const auto from=kind==QStringView(u"batch")?global(QStringLiteral("publication_batch"),batch):kind==QStringView(u"node")?scoped(QStringLiteral("publication_batch_node"),cp,cr,text(row,"nodeId"),batch):scoped(QStringLiteral("publication_batch_operation"),cp,{},text(row,"operationId"));
        if(!entity(from,participant,row,Class::RuntimeBoundary,error)||!ref(from,project(cp),Ref::HistoricalProvenance,error))return false;
        check("RESTORED_PUBLICATION_BATCHES_ARE_ARCHIVAL_ONLY");
        const auto batchIdentity=digest(QJsonObject{{"projectId",cp}});
        if(kind==QStringView(u"batch")){
            if(!fact({"publication.batch.identity",batch},batchIdentity,error)||!historical(from,cp,cr,{},{},{},error)||!ref(from,global(QStringLiteral("historical_actor"),text(row,"initiatedBy")),Ref::HistoricalProvenance,error))return false;
            if(!fact({"publication.batch.frozen",batch},digest(QJsonObject{{"projectId",cp},{"revisionId",cr},{"sourceRowVersion",row["sourceRowVersion"]},{"initiatedBy",row["initiatedBy"]},{"expectedActualRevision",row["expectedActualRevision"]}}),error))return false;
            for(const auto &value:row["nodeIds"].toArray()){
                const auto nodeId=value.toString();const auto proof=digest(QJsonObject{{"projectId",cp},{"revisionId",cr},{"nodeId",nodeId}});
                if(!fact({"publication.batch.allowed",batch,nodeId},proof,error)||!relation({"publication.batch.member",batch,nodeId},proof,"PUBLICATION_BATCH_MEMBER_MISSING_OR_CHANGED",error))return false;
            }
        }else{
            if(!relation({"publication.batch.identity",batch},batchIdentity,"PUBLICATION_BATCH_HEADER_MISSING_OR_CHANGED",error))return false;
            if(kind==QStringView(u"node")){
                const auto nodeId=text(row,"nodeId");const auto proof=digest(QJsonObject{{"projectId",cp},{"revisionId",cr},{"nodeId",nodeId}});
                if(!fact({"publication.batch.member",batch,nodeId},proof,error)||!relation({"publication.batch.allowed",batch,nodeId},proof,"PUBLICATION_BATCH_EXTRA_MEMBER",error)||!relation({"publication.task.identity",text(row,"publicationId")},proof,"PUBLICATION_BATCH_TASK_MISSING_OR_CHANGED",error)||!node(from,nodeId,error))return false;
                QJsonObject frozen;for(const auto &field:{"projectId","revisionId","sourceRowVersion","initiatedBy","expectedActualRevision"})frozen[field]=row[field];
                if(!relation({"publication.batch.frozen",batch},digest(frozen),"PUBLICATION_BATCH_FROZEN_SOURCE_CHANGED",error))return false;
                for(const auto &field:{"nodeId","artifactRowVersion","modelSha256"})frozen[field]=row[field];
                if(!relation({"publication.task.frozen",text(row,"publicationId")},digest(frozen),"PUBLICATION_BATCH_TASK_ARTIFACT_CHANGED",error))return false;
            }else if(!ref(from,global(QStringLiteral("historical_actor"),text(row,"actorId")),Ref::HistoricalProvenance,error))return false;
        }
        return true;
    }
    if(participant==u"project.metadata"){
        const auto k=project(p);if(!entity(k,participant,o,Class::Configuration,error))return false;
        if(!charge(256+p.size()*3,error))return false;
        catalog.projects.append({p,text(o,"status"),text(o,"activeRevisionId"),number(o,"rowVersion")});

        return text(o,"activeRevisionId").isEmpty()||ref(k,revision(p,text(o,"activeRevisionId")),Ref::Required,error);
    }
    if(participant==u"project.revisions"){
        const auto k=revision(p,text(o,"revisionId"));if(!entity(k,participant,o,Class::Configuration,error)||!parent(k,p,{},error))return false;
        if(!entity(scoped(QStringLiteral("revision_number"),p,{},text(o,"revisionNumber")),participant,o,Class::Configuration,error))return false;
        revisionStatus[packageRecoveryEntityKeyString(k)]=text(o,"status");
        if(text(o,"status")==u"draft")check("DRAFT_SOURCE_SEMANTICS_REVIEW_REQUIRED");
        if(!text(o,"forwardRuntimeModelBase64").isEmpty())check("DERIVED_RUNTIME_ARTIFACT_REBUILD_REQUIRED");
        return text(o,"basedOnRevisionId").isEmpty()||ref(k,revision(p,text(o,"basedOnRevisionId")),Ref::Required,error);
    }
    if(participant==u"project.engineeringPointBaselines") {
        const auto k=scoped(QStringLiteral("engineering_point_baseline"),p,r,text(o,"pointId"));
        if(!entity(k,participant,o,Class::Configuration,error)||!parent(k,p,r,error)
            ||!ref(k,scoped(QStringLiteral("engineering_setup"),p,r,QStringLiteral("setup")),Ref::Required,error))return false;
        const auto key=tuple({p,r});if(!baselineProofs.contains(key)&&!charge(256,error))return false;
        if(++baselineProofs[key].actual>100000)return fail(error,"RECOVERY_BASELINE_BUDGET");
        const auto origin=o["origin"].toObject();
        if(!fact({"engineering.baseline.source",p,r,text(origin,"channelId"),text(origin,"sourcePointKey")},digest(QJsonObject{{"pointId",o["pointId"]}}),error))return false;
        // Source evidence may outlive manual point removal; it is not live scope.
        for(const auto &pair:{qMakePair("channelId","channel"),qMakePair("equipmentId","equipment"),qMakePair("stationId","station")})
            if(!ref(k,scoped(QLatin1String(pair.second),p,r,text(origin,pair.first)),Ref::HistoricalProvenance,error))return false;
        return true;
    }
    if(participant==u"project.engineeringSetups"){
        const auto k=scoped(QStringLiteral("engineering_setup"),p,r,QStringLiteral("setup"));
        if(!entity(k,participant,o,Class::Configuration,error)||!parent(k,p,r,error))return false;
        const auto setup=o["setup"].toObject();
        for(const auto &value:setup["auxiliarySites"].toObject()["models"].toArray()){
            const auto model=value.toObject();
            if(!ref(k,scoped(QStringLiteral("station"),p,r,text(model,"stationId")),Ref::Required,error))return false;
            for(const auto &pin:model["anchors"].toArray())
                if(!ref(k,scoped(QStringLiteral("equipment"),p,r,text(pin.toObject(),"equipmentId")),Ref::Required,error))return false;
        }
        for(const auto &v:setup["sources"].toArray()){
            const auto source=v.toObject();if(!node(k,text(source,"nodeId"),error))return false;
        }
        // Previous generator baselines are provenance, not additional live entities.
        const auto g=setup["generated"].toObject();
        const auto baselineKey=tuple({p,r});if(!baselineProofs.contains(baselineKey)&&!charge(256,error))return false;
        baselineProofs[baselineKey].declared=g.contains("pointStorage")?g["pointStorage"].toObject()["count"].toInt():0;
        for(const auto &kind:{"channels","points","equipment","screens"}){
            const auto values=g[QLatin1String(kind)].toObject();
            const auto type=QByteArrayView(kind)==QByteArrayView("channels",8)?QStringLiteral("channel"):QByteArrayView(kind)==QByteArrayView("points",6)?QStringLiteral("logical_point"):QByteArrayView(kind)==QByteArrayView("equipment",9)?QStringLiteral("equipment"):QStringLiteral("screen");
            for(auto i=values.begin();i!=values.end();++i)if(!ref(k,scoped(type,p,r,i.key()),Ref::HistoricalProvenance,error))return false;
        }
        check("ENGINEERING_IMPORTED_SOURCE_REVIEW_REQUIRED");return true;
    }
    if(participant==u"project.channels"){
        const auto k=scoped(QStringLiteral("channel"),p,r,text(o,"channelId"));
        if(!entity(k,participant,o,Class::Configuration,error)||!parent(k,p,r,error)||!node(k,text(o,"nodeId"),error))return false;
        channelNodes[packageRecoveryEntityKeyString(k)]=text(o,"nodeId");return true;
    }
    if(participant==u"project.logicalPoints"){
        const auto point=text(o,"pointId");const auto k=scoped(QStringLiteral("logical_point"),p,r,point);
        if(!entity(k,participant,o,Class::Configuration,error)||!parent(k,p,r,error))return false;
        for(const auto &value:o["iec104Inputs"].toArray()){
            const auto input=value.toObject();const auto binding=text(input,"bindingId"),channel=text(input,"channelId");
            if (input["enabled"].toBool()) acquiredPoints.insert(tuple({p,r,point}));
            const auto b=scoped(QStringLiteral("source_binding"),p,r,binding,point);
            if(!entity(b,participant,input,Class::Configuration,error,nullptr)||!ref(b,k,Ref::Required,error)
                ||!required(b,scoped(QStringLiteral("channel"),p,r,channel),input["enabled"].toBool(),error))return false;
            bindings[packageRecoveryEntityKeyString(b)]={point,channel,{},input["enabled"].toBool()};
        }
        return true;
    }
    if(participant==u"equipment.pointAssignments") {
        const auto body=o["assignments"].toObject();const auto k=scoped(QStringLiteral("point_assignment_set"),p,r,"assignments");
        if(o["recordType"]=="pointAssignmentsSegment") {
            const auto key=tuple({p,r});const auto part=o["segment"].toObject();const int index=part["index"].toInt(),total=part["totalCount"].toInt();
            if(!assignmentSegments.contains(key)) {
                if(!charge(512,error))return false;
                const QJsonObject header{{"projectId",p},{"revisionId",r},{"rowVersion",o["rowVersion"]},{"totalCount",total}};
                if(!entity(k,participant,header,Class::Configuration,error)||!parent(k,p,r,error))return false;
                assignmentSegments[key].total=total;assignmentSegments[key].version=text(o,"rowVersion");
            }
            auto &proof=assignmentSegments[key];const auto rows=body["assignments"].toArray();
            if(proof.total!=total||proof.version!=text(o,"rowVersion")||proof.ranges.contains(index)||!charge(512,error))return fail(error,"RECOVERY_ASSIGNMENT_SEGMENT_CONFLICT");
            proof.rows+=rows.size();proof.ranges[index]={text(rows.first().toObject(),"pointId"),text(rows.last().toObject(),"pointId")};
        } else if(!entity(k,participant,o,Class::Configuration,error)||!parent(k,p,r,error))return false;
        for(const auto &value:body["assignments"].toArray()) {
            const auto row=value.toObject();const auto point=text(row,"pointId");const auto key=scoped(QStringLiteral("point_assignment"),p,r,point);
            if(!entity(key,participant,row,Class::Configuration,error)||!ref(key,k,Ref::Required,error)||!ref(key,scoped(QStringLiteral("logical_point"),p,r,point),Ref::Required,error))return false;
            const auto type=text(row,"ownerType");if(type!=u"unassigned"&&!ref(key,scoped(type,p,r,text(row,"ownerId")),Ref::Required,error))return false;
        }
        check("RESTORED_POINT_OWNERSHIP_REQUIRES_NEW_SCOPE_PLAN");return true;
    }
    if(participant==u"equipment.scopeSecurity") {
        const auto body=o["record"].toObject();const auto kind=text(o,"kind");const auto from=archive(payload,p);
        if(kind==u"head") {
            const auto key=scoped(QStringLiteral("scope_security_head"),p,{},"head");
            if(!entity(key,participant,body,Class::RuntimeBoundary,error,nullptr)||!ref(key,project(p),Ref::Required,error))return false;
            const auto version=text(body,"graphVersion");scopeHeadVersions[p]=version;scopeHeadRevisions[p]=text(body,"revisionId");
            if(version!=u"0"&&(!ref(key,scoped(QStringLiteral("scope_graph"),p,{},version),Ref::Required,error)||!relation({"scope.graph",p,version},text(body,"contentSha256").toLatin1(),"RECOVERY_SCOPE_HEAD_DIGEST_MISMATCH",error)))return false;
        } else if(kind==u"graph") {
            const auto graph=body["graph"].toObject();const auto version=text(graph,"graphVersion"),revisionId=text(graph,"revisionId");const auto key=scoped(QStringLiteral("scope_graph"),p,{},version);
            identity::ScopeGraph decoded;
            if(!identity::decodeScopeGraph(QJsonDocument(graph).toJson(QJsonDocument::Compact),&decoded))return fail(error,"RECOVERY_SCOPE_GRAPH_INVALID");
            QJsonArray normalizedPoints;
            for(const auto &point:decoded.points)normalizedPoints.append(QJsonObject{{"pointId",point.pointId},{"ownerType",identity::pointOwnerTypeName(point.ownerType)},{"ownerId",point.ownerId},{"tombstone",point.tombstone}});
            if(!entity(key,participant,body,Class::RuntimeBoundary,error,nullptr)||!parent(key,p,revisionId,error)||!fact({"scope.graph",p,version},text(body,"contentSha256").toLatin1(),error)||!fact({"scope.points",p,version},digest(normalizedPoints),error))return false;
            auto &resources=scopeGraphResources[tuple({p,version})];
            for(const auto &field:{"stations","areas","equipment"})for(const auto &value:graph[QLatin1String(field)].toArray()) {
                const auto type=QByteArrayView(field)==QByteArrayView("stations",8)?QStringLiteral("station"):QByteArrayView(field)==QByteArrayView("areas",5)?QStringLiteral("area"):QStringLiteral("equipment");
                const auto local=text(value.toObject(),type==u"station"?"stationId":type==u"area"?"areaId":"equipmentId");
                if(!charge(256+quint64(local.size())*3,error))return false;resources.append({type,local});
            }
            for(const auto &value:normalizedPoints) {const auto row=value.toObject();if(!fact({"scope.point",p,version,text(row,"pointId")},digest(row),error)||(!row["tombstone"].toBool()&&!ref(key,scoped(QStringLiteral("logical_point"),p,revisionId,text(row,"pointId")),Ref::Required,error)))return false;}
        } else {
            auto row=body;const auto version=row.take("graphVersion").toString();const auto point=text(row,"pointId");
            const auto key=scoped(QStringLiteral("scope_security_point"),p,{},point);if(!entity(key,participant,body,Class::RuntimeBoundary,error,nullptr)||!ref(key,scoped(QStringLiteral("scope_graph"),p,{},version),Ref::Required,error))return false;
            if(scopeCurrentPoints[p].contains(point)||!charge(512,error))return fail(error,"RECOVERY_SCOPE_POINT_DUPLICATE");scopeCurrentPoints[p].insert(point,row);scopeCurrentPointVersions[p].insert(version);
            if(!relation({"scope.point",p,version,point},digest(row),"RECOVERY_SCOPE_POINT_GRAPH_MISMATCH",error))return false;
        }
        check("RESTORED_SECURITY_GRAPH_IS_ARCHIVE_NOT_CURRENT_TRUST");return true;
    }
    if(participant==u"equipment.scopePlans"||participant==u"equipment.scopeOperations") {
        const auto body=o["record"].toObject();const auto revisionId=text(body,"revisionId");const auto from=archive(payload,p,revisionId);
        const auto id=text(body,participant==u"equipment.scopePlans"?"planId":"operationId");
        if(!fact({participant.toString(),p,id},digest(o),error)||!historical(from,p,revisionId,{},{},{},error)||!ref(from,global(QStringLiteral("historical_actor"),text(body,"actorUserId")),Ref::HistoricalProvenance,error))return false;
        if(participant==u"equipment.scopePlans")for(const auto &value:body["expansions"].toArray()) {const auto expansion=value.toObject();if(!ref(from,global(QStringLiteral("historical_scope_binding"),text(expansion,"bindingId")),Ref::HistoricalProvenance,error))return false;}
        check("RESTORED_SCOPE_CONFIRMATIONS_NEVER_AUTHORIZE_TARGET");return true;
    }
    if(participant==u"identity.accounts"){
        const auto user=text(o,"userId");const auto k=global(QStringLiteral("human_user"),user);
        if(!entity(k,participant,o,Class::Identity,error)||!charge(512,error))return false;
        const auto credential=o["credential"].toObject();const auto pepper=text(credential,"pepperRef");
        catalog.identities.append({user,QStringLiteral("human_user"),QCryptographicHash::hash(text(o,"usernameNormalized").toUtf8(),QCryptographicHash::Sha256).toHex(),number(o,"authzVersion"),o["credentialIncluded"].toBool(),pepper});
        if(!pepper.isEmpty()&&!secrets.contains(pepper)){
            if(secrets.size()>=10000||!charge(256+pepper.size()*3,error))return fail(error,"RECOVERY_SECRET_REFERENCE_LIMIT");secrets.insert(pepper);
        }return true;
    }
    if(participant==u"identity.systemSubjects"){
        const auto system=text(o,"systemId");const auto k=global(QStringLiteral("system_subject"),system);
        if(!entity(k,participant,o,Class::Identity,error)||!parent(k,p,{},error)||!charge(512,error)||!node(k,text(o,"nodeId"),error))return false;
        catalog.identities.append({system,QStringLiteral("system_subject"),{},number(o,"authzVersion"),false,{}});
        systemProjects[system]=p;
        if(!text(o,"channelId").isEmpty()&&!required(k,scoped(QStringLiteral("channel"),p,{},text(o,"channelId")),o["enabled"].toBool(),error))return false;
        if(!text(o,"peerIdentity").isEmpty()&&!ref(k,global(QStringLiteral("peer_identity"),tuple(QJsonArray{text(o,"peerIdentity"),text(o,"trustMode")})),Ref::ExternalTrust,error))return false;
        return true;
    }
    if(participant==u"identity.authorization"){
        authorizationPayloadVersions.insert(o.value("schemaVersion").toInt());
        for (const auto &value : o["bindings"].toArray())
            if (value.toObject().value("scopeMatchPolicy") == QJsonValue("descendant_read_v1"))
                check("INHERITED_SCOPE_TARGET_REVIEW_REQUIRED");
        for(const auto &value:o["roles"].toArray()){
            const auto role=value.toObject();const auto id=text(role,"roleId");const auto k=global(QStringLiteral("role"),id);
            if(!entity(k,participant,role,Class::Identity,error))return false;
            for(const auto &field: {"permissions","delegablePermissions"})for(const auto &permission:role[QLatin1String(field)].toArray()){
                const auto kind=QString::fromLatin1(QByteArrayView(field)==QByteArrayView("permissions",11)?"role_permission":"role_delegable_permission");
                const auto local=permission.toString().size()<=64?permission.toString():tuple(QJsonArray{permission});
                const auto sub=scoped(kind,{},{},local,id);
                if(!entity(sub,participant,QJsonObject{{"roleId",id},{"permission",permission}},Class::Identity,error,nullptr)||!ref(sub,k,Ref::Required,error))return false;
                check("PERMISSION_DICTIONARY_REVIEW_REQUIRED");
            }
        }
        for(const auto &value:o["bindings"].toArray()){
            const auto b=value.toObject();const auto k=global(QStringLiteral("role_binding"),text(b,"bindingId"));
            const auto bp=text(b,"projectId");const bool enabled=b["enabled"].toBool();
            if(!entity(k,participant,b,Class::Identity,error)||!parent(k,bp,{},error)
                ||!ref(k,global(QStringLiteral("role"),text(b,"roleId")),Ref::Required,error)
                ||!ref(k,global(text(b,"subjectType")==u"human_user"?QStringLiteral("human_user"):QStringLiteral("system_subject"),text(b,"subjectId")),Ref::Required,error))return false;
            if(text(b,"subjectType")!=u"human_user"){
                const auto system=text(b,"subjectId");if(bindingSystemProjects.contains(system)&&bindingSystemProjects[system]!=bp)return fail(error,"RECOVERY_SYSTEM_PROJECT_MISMATCH");
                bindingSystemProjects[system]=bp;
            }
            const auto scope=text(b,"scopeType"),sid=text(b,"scopeId");
            if(scope==u"point"&&o.value("schemaVersion").toInt()>=3) {
                const auto target=scoped(QStringLiteral("scope_security_point"),bp,{},sid);
                if(enabled&&text(b,"scopeMatchPolicy")==u"exact_v1")
                    scopeLegacyExactPoints.insert(packageRecoveryEntityKeyString(target));
                if(!required(k,target,enabled,error))return false;
            } else if(o.value("schemaVersion").toInt()>=3&&text(b,"scopeMatchPolicy")==u"descendant_read_v1"&&scope!=u"project") {
                if(!required(k,scoped("scope_security_"+scope,bp,{},sid),enabled,error))return false;
            } else if(scope!=u"project"&&!required(k,scoped(scope==u"point"?QStringLiteral("logical_point"):scope,bp,{},sid),enabled,error))return false;
        }
        return true;
    }
    if(participant==u"identity.projectDirectory"){
        for(const auto &field: {"userIds","roleIds"})for(const auto &value:o[QLatin1String(field)].toArray()){
            const bool user=QByteArrayView(field)==QByteArrayView("userIds",7);
            const auto k=scoped(user?QStringLiteral("project_user"):QStringLiteral("project_role"),p,{},value.toString());
            if(!entity(k,participant,QJsonObject{{"projectId",p},{"memberId",value}},Class::Identity,error,nullptr)
                ||!parent(k,p,{},error)||!ref(k,global(user?QStringLiteral("human_user"):QStringLiteral("role"),value.toString()),Ref::Required,error))return false;
        }
        return true;
    }
    if(participant==u"equipment.directory"){
        const auto k=scoped(QStringLiteral("equipment_directory"),p,r,QStringLiteral("directory"));
        if(!entity(k,participant,o,Class::Configuration,error)||!parent(k,p,r,error))return false;
        const auto directory=o["directory"].toObject();
        for(const auto&value:directory["projectTemplates"].toObject()["versions"].toArray()) {
            const auto version=value.toObject();const auto key=scoped(QStringLiteral("equipment_template_version"),p,r,text(version,"versionId"),tuple(QJsonArray{text(version,"templateId")}));
            if(!entity(key,participant,version,Class::Configuration,error,nullptr)||!ref(key,k,Ref::Required,error))return false;
        }
        for(const auto &value:directory["stations"].toArray()){
            const auto item=value.toObject();const auto sub=scoped(QStringLiteral("station"),p,r,text(item,"stationId"));
            if(!entity(sub,participant,item,Class::Configuration,error,nullptr)||!ref(sub,k,Ref::Required,error))return false;
        }
        for(const auto &value:directory["areas"].toArray()){
            const auto item=value.toObject();const auto sub=scoped(QStringLiteral("area"),p,r,text(item,"areaId"));
            if(!entity(sub,participant,item,Class::Configuration,error,nullptr)||!ref(sub,scoped(QStringLiteral("station"),p,r,text(item,"stationId")),Ref::Required,error))return false;
            if(!text(item,"parentAreaId").isEmpty()&&!ref(sub,scoped(QStringLiteral("area"),p,r,text(item,"parentAreaId")),Ref::Required,error))return false;
        }
        for(const auto &value:directory["equipment"].toArray()){
            const auto item=value.toObject();const auto eq=text(item,"equipmentId");const auto sub=scoped(QStringLiteral("equipment"),p,r,eq);
            if(!entity(sub,participant,item,Class::Configuration,error,nullptr)||!ref(sub,scoped(QStringLiteral("station"),p,r,text(item,"stationId")),Ref::Required,error))return false;
            if(!text(item,"areaId").isEmpty()&&!ref(sub,scoped(QStringLiteral("area"),p,r,text(item,"areaId")),Ref::Required,error))return false;
            if(item.contains("projectTemplate")) {
                const auto pin=item["projectTemplate"].toObject();
                if(!ref(sub,scoped(QStringLiteral("equipment_template_version"),p,r,text(pin,"versionId"),tuple(QJsonArray{text(pin,"templateId")})),Ref::Required,error))return false;
                for(const auto&pair:{qMakePair(QStringLiteral("slots"),QStringLiteral("slotId")),qMakePair(QStringLiteral("attributes"),QStringLiteral("attributeId"))})
                    for(const auto&value:pin[pair.first].toArray())if(!ref(sub,scoped(pair.first==u"slots"?QStringLiteral("equipment_slot"):QStringLiteral("equipment_attribute"),p,r,text(value.toObject(),pair.second.toLatin1().constData()),tuple(QJsonArray{eq})),Ref::Required,error))return false;
            }
            if(item.contains("cardTemplate"))
                for(const auto &role:item["cardTemplate"].toObject()["roles"].toArray())
                    if(!ref(sub,scoped(QStringLiteral("equipment_slot"),p,r,text(role.toObject(),"slotId"),tuple(QJsonArray{eq})),Ref::Required,error))return false;
            if(item.contains("auxiliaryMonitoring")){
                const auto monitoring=item["auxiliaryMonitoring"].toObject();
                if(!text(monitoring,"zoneAreaId").isEmpty()&&!ref(sub,scoped(QStringLiteral("area"),p,r,text(monitoring,"zoneAreaId")),Ref::Required,error))return false;
                if(!text(monitoring,"controllerEquipmentId").isEmpty()&&!ref(sub,scoped(QStringLiteral("equipment"),p,r,text(monitoring,"controllerEquipmentId")),Ref::Required,error))return false;
                for(const auto &id:monitoring["relatedEquipmentIds"].toArray())
                    if(!ref(sub,scoped(QStringLiteral("equipment"),p,r,id.toString()),Ref::Required,error))return false;
                for(const auto &signal:monitoring["signals"].toArray())
                    if(!ref(sub,scoped(QStringLiteral("equipment_slot"),p,r,text(signal.toObject(),"slotId"),tuple(QJsonArray{eq})),Ref::Required,error))return false;
            }
            for(const auto &field:{"attributeDefinitions","slots","pointBindings"})for(const auto &entry:item[QLatin1String(field)].toArray()){
                const auto leaf=entry.toObject();const QString fieldName=QString::fromLatin1(field);
                const auto kind=fieldName==u"slots"?QStringLiteral("equipment_slot"):fieldName==u"pointBindings"?QStringLiteral("equipment_binding"):QStringLiteral("equipment_attribute");
                const auto local=text(leaf,fieldName==u"slots"?"slotId":fieldName==u"pointBindings"?"bindingId":"attributeId");
                const auto owner=tuple(QJsonArray{eq});const auto leafKey=scoped(kind,p,r,local,owner);
                if(!entity(leafKey,participant,leaf,Class::Configuration,error,nullptr)||!ref(leafKey,sub,Ref::Required,error))return false;
                if(fieldName==u"pointBindings"&&(!ref(leafKey,scoped(QStringLiteral("equipment_slot"),p,r,text(leaf,"slotId"),owner),Ref::Required,error)
                    ||!ref(leafKey,scoped(QStringLiteral("logical_point"),p,r,text(leaf,"pointId")),Ref::Required,error)))return false;
            }
        }
        return true;
    }
    if(participant==u"project.calculationConfiguration"){
        const auto key=scoped(QStringLiteral("calculation_configuration"),p,r,QStringLiteral("configuration"));
        if(!entity(key,participant,o,Class::Configuration,error)||!parent(key,p,r,error))return false;
        for(const auto &value:o["configuration"].toObject()["definitions"].toArray()){
            const auto definition=value.toObject();const auto point=text(definition,"pointId");
            const auto sub=scoped(QStringLiteral("calculation_definition"),p,r,point);
            if(!entity(sub,participant,definition,Class::Configuration,error,nullptr)||!ref(sub,key,Ref::Required,error)
                ||!ref(sub,scoped(QStringLiteral("logical_point"),p,r,point),Ref::Required,error))return false;
            calculationOutputs.insert(tuple({p,r,point}));
            for(const auto &entry:definition["inputs"].toArray()){
                const auto input=entry.toObject();
                if(!ref(sub,scoped(QStringLiteral("logical_point"),p,r,text(input,"pointId")),Ref::Required,error)
                    ||(!text(input,"nodeId").isEmpty()&&!node(sub,text(input,"nodeId"),error)))return false;
            }
        }
        check("RESTORED_CALCULATIONS_REQUIRE_INDEPENDENT_PUBLICATION");return true;
    }
    if(participant==u"project.forwardingConfiguration"){
        const auto k=scoped(QStringLiteral("forwarding_configuration"),p,r,QStringLiteral("configuration"));
        if(!entity(k,participant,o,Class::Configuration,error)||!parent(k,p,r,error))return false;
        const auto configuration=o["configuration"].toObject();
        for(const auto &value:configuration["destinations"].toArray()){
            const auto d=value.toObject();const auto sub=scoped(QStringLiteral("forward_destination"),p,r,text(d,"destinationId"));
            if(!entity(sub,participant,d,Class::Configuration,error,nullptr)||!ref(sub,k,Ref::Required,error)||!node(sub,text(d,"nodeId"),error))return false;
        }
        for(const auto &value:configuration["mappings"].toArray()){
            const auto m=value.toObject();const auto sub=scoped(QStringLiteral("forward_mapping"),p,r,text(m,"mappingId"));
            if(!entity(sub,participant,m,Class::Configuration,error,nullptr)||!ref(sub,scoped(QStringLiteral("forward_destination"),p,r,text(m,"destinationId")),Ref::Required,error)
                ||!required(sub,scoped(QStringLiteral("logical_point"),p,r,text(m,"sourcePointId")),m["enabled"].toBool(),error))return false;
            if(m["sourceKind"]==QJsonValue("calculated")&&!ref(sub,scoped(QStringLiteral("calculation_definition"),p,r,text(m,"sourcePointId")),Ref::Required,error))return false;
        }
        for(const auto &value:configuration["iec104Ranges"].toArray()){
            const auto range=value.toObject();const auto sub=scoped(QStringLiteral("forward_range"),p,r,text(range,"rangeId"));
            if(!entity(sub,participant,range,Class::Configuration,error,nullptr)
                ||!ref(sub,scoped(QStringLiteral("forward_destination"),p,r,text(range,"destinationId")),Ref::Required,error)
                ||!ref(sub,scoped(QStringLiteral("channel"),p,r,text(range,"sourceChannelId")),Ref::Required,error))return false;
        }
        return true;
    }
    if(participant==u"screens.scenes"){
        const auto k=scoped(QStringLiteral("screen"),p,r,text(o,"screenId"));
        if(!entity(k,participant,o,Class::Configuration,error)||!parent(k,p,r,error))return false;
        for(const auto &reference:screens::screenPointReferences(o["scene"].toObject()))
            if(!ref(k,scoped(QStringLiteral("logical_point"),p,r,reference.pointId),Ref::Required,error)||!node(k,reference.nodeId,error))return false;
        const auto scene=o["scene"].toObject(),cad=scene["cadBackground"].toObject();
        if(!cad.isEmpty()&&(!ref(k,scoped(QStringLiteral("station"),p,r,text(cad,"stationId")),Ref::Required,error)
            ||(!text(cad,"areaId").isEmpty()&&!ref(k,scoped(QStringLiteral("area"),p,r,text(cad,"areaId")),Ref::Required,error))))return false;
        for(const auto &v:scene["elements"].toArray()){const auto e=v.toObject();if(e.contains("equipmentId")&&!ref(k,scoped(QStringLiteral("equipment"),p,r,text(e,"equipmentId")),Ref::Required,error))return false;}
        return true;
    }
    if(participant==u"control.targets"){
        const auto record=o["record"].toObject();const auto cp=text(record,"projectId"),cr=text(record,"revisionId");
        const auto k=scoped(QStringLiteral("control_target_set"),cp,cr,QStringLiteral("targets"));
        if(!entity(k,participant,record,Class::Configuration,error)||!parent(k,cp,cr,error))return false;
        for(const auto &value:record["targets"].toArray()){
            const auto target=value.toObject();const auto sub=scoped(QStringLiteral("control_target"),cp,cr,text(target,"targetId"));const bool enabled=target["enabled"].toBool();
            if(!entity(sub,participant,target,Class::Configuration,error,nullptr)
                ||!pointRefs(sub,cp,cr,text(target,"pointId"),text(target,"targetBindingId"),{},text(target,"nodeId"),error,enabled))return false;
            if(!text(target,"equipmentId").isEmpty()&&!required(sub,scoped(QStringLiteral("equipment"),cp,cr,text(target,"equipmentId")),enabled,error))return false;
            if(target.contains("protocolControl")&&!required(sub,scoped(QStringLiteral("channel"),cp,cr,text(target["protocolControl"].toObject(),"channelId")),enabled,error))return false;
            if(target.contains("feedback")){const auto f=target["feedback"].toObject();if(!pointRefs(sub,cp,cr,text(f,"pointId"),text(f,"bindingId"),{},text(target,"nodeId"),error,enabled))return false;}
            for(const auto &condition:target["permissives"].toArray()){
                const auto input=condition.toObject();
                if(!pointRefs(sub,cp,cr,text(input,"pointId"),text(input,"bindingId"),{},target.contains("operation")?text(input,"nodeId"):text(target,"nodeId"),error,enabled))return false;
            }
        }
        for(const auto &value:record["scenes"].toArray()){
            const auto scene=value.toObject();const bool enabled=scene["enabled"].toBool();
            for(const auto &step:scene["steps"].toArray())if(!required(k,scoped(QStringLiteral("control_target"),cp,cr,text(step.toObject(),"targetId")),enabled,error))return false;
            if(scene.contains("trigger")){const auto t=scene["trigger"].toObject();
                if(!pointRefs(k,cp,cr,text(t,"pointId"),text(t,"bindingId"),{},text(t,"nodeId"),error,enabled)
                    ||!required(k,global(QStringLiteral("system_subject"),text(t,"systemId")),enabled,error))return false;
                if(!text(t,"ruleId").isEmpty()&&!required(k,scoped(QStringLiteral("alarm_rule"),cp,cr,text(t,"ruleId")),enabled,error))return false;
            }
        }
        return true;
    }
    if(participant==u"alarm.rules"){
        alarm::AlarmRuleRecord rule;if(!AlarmRulePackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,ReferenceRewriteMap{},&rule))return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto &a=rule.rule;const auto k=scoped(QStringLiteral("alarm_rule"),a.projectId,a.configRevision,a.ruleId);
        if(!entity(k,participant,o,Class::Configuration,error)||!pointRefs(k,a.projectId,a.configRevision,a.pointId,a.bindingId,a.channelId,a.nodeId,error,rule.enabled))return false;
        for(const auto &ref:alarm::alarmRuleReferences(a))if(!required(k,scoped(QStringLiteral("alarm_rule"),a.projectId,a.configRevision,ref.ruleId),rule.enabled,error)
            ||!pointRefs(k,a.projectId,a.configRevision,ref.pointId,ref.bindingId,ref.channelId,a.nodeId,error,rule.enabled))return false;
        if(a.calculation){if(!ref(k,scoped(QStringLiteral("calculation_definition"),a.projectId,a.configRevision,a.pointId),Ref::Required,error))return false;
            for(const auto &id:a.calculation->dependencies)if(!pointRefs(k,a.projectId,a.configRevision,id,{},{},{},error))return false;
            check("CALCULATED_ALARM_DEFINITION_REVALIDATION_REQUIRED");}
        ruleFingerprints[packageRecoveryEntityKeyString(k)]=alarm::alarmRuleFingerprint(a);return true;
    }
    if(participant==u"project.runtimeBundles"){
        RuntimeBundleArtifact a;if(!RuntimeBundlePackageCodec::decode(bytes,&a))return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto n=a.plan.nodeId;const auto k=scoped(QStringLiteral("runtime_bundle"),p,r,n);
        if(!entity(k,participant,o,Class::DerivedArtifact,error)||!parent(k,p,r,error)||!node(k,n,error))return false;
        for(const auto &partition:a.plan.partitions)for(const auto &point:partition.points)
            if(!pointRefs(k,p,r,point.pointId,point.bindingId,point.channelId,n,error))return false;
        for(qsizetype i=0;i<a.bundle.manifest.blocks.size();++i){
            const auto b=scoped(QStringLiteral("runtime_bundle_block"),p,r,n,QString::number(i));
            if(!ref(k,b,Ref::Required,error)||!relation({"runtime.bundle.block",tuple({p,r,n,QString::number(i)})},a.bundle.manifest.blocks[i].sha256,"RUNTIME_BUNDLE_BLOCK_MISSING_OR_CHANGED",error))return false;
        }
        check("DERIVED_RUNTIME_ARTIFACT_REBUILD_REQUIRED");return true;
    }
    if(participant==u"project.runtimeBundleBlocks"){
        RuntimeBundleBlockRecord b;if(!RuntimeBundlePackageCodec::decodeBlock(bytes,&b))return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto k=scoped(QStringLiteral("runtime_bundle_block"),p,r,b.nodeId,QString::number(b.index));
        return entity(k,participant,o,Class::DerivedArtifact,error,nullptr)
            &&ref(k,scoped(QStringLiteral("runtime_bundle"),p,r,b.nodeId),Ref::Required,error)
            &&fact({"runtime.bundle.block",tuple({p,r,b.nodeId,QString::number(b.index)})},QCryptographicHash::hash(b.bytes,QCryptographicHash::Sha256).toHex(),error);
    }
    if(participant==u"project.nodeRuntimeArtifacts"){
        const auto k=scoped(QStringLiteral("node_runtime_artifact"),p,r,text(o,"nodeId"));
        check("DERIVED_RUNTIME_ARTIFACT_REBUILD_REQUIRED");return entity(k,participant,o,Class::DerivedArtifact,error)&&parent(k,p,r,error)&&node(k,text(o,"nodeId"),error);
    }
    if(participant==u"event.inputStreamCheckpoints"||participant==u"event.consumerCheckpoints"){
        const auto n=text(o,"nodeId"),s=text(o,"streamId"),consumer=text(o,"consumerId");
        const auto streamOwner=tuple(QJsonArray{n,s});
        const auto k=scoped(participant==u"event.inputStreamCheckpoints"?QStringLiteral("event_input_stream"):QStringLiteral("event_consumer_checkpoint"),p,{},consumer.isEmpty()?streamOwner:consumer,consumer.isEmpty()?QString{}:streamOwner);
        if(!entity(k,participant,o,Class::RuntimeBoundary,error,participant==u"event.consumerCheckpoints"?"rowVersion":nullptr)
            ||!parent(k,p,{},error)||!node(k,n,error))return false;
        const auto lower=o.contains("retainedFrom")?number(o,"retainedFrom"):1;const auto lowerKey=tuple({p,n,s,consumer});if(eventDeclaredLowers.contains(lowerKey)||!charge(256,error))return fail(error,"RECOVERY_RETENTION_DECLARED_BOUND_DUPLICATE");eventDeclaredLowers.insert(lowerKey,lower);
        if(!consumer.isEmpty()&&!ref(k,scoped(QStringLiteral("event_input_stream"),p,{},streamOwner),Ref::Required,error))return false;
        if(!consumer.isEmpty()&&lower>1&&!eventCheckpointRelations(k,p,n,s,consumer,QByteArray::fromBase64(text(o,"stateBase64").toLatin1()),error))return false;
        return stream(payload,p,n,s,consumer,{},0,0,number(o,"nextSequence"),bytes,error);
    }
    if(participant==u"event.inputs"){
        const auto n=text(o,"nodeId"),s=text(o,"streamId");
        for(const auto &value:o["events"].toArray()){
            integration::forward_::ForwardEvent e;if(!integration::forward_::EventBatchCodec::decodeEvent(value.toObject(),&e))return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
            const auto from=archive(payload,p,e.effectiveConfigRevision);
            if(!fact({"event.input",p,n,s,QString::number(e.sequence)},digest(value),error)
                ||!fact({"event.identity",p,n,e.eventId},digest(QJsonArray{s,QString::number(e.sequence)}),error)
                ||!pointProvenance(from,p,e.effectiveConfigRevision,e.pointId.value_or(QString{}),e.bindingId.value_or(QString{}),e.channelId,n,error)
                ||!stream(payload,p,n,s,{},{},0,e.sequence,0,json(value),error))return false;
        }
        check("HISTORICAL_NATURAL_KEY_DEDUP_NOT_PROVEN");return true;
    }
    if(participant==u"history.automaticCleanup") {
        if(!AutomaticHistoryPackageCodec::valid(o))return fail(error,"RECOVERY_AUTOMATIC_HISTORY_INVALID");
        const auto projectId=text(o,"projectId"), revision=text(o,"revisionId");
        const auto key=scoped(QStringLiteral("history_automatic_cleanup"),projectId,{},projectId);
        return entity(key,participant,o,Class::RuntimeBoundary,error,nullptr)
            && parent(key,projectId,revision,error);
    }
    if(participant==u"history.retentionTasks") {
        history::RetentionTaskRecord record;if(!history::decodeRetentionTaskRecord(bytes,&record)||RetentionTaskPackageCodec::encode(record).isEmpty())return fail(error,"RECOVERY_RETENTION_TYPED_INVALID");const auto prior=retentionProof.metadataBytes();if(!retentionProof.observe(record,error)||!charge(retentionProof.metadataBytes()-prior,error))return false;
        const auto &t=record.target;const auto from=global(QStringLiteral("history_retention_task"),tuple({record.recordType,record.recordId}));if(!entity(from,participant,o,Class::RuntimeBoundary,error)||(!t.projectId.isEmpty()&&!parent(from,t.projectId,{},error))||!node(from,t.nodeId,error))return false;
        const auto retentionRef=[&](const QString &kind,const QString &id){return id.isEmpty()||ref(from,global(QStringLiteral("history_retention_task"),tuple({kind,id})),Ref::Required,error);};
        if((record.recordType==u"rawHead"&&(!retentionRef("task",text(record.payload,"lastTaskId"))||!retentionRef("chunk",text(record.payload,"lastChunkId"))))||((record.recordType==u"chunk"||record.recordType==u"rawBaseline"||record.recordType==u"rawBaselineArchive"||record.recordType==u"evidence")&&!retentionRef("task",text(record.payload,"taskId")))||((record.recordType==u"rawBaseline"||record.recordType==u"rawBaselineArchive"||record.recordType==u"evidence")&&!retentionRef("chunk",text(record.payload,"chunkId")))||(record.recordType==u"task"&&(!retentionRef("chunk",text(record.payload,"activeChunkId"))||!retentionRef("chunk",text(record.payload,"lastChunkId"))))||(record.recordType==u"producerInput"&&!retentionRef("producer",text(record.payload,"producerId"))))return false;
        if(record.recordType==u"rawHead"&&t.kind==u"eventInputs"&&!ref(from,scoped(QStringLiteral("event_input_stream"),t.projectId,{},tuple({t.nodeId,t.streamId})),Ref::Required,error))return false;
        if(!t.pointId.isEmpty()&&!ref(from,scoped(QStringLiteral("logical_point"),t.projectId,{},t.pointId),Ref::HistoricalProvenance,error))return false;
        if(record.recordType==u"producerInput"){const auto sample=record.payload["sample"].isNull()?record.payload["sampleIdentity"].toObject():record.payload["sample"].toObject();const auto revision=text(sample,"configRevision");if(!pointProvenance(from,t.projectId,revision,t.pointId,{},{},{},error))return false;for(const auto &dep:sample["dependencies"].toArray())if(!pointProvenance(from,t.projectId,revision,dep.toString(),{},{},{},error))return false;}
        if(record.recordType==u"task"||record.recordType==u"command")if(!ref(from,global(QStringLiteral("historical_actor"),text(record.payload,"actorId")),Ref::HistoricalProvenance,error))return false;
        if(record.recordType==u"rawBaseline"||record.recordType==u"rawBaselineArchive")for(const auto &entry:record.payload["consumers"].toArray()){
            const auto consumer=entry.toObject();const auto bytes=QByteArray::fromBase64(consumer["checkpointBase64"].toString().toLatin1());const auto state=QJsonDocument::fromJson(bytes).object();const auto name=text(consumer,"consumerId");
            if(name==u"history-events-v1"){for(const auto &event:state["points"].toArray()){const auto e=event.toObject();if(!eventRelation(t.projectId,t.nodeId,t.streamId,e,error)||!pointProvenance(from,t.projectId,text(e,"effectiveConfigRevision"),text(e,"pointId"),text(e,"bindingId"),text(e,"channelId"),t.nodeId,error))return false;}}
            else if(name==u"alarm-events-v1"){for(const auto &entry:state["rules"].toArray()){alarm::AlarmRule rule;if(!alarm::decodeAlarmRule(json(entry.toObject()["rule"]),&rule)||!pointProvenance(from,rule.projectId,rule.configRevision,rule.pointId,rule.bindingId,rule.channelId,rule.nodeId,error)||!requireRuleFingerprint(scoped(QStringLiteral("alarm_rule"),rule.projectId,rule.configRevision,rule.ruleId),alarm::alarmRuleFingerprint(rule),error))return fail(error,"RECOVERY_RETENTION_EVENT_RULE_MISMATCH");}}
            else if(name==u"alarm-observation-recovery-v1"){alarm::ObservationRecoveryInstallation receipt;if(!alarm::decodeObservationRecoveryInstallation(bytes,&receipt)||!relation({"observation.consumer",receipt.installationId},digest(QJsonObject{{"streamId",receipt.streamId},{"retainedFrom",QString::number(receipt.consumerRetainedFrom)},{"nextSequence",QString::number(receipt.consumerNextSequence)},{"rowVersion",QString::number(receipt.consumerRowVersion)}}),"RECOVERY_RETENTION_RECEIPT_MISMATCH",error))return false;const auto evidence=record.payload["baselineEvidence"].toObject();const auto opBytes=QByteArray::fromBase64(evidence["recoveryOperationBase64"].toString().toLatin1());alarm::ObservationRecoveryEvidence end;if(!alarm::decodeObservationRecoveryEvidence(QByteArray::fromBase64(evidence["recoveryEndEvidenceBase64"].toString().toLatin1()),&end)||!relation({"observation.operation",receipt.operationId},QCryptographicHash::hash(opBytes,QCryptographicHash::Sha256).toHex(),"RECOVERY_RETENTION_OPERATION_MISMATCH",error)||!relation({"observation.anchor.record",QString::number(end.anchor.ordinal)},QCryptographicHash::hash(alarm::encodeAlarmRecoveryAnchorRecord(end.anchor),QCryptographicHash::Sha256).toHex(),"RECOVERY_RETENTION_END_ANCHOR_MISMATCH",error))return false;for(const auto &checkpoint:end.checkpoints)if(!relation({"observation.checkpoint.record",checkpoint.checkpointId},QCryptographicHash::hash(alarm::encodeAlarmRecoveryCheckpointRecord(checkpoint),QCryptographicHash::Sha256).toHex(),"RECOVERY_RETENTION_END_CHECKPOINT_MISMATCH",error))return false;if(end.monoBoundary&&!relation({"observation.mono.boundary",end.monoBoundary->boundaryId},QCryptographicHash::hash(alarm::encodeObservationMonoBoundary(*end.monoBoundary),QCryptographicHash::Sha256).toHex(),"RECOVERY_RETENTION_END_MONO_BOUNDARY_MISMATCH",error))return false;}
            else if(name==u"alarm-observation-mono-v1"){alarm::ObservationMonoCheckpoint checkpoint;if(!alarm::decodeObservationMonoCheckpoint(bytes,&checkpoint)||!monoCheckpointRelations(from,checkpoint,error,true))return fail(error,"RECOVERY_RETENTION_MONO_CHECKPOINT_INVALID");alarm::ObservationMonoBoundary baseline;const auto raw=QByteArray::fromBase64(record.payload["baselineEvidence"].toObject()["monoBaselineBoundaryBase64"].toString().toLatin1());if(!alarm::decodeObservationMonoBoundary(raw,&baseline)||!relation({"observation.mono.boundary",baseline.boundaryId},QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex(),"RECOVERY_RETENTION_MONO_BASELINE_MISMATCH",error))return false;}
        }
        if(record.recordType==u"rawBaseline"||record.recordType==u"rawBaselineArchive")for(const auto &entry:record.payload["fixedIntervals"].toArray()){const auto interval=entry.toObject();if(t.kind!=u"recoveryObservations"||interval["ownerKind"]!=QJsonValue("observationRecovery")||!relation({"observation.operation.range",text(interval,"ownerId")},digest(QJsonObject{{"streamId",t.streamId},{"fromSequence",interval["fromSequence"]},{"throughSequence",interval["throughSequence"]}}),"RECOVERY_RETENTION_FIXED_INTERVAL_MISMATCH",error))return fail(error,"RECOVERY_RETENTION_FIXED_INTERVAL_INVALID");}
        if(record.recordType==u"evidence"){
            const auto &v=record.payload;const auto pos=v["position"].toObject();const auto sequence=number(v,"sequence");if(t.kind==u"eventInputs"){
                if(!fact({"event.input",t.projectId,t.nodeId,t.streamId,QString::number(sequence)},text(v,"recordSha256").toLatin1(),error)||!fact({"event.identity",t.projectId,t.nodeId,text(pos,"eventId")},digest(QJsonArray{t.streamId,QString::number(sequence)}),error)||!pointProvenance(from,t.projectId,text(pos,"configRevision"),text(pos,"pointId"),text(pos,"bindingId"),text(pos,"channelId"),t.nodeId,error))return false;
            }else{
                const auto context=pos["context"].toObject();const auto positionKey=tuple({t.streamId,QString::number(sequence)});if(observationPositions.contains(positionKey)||quint64(observationPositions.size())>=limits.maximumDistinctReferences||!charge(1024+json(pos).size(),error))return fail(error,"RECOVERY_OBSERVATION_POSITION_LIMIT");observationPositions.insert(positionKey,{context,number(pos,"storeSequence"),number(pos,"monotonicNanos"),pos["terminal"].toBool(),pos,text(v,"recordSha256").toLatin1(),number(v,"recordBytes")});if(!fact({"observation.raw",t.streamId,QString::number(sequence)},text(v,"recordSha256").toLatin1(),error))return false;
                if(!pointProvenance(from,t.projectId,text(context,"configRevision"),text(pos,"pointId"),text(pos,"bindingId"),text(pos,"channelId"),t.nodeId,error))return false;
            }
        }
        check("RESTORED_RETENTION_COMMANDS_NEVER_AUTHORIZE_DELETION");check("RETAINED_LEAVES_ARE_ARCHIVAL_NOT_REPLAY_INPUT");return true;
    }
    if(participant==u"history.retention") {
        std::optional<history::HistoryRetentionRecord> value;
        if(!HistoryRetentionPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&value)||!value)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto &r=*value;const auto id=tuple({r.tableKind,r.projectId,r.pointId,r.kind,r.recordId});
        const auto from=global(QStringLiteral("history_retention"),id);
        if(!entity(from,participant,o,Class::RuntimeBoundary,error,nullptr))return false;
        if(!r.projectId.isEmpty()&&!parent(from,r.projectId,{},error))return false;
        if(r.tableKind==u"baseline") {
            const auto raw=QByteArray::fromBase64(r.payload["sampleBase64"].toString().toLatin1());
            if(r.kind==u"history") {
                history::HistorySample sample;if(!history::HistorySampleCodec::decode(raw,&sample))return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
                if(!pointProvenance(from,r.projectId,sample.identity.configRevision,r.pointId,sample.point.bindingId,sample.point.channelId,sample.identity.nodeId,error))return false;
                if(sample.calculated)for(const auto &id:(*sample.calculated)["dependencies"].toArray())if(!pointProvenance(from,r.projectId,sample.identity.configRevision,id.toString(),{},{},{},error))return false;
            } else {
                history::EventHistorySample sample;integration::forward_::ForwardEvent event;
                if(!integration::forward_::EventHistorySampleCodec::decode(raw,&sample)||!integration::forward_::EventBatchCodec::decodeEvent(sample.event,&event))return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
                if(!eventRelation(r.projectId,sample.stream.nodeId,sample.stream.streamId,sample.event,error)
                    ||!pointProvenance(from,r.projectId,event.effectiveConfigRevision,r.pointId,event.bindingId.value_or(QString{}),event.channelId,sample.stream.nodeId,error))return false;
            }
        }
        if(r.tableKind==u"operation"&&!ref(from,global(QStringLiteral("historical_actor"),text(r.payload,"actorId")),Ref::HistoricalProvenance,error))return false;
        check("RESTORED_HISTORY_RETENTION_NEVER_AUTHORIZES_DELETION");return true;
    }
    if(participant==u"history.calculatedSamples"){
        std::optional<history::HistorySample> sample;if(!HistorySamplePackageCodec::decodeCalculated(bytes,ProjectPackageImportMode::BackupRestore,&sample)||!sample||!sample->calculated)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto &s=*sample;const auto from=archive(payload,s.identity.projectId,s.identity.configRevision);
        if(!pointProvenance(from,s.identity.projectId,s.identity.configRevision,s.point.pointId,{},{},{},error))return false;
        for(const auto &id:(*s.calculated)["dependencies"].toArray())if(!pointProvenance(from,s.identity.projectId,s.identity.configRevision,id.toString(),{},{},{},error))return false;
        const auto natural=tuple(QJsonArray{s.identity.projectId,s.point.pointId,(*s.calculated)["executionId"],QString::number(s.sequence)});
        check("HISTORICAL_CALCULATION_DEFINITION_AND_EVIDENCE_REVIEW_REQUIRED");return fact({"calculated.history",natural},digest(*s.calculated),error);
    }
    if(participant==u"history.samples"){
        std::optional<history::HistorySample> sample;if(!HistorySamplePackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&sample)||!sample)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto &s=*sample;const auto from=archive(payload,s.identity.projectId,s.identity.configRevision);
        return pointProvenance(from,s.identity.projectId,s.identity.configRevision,s.point.pointId,s.point.bindingId,s.point.channelId,s.identity.nodeId,error)
            &&stream(payload,s.identity.projectId,s.identity.nodeId,s.identity.streamId,{},s.identity.instanceId,s.sessionEpoch,s.sequence,0,bytes,error);
    }
    if(participant==u"history.eventSamples"){
        std::optional<history::EventHistorySample> sample;if(!EventHistorySamplePackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&sample)||!sample)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        integration::forward_::ForwardEvent e;if(!integration::forward_::EventBatchCodec::decodeEvent(sample->event,&e))return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto &s=sample->stream;const auto from=archive(payload,s.projectId,e.effectiveConfigRevision);
        check("HISTORICAL_INPUT_CONTENT_JOIN_NOT_PROVEN");check("HISTORICAL_NATURAL_KEY_DEDUP_NOT_PROVEN");
        return eventRelation(s.projectId,s.nodeId,s.streamId,sample->event,error)
            &&pointProvenance(from,s.projectId,e.effectiveConfigRevision,e.pointId.value_or(QString{}),e.bindingId.value_or(QString{}),e.channelId,s.nodeId,error)
            &&stream(payload,s.projectId,s.nodeId,s.streamId,{},{},0,e.sequence,0,bytes,error);
    }
    if(participant==u"realtime.partitionCheckpoints"){
        std::optional<realtime::PartitionCheckpointRecord> record;
        if(!PartitionCheckpointPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&record)||!record)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto &r=record->value; const auto &c=r.checkpoint;
        realtime::PointPartitionSnapshot snapshot;if(!realtime::validatePointCheckpoint(c,&snapshot))return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto k=scoped(QStringLiteral("partition_checkpoint"),c.projectId,c.configRevision,c.nodeId+":"+r.partitionId);
        if(!entity(k,participant,o,Class::RuntimeBoundary,error,nullptr))return false;
        for(const auto &point:snapshot.points)if(!pointRefs(k,c.projectId,c.configRevision,point.pointId,point.bindingId,point.channelId,c.nodeId,error))return false;
        if (snapshot.coverage) return fail(error, "RECOVERY_PARTITION_COVERAGE_NOT_SUPPORTED");
        check("PARTITION_CHECKPOINT_REQUIRES_PUBLISHED_PLAN_AND_NEW_SESSION");
        return true;
    }
    if(participant==u"realtime.pointCheckpoints"){
        std::optional<realtime::PointCheckpoint> record;if(!PointCheckpointPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&record)||!record)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        realtime::PointPartitionSnapshot snapshot;if(!realtime::validatePointCheckpoint(*record,&snapshot))return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto k=scoped(QStringLiteral("point_checkpoint"),record->projectId,record->configRevision,record->nodeId);
        if(!entity(k,participant,o,Class::RuntimeBoundary,error,nullptr))return false;
        for(const auto &point:snapshot.points)if(!pointRefs(k,record->projectId,record->configRevision,point.pointId,point.bindingId,point.channelId,record->nodeId,error))return false;
        if (snapshot.coverage) for (const auto &entry : snapshot.coverage->entries) {
            const auto &point = entry.binding;
            if (!pointRefs(k, record->projectId, record->configRevision, point.pointId, point.bindingId,
                    point.channelId, record->nodeId, error)) return false;
        }
        return true;
    }
    if(participant==u"alarm.runtimeStates"){
        std::optional<alarm::AlarmRuntimeRecord> value;if(!AlarmRuntimePackageCodec::decodeState(bytes,ProjectPackageImportMode::BackupRestore,&value)||!value)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto &r=value->rule;const auto k=scoped(QStringLiteral("alarm_runtime_state"),r.projectId,r.configRevision,r.ruleId);
        const auto rule=scoped(QStringLiteral("alarm_rule"),r.projectId,r.configRevision,r.ruleId);
        if(!entity(k,participant,o,Class::RuntimeBoundary,error,nullptr)||!ref(k,rule,Ref::Required,error)
            ||!pointRefs(k,r.projectId,r.configRevision,r.pointId,r.bindingId,r.channelId,r.nodeId,error))return false;
        auto &e=catalog.entities[entities.value(packageRecoveryEntityKeyString(k))];
        e.hasRowVersion=value->state.rowVersion>0;e.rowVersion=value->state.rowVersion;
        if(!requireRuleFingerprint(rule,alarm::alarmRuleFingerprint(r),error))return false;
        if(runtimeSources.size()>=limits.maximumEntities||!charge(384,error))return fail(error,"RECOVERY_RUNTIME_SOURCE_LIMIT");runtimeSources.insert(tuple({r.projectId,r.configRevision,r.ruleId}),{value->state.identity.streamId,value->state.identity.instanceId});
        if (value->state.coverageEvidence) {
            for (const auto &id : (*value->state.coverageEvidence)["pointIds"].toArray())
                if (!pointRefs(k, r.projectId, r.configRevision, id.toString(), {}, {}, r.nodeId, error)) return false;
            check("POINT_COVERAGE_RESTORE_STALE_REQUIRES_NEW_SESSION");
        }
        if(value->state.observationEvidence){auto core=alarm::encodeAlarmStateJson(*value)["state"].toObject();for(const auto field:{"rowVersion","acknowledged","acknowledgedBy","acknowledgementId","acknowledgedTime","shelving"})core.remove(field);if(!fact({"alarm.mono.runtimeCore",r.projectId,r.configRevision,r.ruleId},digest(core),error))return false;if(!charge(256,error))return false;runtimeCores.insert(tuple({r.projectId,r.configRevision,r.ruleId}),digest(core));}
        if(r.calculation){for(const auto &id:r.calculation->dependencies)if(!pointRefs(k,r.projectId,r.configRevision,id,{},{},{},error))return false;check("CALCULATED_ALARM_RESTORE_STALE_NO_RAW_REPLAY");}
        if(value->state.composite)for(const auto &operand:value->state.composite->operands){const auto source=scoped(QStringLiteral("alarm_rule"),operand.rule.projectId,operand.rule.configRevision,operand.rule.ruleId);
            if(!ref(k,source,Ref::Required,error)||!requireRuleFingerprint(source,alarm::alarmRuleFingerprint(operand.rule),error))return false;}

        if(!value->state.acknowledgedBy.isEmpty()&&!ref(k,global(QStringLiteral("human_user"),value->state.acknowledgedBy),Ref::HistoricalProvenance,error))return false;
        return true;
    }
    if(participant==u"alarm.recoveryAnchors"){
        std::optional<alarm::AlarmRecoveryAnchorRecord> value;if(!AlarmRecoveryAnchorPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&value)||!value)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto &a=value->anchor;const auto k=scoped(QStringLiteral("alarm_recovery_anchor"),a.identity.projectId,a.identity.configRevision,a.anchorId);
        if(!ordinal(participant,value->ordinal,error)||!entity(k,participant,o,Class::RuntimeBoundary,error,nullptr)||!parent(k,a.identity.projectId,a.identity.configRevision,error)||!node(k,a.identity.nodeId,error))return false;
        const auto ordinalKey=scoped(QStringLiteral("alarm_anchor_ordinal"),{},{},QString::number(value->ordinal));
        if(!entity(ordinalKey,participant,QJsonObject{{"anchorId",a.anchorId},{"projectId",a.identity.projectId}},Class::RuntimeBoundary,error,nullptr))return false;
        if(!fact({"anchor.ordinal",QString::number(value->ordinal)},digest(integration::forward_::AlarmRecoveryAnchorCodec::json(a)),error)
            ||!fact({"anchor.identity",a.identity.projectId,a.identity.nodeId,a.anchorId},digest(QJsonArray{QString::number(value->ordinal)}),error))return false;
        if(!fact({"observation.anchor",QString::number(value->ordinal)},digest(QJsonObject{{"anchorId",a.anchorId},{"projectId",a.identity.projectId},{"nodeId",a.identity.nodeId},{"instanceId",a.identity.instanceId},
            {"configRevision",a.identity.configRevision},{"sessionEpoch",QString::number(a.sessionEpoch)},{"pointStreamId",a.identity.streamId},{"snapshotId",a.snapshotId},{"snapshotChunksSha256",QString::fromLatin1(a.chunksSha256.toHex())},{"captureId",a.captureId}}),error))return false;
        if(!fact({"observation.anchor.record",QString::number(value->ordinal)},QCryptographicHash::hash(alarm::encodeAlarmRecoveryAnchorRecord(*value),QCryptographicHash::Sha256).toHex(),error))return false;
        for(const auto &point:value->snapshot.points)if(!pointRefs(k,a.identity.projectId,a.identity.configRevision,point.pointId,point.bindingId,point.channelId,a.identity.nodeId,error))return false;
        if(value->snapshot.coverage)for(const auto &entry:value->snapshot.coverage->entries){const auto &binding=entry.binding;if(!pointRefs(k,a.identity.projectId,a.identity.configRevision,binding.pointId,binding.bindingId,binding.channelId,a.identity.nodeId,error))return false;}
        for(const auto &rule:value->rules){const auto rk=scoped(QStringLiteral("alarm_rule"),rule.projectId,rule.configRevision,rule.ruleId);if(!ref(k,rk,Ref::Required,error))return false;if(!requireRuleFingerprint(rk,alarm::alarmRuleFingerprint(rule),error))return false;
            if(value->snapshot.coverage&&value->snapshot.coverage->entries.value(rule.pointId).availability!=realtime::PointAvailability::Current){check("POINT_COVERAGE_RECOVERY_REQUIRES_SCOPED_INPUT");continue;}
            const auto pointBytes=alarm::encodeAlarmAnchorPoint(a,value->snapshot.points.value(rule.pointId));
            if(!fact({"anchor.rule",QString::number(value->ordinal),rule.ruleId},digest(QJsonArray{
                QString::fromLatin1(alarm::alarmRuleFingerprint(rule)),
                QString::fromLatin1(QCryptographicHash::hash(pointBytes,QCryptographicHash::Sha256).toHex())}),error))return false;
        }
        check("HISTORICAL_INPUT_CONTENT_JOIN_NOT_PROVEN");return true;
    }
    if(participant==u"alarm.recoveryCheckpoints"){
        std::optional<alarm::AlarmRecoveryCheckpointRecord> value;if(!AlarmRecoveryCheckpointPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&value)||!value)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto &a=value->anchor;const auto &rule=value->runtime.rule;
        const auto k=scoped(QStringLiteral("alarm_recovery_checkpoint"),rule.projectId,rule.configRevision,value->checkpointId);
        if(!entity(k,participant,o,Class::RuntimeBoundary,error,nullptr)||!ref(k,scoped(QStringLiteral("alarm_anchor_ordinal"),{},{},QString::number(value->anchorOrdinal)),Ref::Required,error)
            ||!ref(k,scoped(QStringLiteral("alarm_recovery_anchor"),a.identity.projectId,a.identity.configRevision,a.anchorId),Ref::Required,error)
            ||!ref(k,scoped(QStringLiteral("alarm_rule"),rule.projectId,rule.configRevision,rule.ruleId),Ref::Required,error))return false;
        if(!fact({"observation.checkpoint.record",value->checkpointId},QCryptographicHash::hash(alarm::encodeAlarmRecoveryCheckpointRecord(*value),QCryptographicHash::Sha256).toHex(),error))return false;
        const auto ordinal=QString::number(value->anchorOrdinal);
        const auto pointBytes=alarm::encodeAlarmAnchorPoint(a,*value->runtime.state.lastPoint);
        if(!fact({"checkpoint.identity",value->checkpointId},digest(o),error)
            ||!fact({"checkpoint.anchorRule",ordinal,rule.ruleId},digest(o),error)
            ||!relation({"anchor.ordinal",ordinal},digest(integration::forward_::AlarmRecoveryAnchorCodec::json(a)),
                "RECOVERY_CHECKPOINT_ANCHOR_MISMATCH",error)
            ||!relation({"anchor.rule",ordinal,rule.ruleId},digest(QJsonArray{
                QString::fromLatin1(alarm::alarmRuleFingerprint(rule)),
                QString::fromLatin1(QCryptographicHash::hash(pointBytes,QCryptographicHash::Sha256).toHex())}),
                "RECOVERY_CHECKPOINT_POINT_OR_RULE_MISMATCH",error))return false;
        return requireRuleFingerprint(scoped(QStringLiteral("alarm_rule"),rule.projectId,rule.configRevision,rule.ruleId),alarm::alarmRuleFingerprint(rule),error);
    }
    if(participant==u"alarm.observationMonoBoundaries"){
        std::optional<alarm::ObservationMonoBoundary> value;if(!ObservationMonoBoundaryPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&value)||!value)return fail(error,"RECOVERY_MONO_BOUNDARY_INVALID");const auto &b=*value;const auto &cp=b.checkpoint;const auto p=text(cp.context,"projectId"),r=text(cp.context,"configRevision"),n=text(cp.context,"nodeId");if(monoBoundaries.contains(b.boundaryId)||monoBoundaries.size()>=limits.maximumStreams||!charge(quint64(bytes.size())*2+1024,error))return fail(error,"RECOVERY_MONO_BOUNDARY_LIMIT");monoBoundaries.insert(b.boundaryId,b);const auto k=scoped(QStringLiteral("observation_mono_boundary"),p,r,b.boundaryId);
        if(!entity(k,participant,o,Class::RuntimeBoundary,error,nullptr)||!parent(k,p,r,error)||!node(k,n,error)||!ref(k,scoped(QStringLiteral("recovery_observation_stream"),p,r,cp.streamId),Ref::Required,error)||!monoCheckpointRelations(k,cp,error))return false;
        if(!fact({"observation.mono.boundary",b.boundaryId},QCryptographicHash::hash(alarm::encodeObservationMonoBoundary(b),QCryptographicHash::Sha256).toHex(),error))return false;
        if(b.boundToAnchor&&!relation({"observation.boundary",p,b.boundaryId},digest(QJsonObject{{"streamId",cp.streamId},{"nextSequence",QString::number(cp.nextSequence)}}),"RECOVERY_MONO_BOUNDARY_BINDING_MISMATCH",error))return false;check("RESTORED_MONO_BOUNDARIES_NEVER_AUTHORIZE_LIVE_TRIGGER");return true;
    }
    if(participant==u"alarm.observationMonoHeads"){
        std::optional<alarm::ObservationMonoCheckpoint> value;if(!ObservationMonoHeadPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&value)||!value)return fail(error,"RECOVERY_MONO_HEAD_INVALID");const auto &cp=*value;const auto p=text(cp.context,"projectId"),r=text(cp.context,"configRevision"),n=text(cp.context,"nodeId");if(monoHeadStreams.contains(cp.streamId)||monoHeadStreams.size()>=limits.maximumStreams||!charge(256,error))return fail(error,"RECOVERY_MONO_HEAD_LIMIT");monoHeadStreams.insert(cp.streamId);const auto k=scoped(QStringLiteral("observation_mono_head"),p,r,cp.streamId);
        if(!entity(k,participant,o,Class::RuntimeBoundary,error,nullptr)||!parent(k,p,r,error)||!node(k,n,error)||!ref(k,scoped(QStringLiteral("recovery_observation_stream"),p,r,cp.streamId),Ref::Required,error)||!ref(k,scoped(QStringLiteral("observation_mono_boundary"),p,r,cp.baselineBoundaryId),Ref::Required,error)||!monoCheckpointRelations(k,cp,error))return false;
        for(const auto &runtime:cp.states){auto core=alarm::encodeAlarmStateJson(runtime)["state"].toObject();for(const auto field:{"rowVersion","acknowledged","acknowledgedBy","acknowledgementId","acknowledgedTime","shelving"})core.remove(field);if(monoRuntimeRequirements.size()>=limits.maximumDistinctReferences||!charge(768,error)||!ref(k,scoped(QStringLiteral("alarm_runtime_state"),runtime.rule.projectId,runtime.rule.configRevision,runtime.rule.ruleId),Ref::Required,error))return false;auto stale=core;stale["synchronized"]=false;stale["indeterminate"]=true;stale["pendingActive"]=QJsonValue::Null;stale["pendingSince"]=QJsonValue::Null;auto evidence=stale["observationEvidence"].toObject();evidence["continuous"]=false;evidence["validity"]="unknown";evidence["condition"]="indeterminate";evidence["pending"]=QJsonValue::Null;stale["observationEvidence"]=evidence;monoRuntimeRequirements.append({tuple({runtime.rule.projectId,runtime.rule.configRevision,runtime.rule.ruleId}),cp.streamId,text(cp.context,"captureId"),digest(core),digest(stale)});}check("RESTORED_MONO_HEADS_REQUIRE_BASELINE_RESYNCHRONIZATION");return true;
    }
    if(participant==u"alarm.recoveryObservationStreams"){
        std::optional<alarm::RecoveryObservationStream> value;if(!RecoveryObservationStreamPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&value)||!value)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto &s=*value;const auto &ctx=s.context;const auto p=text(ctx,"projectId"),r=text(ctx,"configRevision"),n=text(ctx,"nodeId");
        if(observationHeads.contains(s.streamId)||observationHeads.size()>=limits.maximumStreams||!charge(1024,error))return fail(error,"RECOVERY_OBSERVATION_STREAM_DUPLICATE_OR_LIMIT");
        observationHeads.insert(s.streamId,s);const auto k=scoped(QStringLiteral("recovery_observation_stream"),p,r,s.streamId);
        if(s.consumerRowVersion&&!relation({"observation.consumer",s.consumerInstallationId},digest(QJsonObject{{"streamId",s.streamId},{"retainedFrom",QString::number(s.consumerRetainedFrom)},{"nextSequence",QString::number(s.consumerNextSequence)},{"rowVersion",QString::number(s.consumerRowVersion)}}),"RECOVERY_OBSERVATION_CONSUMER_RECEIPT_MISMATCH",error))return false;
        if(!entity(k,participant,o,Class::RuntimeBoundary,error,nullptr)||!parent(k,p,r,error)||!node(k,n,error))return false;
        return stream(participant.toString(),p,n,s.streamId,{},{},0,0,s.nextSequence,bytes,error);
    }
    if(participant==u"alarm.recoveryObservations"){
        std::optional<QJsonObject> value;if(!RecoveryObservationPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&value)||!value)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto &v=*value;const auto ctx=v["context"].toObject();const auto p=text(ctx,"projectId"),r=text(ctx,"configRevision"),n=text(ctx,"nodeId"),s=text(v,"streamId");
        const auto seq=number(v,"sequence"),store=number(v,"storeSequence"),mono=number(v,"monotonicNanos");const bool first=!observationProgress.contains(s);
        if(first){if(observationProgress.size()>=limits.maximumStreams||!charge(1024+json(v).size(),error))return fail(error,"RECOVERY_OBSERVATION_STREAM_LIMIT");observationProgress.insert(s,{ctx,seq,0,0,false,seq,v});}
        auto &progress=observationProgress[s];
        if(progress.closed||ctx!=progress.context||seq!=progress.next||seq==std::numeric_limits<quint64>::max()||mono<progress.mono
            ||(!first&&(text(v,"kind")==u"observation"?store<=progress.store:(text(v,"kind")==u"clockFence"||text(v,"kind")==u"sourceValidity")?store<progress.store:store!=progress.store)))return fail(error,"RECOVERY_OBSERVATION_INPUT_DISCONTINUITY");
        if(seq==1&&(text(v,"kind")!=u"gap"||text(v,"reason")!=u"captureStarted"||store||mono))return fail(error,"RECOVERY_OBSERVATION_START_MISSING");
        progress.next=seq+1;progress.store=store;progress.mono=mono;progress.closed=text(v,"kind")==u"gap"&&text(v,"reason")!=u"captureStarted";
        const auto positionKey=tuple({s,QString::number(seq)});
        const auto position=RecoveryObservationCoverageProof::position(v);if(observationPositions.contains(positionKey)||quint64(observationPositions.size())>=limits.maximumDistinctReferences||!charge(1024+json(position).size(),error))return fail(error,"RECOVERY_OBSERVATION_POSITION_LIMIT");
        observationPositions.insert(positionKey,{ctx,store,mono,progress.closed,position,PowerComm::ForwardWire::Recovery::digest(v),quint64(PowerComm::ForwardWire::Recovery::encode(v).size())});
        if(!fact({"observation.raw",s,QString::number(seq)},PowerComm::ForwardWire::Recovery::digest(v),error))return false;
        const auto k=scoped(QStringLiteral("recovery_observation_stream"),p,r,s);if(!ref(archive(participant.toString(),p,r),k,Ref::Required,error))return false;
        const auto point=v["point"].toObject();if(!point.isEmpty()&&!pointProvenance(k,p,r,text(point,"pointId"),text(point,"bindingId"),text(point,"channelId"),n,error))return false;
        return stream(participant.toString(),p,n,s,{},{},0,seq,0,bytes,error);
    }
    if(participant==u"alarm.recoveryObservationBoundaries"){
        std::optional<alarm::RecoveryObservationBoundaryRecord> value;if(!RecoveryObservationBoundaryPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&value)||!value)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        if(observationBoundaries.size()>=limits.maximumStreams||!charge(2048,error))return fail(error,"RECOVERY_OBSERVATION_BOUNDARY_LIMIT");observationBoundaries.append(*value);
        const auto &b=value->boundary;const auto p=text(b,"projectId"),r=text(b,"configRevision");const auto k=scoped(QStringLiteral("observation_boundary"),p,r,text(b,"boundaryId"));
        QJsonObject header;for(const auto field:{"anchorId","projectId","nodeId","instanceId","configRevision","sessionEpoch","pointStreamId","snapshotId","snapshotChunksSha256"})header[field]=b[field];header["captureId"]=b["cursor"].toObject()["context"].toObject()["captureId"];
        return fact({"observation.boundary",p,text(b,"boundaryId")},digest(QJsonObject{{"streamId",b["cursor"].toObject()["streamId"]},{"nextSequence",b["cursor"].toObject()["nextSequence"]}}),error)
            &&relation({"observation.anchor",QString::number(value->anchorOrdinal)},digest(header),"RECOVERY_OBSERVATION_BOUNDARY_ANCHOR_MISMATCH",error)
            &&entity(k,participant,o,Class::RuntimeBoundary,error,nullptr)
            &&ref(k,scoped(QStringLiteral("alarm_anchor_ordinal"),{},{},QString::number(value->anchorOrdinal)),Ref::Required,error)
            &&ref(k,scoped(QStringLiteral("alarm_recovery_anchor"),p,r,text(b,"anchorId")),Ref::Required,error)
            &&ref(k,scoped(QStringLiteral("recovery_observation_stream"),p,r,text(b["cursor"].toObject(),"streamId")),Ref::Required,error);
    }
    if(participant==u"alarm.recoveryObservationOperations"){
        std::optional<alarm::ObservationRecoveryOperation> value;if(!RecoveryObservationOperationPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&value)||!value)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto &v=*value;const auto from=archive(payload,v.projectId);check("OBSERVATION_ISOLATION_RECOMPUTATION_REQUIRED");if(v.report.monoCheckpoint&&(!monoCheckpointRelations(from,*v.report.monoCheckpoint,error,true)||!observationInterval(v.report.streamId,v.report.fromSequence,v.report.throughSequence,v.report.inputSha256,error)))return false;
        if(!fact({"observation.operation",v.operationId},QCryptographicHash::hash(alarm::encodeObservationRecoveryOperation(v),QCryptographicHash::Sha256).toHex(),error)||!fact({"observation.operation.range",v.operationId},digest(QJsonObject{{"streamId",v.report.streamId},{"fromSequence",QString::number(v.report.fromSequence)},{"throughSequence",QString::number(v.report.throughSequence)}}),error))return false;
        // Isolation reports remain immutable historical evidence on restore;
        // their hashes never grant current install or activation authority.
        if(!historical(from,v.projectId,{},{},{},{},error)||!node(from,v.nodeId,error)
            ||!relation({"observation.boundary",v.projectId,v.report.startBoundaryId},digest(QJsonObject{{"streamId",v.report.streamId},{"nextSequence",QString::number(v.report.fromSequence)}}),"RECOVERY_OBSERVATION_OPERATION_BOUNDARY_MISMATCH",error)
            ||!relation({"observation.boundary",v.projectId,v.report.endBoundaryId},digest(QJsonObject{{"streamId",v.report.streamId},{"nextSequence",QString::number(v.report.throughSequence)}}),"RECOVERY_OBSERVATION_OPERATION_BOUNDARY_MISMATCH",error))return false;
        for(const auto &state:v.report.states)if(!pointProvenance(from,state.rule.projectId,state.rule.configRevision,state.rule.pointId,state.rule.bindingId,state.rule.channelId,state.rule.nodeId,error))return false;
        return true;
    }
    if(participant==u"alarm.recoveryObservationInstallations"){
        std::optional<alarm::ObservationRecoveryInstallation> value;if(!RecoveryObservationInstallationPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&value)||!value)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto &v=*value;const auto from=archive(payload,v.projectId);check("RECOVERED_INSTALLATION_RECEIPT_IS_HISTORICAL_ONLY");
        if(!fact({"observation.consumer",v.installationId},digest(QJsonObject{{"streamId",v.streamId},{"retainedFrom",QString::number(v.consumerRetainedFrom)},{"nextSequence",QString::number(v.consumerNextSequence)},{"rowVersion",QString::number(v.consumerRowVersion)}}),error))return false;
        if(!historical(from,v.projectId,{},{},{},{},error)||!node(from,v.nodeId,error)||!relation({"observation.operation",v.operationId},v.operationSha256,"RECOVERY_OBSERVATION_INSTALLATION_OPERATION_MISMATCH",error))return false;
        if(v.monoCheckpoint&&(!monoCheckpointRelations(from,*v.monoCheckpoint,error,true)||!observationInterval(v.streamId,v.catchUpFromSequence,v.consumerNextSequence,v.catchUpInputSha256,error)))return false;
        for(const auto &state:v.states)if(!pointProvenance(from,state.rule.projectId,state.rule.configRevision,state.rule.pointId,state.rule.bindingId,state.rule.channelId,state.rule.nodeId,error))return false;return true;
    }
    if(participant==u"project.recoveryGenerations"){
        const auto from=archive(payload);check("OPAQUE_ISOLATION_ARCHIVE_KEY_AND_TYPED_REVIEW_REQUIRED");check("HISTORICAL_PROVENANCE_REVIEW_REQUIRED");
        if(text(o,"recordType")==u"generation"){
            PackageRecoveryGenerationArchive a;if(!PackageRecoveryGenerationPackageCodec::decodeGeneration(bytes,&a))return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
            const auto &g=a.original;if(!secrets.contains(g.targetKeyReference)){
                if(secrets.size()>=10000||!charge(256+g.targetKeyReference.size()*3,error))return fail(error,"RECOVERY_SECRET_REFERENCE_LIMIT");secrets.insert(g.targetKeyReference);}
            return ref(from,global(QStringLiteral("historical_actor"),g.ownerActorId),Ref::HistoricalProvenance,error);
        }
        // Cipher packets remain opaque archival values, never recursive input.
        return true;
    }
    // Archives retain no per-row entity index and never gain current execution
    // or authority. Only bounded deduplicated provenance references survive.
    if(participant==u"forward.credentials"){
        const auto from=archive(payload);const auto n=text(o,"nodeId");
        check("EXTERNAL_NODE_TRUST_REVIEW_REQUIRED");
        if(!node(from,n,error)||!fact({"forward.credential",n},QByteArray("present"),error)
            ||!fact({"forward.machineIdentity",text(o,"machineIdentityId")},QByteArray("present"),error)
            ||!fact({"forward.certificate",text(o,"certificateSha256")},QByteArray("present"),error))return false;
    }else if(participant==u"forward.projectGrants"){
        const auto from=archive(payload,p);const auto n=text(o,"nodeId");
        if(!node(from,n,error)||!ref(from,project(p),Ref::Required,error)
            ||!fact({"forward.grant",n,p},QByteArray("present"),error)
            ||!relation({"forward.credential",n},QByteArray("present"),"RECOVERY_FORWARD_CREDENTIAL_MISSING",error))return false;
    }else if(participant==u"identity.administrationAudit"){
        const auto from=archive(payload,p);if(!ordinal(participant,number(o,"auditSequence"),error))return false;
        if(!p.isEmpty()&&!ref(from,project(p),Ref::HistoricalProvenance,error))return false;
        if(!ref(from,global(QStringLiteral("historical_actor"),text(o,"actorId")),Ref::HistoricalProvenance,error))return false;
    }else if(participant==u"project.publicationTasks"){
        const auto from=archive(payload,p,r);if(!historical(from,p,r,{},{},{},error)||!node(from,text(o,"nodeId"),error))return false;
        if(!fact({"publication.task.identity",text(o,"publicationId")},digest(QJsonObject{{"projectId",p},{"revisionId",r},{"nodeId",text(o,"nodeId")}}),error))return false;
        if(!fact({"publication.task.bundleDigest",text(o,"publicationId")},text(o,"modelSha256").toLatin1(),error))return false;
        if(!fact({"publication.task.artifactFormat",text(o,"publicationId")},(text(o,"artifactFormat").isEmpty()?QByteArray("legacy"):text(o,"artifactFormat").toLatin1()),error))return false;
        if(text(o,"artifactFormat")==QStringLiteral("bundle_v1")&&!relation({"publication.task.bundleBinding",text(o,"publicationId")},text(o,"modelSha256").toLatin1(),"PUBLICATION_BUNDLE_BINDING_MISSING",error))return false;
        QJsonObject frozen;for(const auto &field:{"projectId","revisionId","sourceRowVersion","initiatedBy","expectedActualRevision","nodeId","artifactRowVersion","modelSha256"})frozen[field]=o[field];
        if(!fact({"publication.task.frozen",text(o,"publicationId")},digest(frozen),error))return false;
        if(!text(o,"expectedActualRevision").isEmpty()&&!ref(from,revision(p,text(o,"expectedActualRevision")),Ref::HistoricalProvenance,error))return false;
        if(!ref(from,global(QStringLiteral("historical_actor"),text(o,"initiatedBy")),Ref::HistoricalProvenance,error))return false;
    }else if(participant==u"project.publicationBundleBindings"){
        std::optional<PublicationBundleBindingRecord> b;
        if(!RuntimeBundlePackageCodec::decodeBinding(bytes,&b,ProjectPackageImportMode::BackupRestore)||!b)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto from=archive(payload,p,r);
        return historical(from,p,r,{},{},{},error)&&node(from,b->nodeId,error)
            &&fact({"publication.task.bundleBinding",b->publicationId},b->manifestSha256,error)
            &&relation({"publication.task.artifactFormat",b->publicationId},QByteArray("bundle_v1"),"PUBLICATION_BUNDLE_FORMAT_MISMATCH",error)
            &&relation({"publication.task.identity",b->publicationId},digest(QJsonObject{{"projectId",p},{"revisionId",r},{"nodeId",b->nodeId}}),"PUBLICATION_BUNDLE_TASK_MISMATCH",error)
            &&relation({"publication.task.bundleDigest",b->publicationId},b->manifestSha256,"PUBLICATION_BUNDLE_DIGEST_MISMATCH",error);
    }else if(participant==u"screens.operations"){
        const auto result=o["result"].toObject();const auto cp=text(result,"projectId"),cr=text(result,"revisionId");
        const auto from=archive(payload,cp,cr);if(!historical(from,cp,cr,{},{},{},error))return false;
        if(!ref(from,global(QStringLiteral("historical_actor"),text(o,"actorUserId")),Ref::HistoricalProvenance,error))return false;
    }else if(participant==u"project.engineeringStagingTasks"||participant==u"project.engineeringStagedRows"){
        const auto from=archive(payload,p,r);if(!historical(from,p,r,{},{},{},error))return false;
        const auto key=tuple({p,text(o,"taskId")});if(!stagingProofs.contains(key)&&!charge(1024,error))return false;
        auto &proof=stagingProofs[key];if(!proof.revision.isEmpty()&&proof.revision!=r)return fail(error,"RECOVERY_STAGING_REVISION_MISMATCH");proof.revision=r;
        if(participant==u"project.engineeringStagingTasks"){
            if(proof.declared)return fail(error,"RECOVERY_STAGING_DUPLICATE_TASK");proof.declared=true;proof.actor=text(o,"actorUserId");proof.taskVersion=text(o,"rowVersion").toULongLong();proof.state=text(o,"state");proof.expectedCount=o["rowCount"].toInt();proof.expectedCounts=o["counts"].toObject();proof.preparation=o["preparation"].toObject();
            if(!ref(from,global(QStringLiteral("historical_actor"),text(o,"actorUserId")),Ref::HistoricalProvenance,error)||!relation({"engineering.inspection",p,text(o,"inspectionId")},digest(QJsonObject{{"revisionId",r},{"actorUserId",o["actorUserId"]},{"inputSha256",o["inputSha256"]}}),"RECOVERY_STAGING_INSPECTION_MISMATCH",error))return false;
        }else{
            const int seq=o["sequence"].toInt();const auto point=text(o,"pointId"),status=text(o,"status");
            const auto decision=o["decision"].toObject();if(!decision.isEmpty()){const auto actor=text(decision,"actorUserId");if(!proof.decisionActor.isEmpty()&&proof.decisionActor!=actor)return fail(error,"RECOVERY_STAGING_DECISION_OWNER");proof.decisionActor=actor;proof.decisionVersion=qMax(proof.decisionVersion,text(decision,"taskRowVersion").toULongLong());}
            const auto prepared=o["prepared"].toObject();if(!prepared.isEmpty()){const auto version=text(prepared,"planTaskRowVersion").toULongLong();if(proof.preparedVersion&&proof.preparedVersion!=version)return fail(error,"RECOVERY_PREPARATION_VERSION");proof.preparedVersion=version;++proof.preparedCount;proof.preparedLast=qMax(proof.preparedLast,seq);if(!prepared["point"].isNull())++proof.preparedPoints;}
            if(proof.sequences.contains(seq)||proof.points.contains(point)||proof.points.size()>=200000)return fail(error,"RECOVERY_STAGING_DUPLICATE_ROW");
            if(!charge(160+point.size()*2,error))return false;proof.sequences.insert(seq);proof.points.insert(point);proof.counts[status]=proof.counts[status].toInt()+1;
        }
    }else if(participant.startsWith(u"report.")){
        const auto from=archive(payload,p);if(!ref(from,project(p),Ref::HistoricalProvenance,error))return false;
        const auto key=tuple({p,text(o,"operationId")});if(!reportProofs.contains(key)&&!charge(1024,error))return false;auto &proof=reportProofs[key];
        if(participant==u"report.tasks"){if(proof.declared)return fail(error,"RECOVERY_REPORT_DUPLICATE");proof.declared=true;proof.state=text(o,"state");proof.expected=o["rowCount"].toInt();proof.sha=text(o,"resultSha256");}
        if(participant==u"report.chunks"){if(o["chunkIndex"].toInt()!=proof.next++)return fail(error,"RECOVERY_REPORT_CHUNK_ORDER");proof.rows+=o["rowCount"].toInt();proof.hash->addData(QByteArray::fromBase64(o["contentBase64"].toString().toLatin1()));}
        if(participant!=u"report.chunks"&&!ref(from,global(QStringLiteral("historical_actor"),text(o,"actorUserId")),Ref::HistoricalProvenance,error))return false;
    }else if(participant==u"project.engineeringInspections"||participant==u"project.engineeringOperations"||participant==u"equipment.operations"||participant==u"project.forwardingOperations"||participant==u"project.calculationOperations"){
        const auto from=archive(payload,p,r);if(!historical(from,p,r,{},{},{},error))return false;
        if(!ref(from,global(QStringLiteral("historical_actor"),text(o,"actorUserId")),Ref::HistoricalProvenance,error))return false;
        if(participant==u"project.engineeringInspections"&&!fact({"engineering.inspection",p,text(o,"taskId")},digest(QJsonObject{{"revisionId",r},{"actorUserId",o["actorUserId"]},{"inputSha256",o["inputSha256"]}}),error))return false;
    }else if(participant==u"control.recovery"){
        const auto record=o["record"].toObject(),payload=record["payload"].toObject();const auto cp=text(record,"projectId");const auto from=archive(QStringLiteral("control.recovery"),cp);
        if(!ref(from,project(cp),Ref::HistoricalProvenance,error)
            ||!ref(from,scoped(QStringLiteral("historical_control_command"),cp,{},text(record,"commandId")),Ref::HistoricalProvenance,error))return false;
        const auto actor=[&](const QJsonObject &value){const auto id=text(value,"actorId");return id.isEmpty()||ref(from,global(QStringLiteral("historical_actor"),id),Ref::HistoricalProvenance,error);};
        if(!actor(payload["requestedActor"].toObject())||!actor(payload["approvedActor"].toObject()))return false;
        for(const auto &review:payload["reviews"].toArray()){
            const auto prior=review.toObject();
            if(!actor(prior["actor"].toObject())||!actor(prior["requestedActor"].toObject())||!actor(prior["approvedActor"].toObject()))return false;
        }
        if(!text(payload,"auditActorId").isEmpty()&&!ref(from,global(QStringLiteral("historical_actor"),text(payload,"auditActorId")),Ref::HistoricalProvenance,error))return false;
        if(record["kind"]==QJsonValue("execution")){
            const auto command=payload["legacyCorrelated"].toBool()?payload["journal"].toObject()["command"].toObject()["command"].toObject():payload["request"].toObject()["command"].toObject();
            const auto target=command["target"].toObject();
            if(!actor(command["actor"].toObject())||!actor(command["approver"].toObject())
                ||!historical(from,cp,text(target,"configRevision"),text(target,"pointId"),text(target,"targetBindingId"),{},error)
                ||!node(from,text(target,"nodeId"),error))return false;
        }
    }else if(participant==u"control.commands"||participant==u"control.targetOperations"){
        const auto record=o["record"].toObject();const auto cp=text(record,"projectId");const auto from=archive(payload,cp);
        if(!ref(from,project(cp),Ref::HistoricalProvenance,error))return false;
        const auto actor=participant==u"control.commands"?text(record["actor"].toObject(),"actorId"):text(record,"actorId");
        if(!actor.isEmpty()&&!ref(from,global(QStringLiteral("historical_actor"),actor),Ref::HistoricalProvenance,error))return false;
        if(participant==u"control.targetOperations"&&record["result"].toObject()["recordType"]=="controlConfigurationReceipt"
            &&!ref(from,revision(cp,text(record["result"].toObject(),"revisionId")),Ref::HistoricalProvenance,error))return false;
        const auto targets=participant==u"control.commands"?QJsonArray{record["target"]}:record["result"].toObject()["targets"].toArray();
        for(const auto &value:targets){const auto target=value.toObject();
            if(!historical(from,cp,text(target,"configRevision"),text(target,"pointId"),text(target,"targetBindingId"),{},error)||!node(from,text(target,"nodeId"),error))return false;
            if(target.contains("protocolControl")&&!ref(from,scoped(QStringLiteral("channel"),cp,text(target,"configRevision"),text(target["protocolControl"].toObject(),"channelId")),Ref::HistoricalProvenance,error))return false;
            if(target.contains("feedback")){const auto f=target["feedback"].toObject();if(!historical(from,cp,text(target,"configRevision"),text(f,"pointId"),text(f,"bindingId"),{},error))return false;}
            for(const auto &condition:target["permissives"].toArray()){
                const auto input=condition.toObject();
                if(!historical(from,cp,text(target,"configRevision"),text(input,"pointId"),text(input,"bindingId"),{},error))return false;
            }
            if(!text(target,"equipmentId").isEmpty()&&!ref(from,scoped(QStringLiteral("equipment"),cp,text(target,"configRevision"),text(target,"equipmentId")),Ref::HistoricalProvenance,error))return false;
        }
        const auto approver=text(record["approver"].toObject(),"actorId");
        if(!approver.isEmpty()&&!ref(from,global(QStringLiteral("historical_actor"),approver),Ref::HistoricalProvenance,error))return false;
    }else if(participant==u"project.packageJobs"){
        if(!ref(archive(payload),global(QStringLiteral("historical_actor"),text(o,"actorId")),Ref::HistoricalProvenance,error))return false;
    }else if(participant==u"alarm.transitions"){
        const auto record=o["record"].toObject();if(!ordinal(participant,number(record,"ordinal"),error))return false;
        const auto rule=record["rule"].toObject();const auto from=archive(payload,text(rule,"projectId"),text(rule,"configRevision"));
        if(!historical(from,from.projectId,from.revisionId,text(rule,"pointId"),text(rule,"bindingId"),text(rule,"channelId"),error)||!node(from,text(rule,"nodeId"),error))return false;
        if(!ref(from,scoped(QStringLiteral("alarm_rule"),from.projectId,from.revisionId,text(rule,"ruleId")),Ref::HistoricalProvenance,error))return false;
        alarm::AlarmRule original;if(!alarm::decodeAlarmRule(QJsonDocument(rule).toJson(QJsonDocument::Compact),&original))return false;
        if(original.calculation){for(const auto &id:original.calculation->dependencies)if(!historical(from,from.projectId,from.revisionId,id,{},{},error))return false;check("CALCULATED_ALARM_RESTORE_STALE_NO_RAW_REPLAY");}
        for(const auto &input:alarm::alarmRuleReferences(original))if(!historical(from,from.projectId,from.revisionId,input.pointId,input.bindingId,input.channelId,error)
            ||!ref(from,scoped(QStringLiteral("alarm_rule"),from.projectId,from.revisionId,input.ruleId),Ref::HistoricalProvenance,error))return false;

    }else if(participant==u"alarm.recoveryRecords"){
        if(!ordinal(participant,number(o,"ordinal"),error))return false;
        const auto record=o["record"].toObject();const auto from=archive(payload,text(record,"projectId"),text(record,"configRevision"));
        if(!historical(from,from.projectId,from.revisionId,text(record,"pointId"),text(record,"bindingId"),text(record,"channelId"),error)||!node(from,text(record,"nodeId"),error))return false;
        if(!text(record,"ruleId").isEmpty()&&!ref(from,scoped(QStringLiteral("alarm_rule"),from.projectId,from.revisionId,text(record,"ruleId")),Ref::HistoricalProvenance,error))return false;
        if(!fact({"alarm.recoveryRecord",text(record,"recordId")},digest(record),error)
            ||!eventRelation(text(record,"projectId"),text(record,"nodeId"),text(record,"streamId"),record["event"].toObject(),error))return false;
        check("HISTORICAL_INPUT_CONTENT_JOIN_NOT_PROVEN");
    }else return fail(error,"RECOVERY_PARTICIPANT_UNSUPPORTED");
    check("HISTORICAL_PROVENANCE_REVIEW_REQUIRED");check("HISTORICAL_NATURAL_KEY_DEDUP_NOT_PROVEN");return true;
}

bool PackageRecoveryCatalogProjector::Impl::close(quint32 source,bool verify,PackageRecoveryCatalog *out,QString *error){
    if(!out||!valid||failed||finished||!source)return fail(error,"RECOVERY_PROJECTOR_CLOSED");
    finished=true;
    catalog.sourceSchemaVersion=source;
    for(const auto &proof:reportProofs){if(!proof.declared||proof.rows>100000)return fail(error,"RECOVERY_REPORT_TASK_MISSING");if(proof.state=="completed"&&(proof.rows!=proof.expected||QString::fromLatin1(proof.hash->result().toHex())!=proof.sha))return fail(error,"RECOVERY_REPORT_RESULT_MISMATCH");}
    if(source<53&&!assignmentSegments.isEmpty())return fail(error,"RECOVERY_ASSIGNMENT_SEGMENT_SCHEMA");
    for(const auto &proof:assignmentSegments) {
        if(proof.rows!=proof.total||proof.ranges.size()!=(proof.total+499)/500)return fail(error,"RECOVERY_ASSIGNMENT_SEGMENTS_MISSING");
        QString prior;int index=0;for(auto it=proof.ranges.cbegin();it!=proof.ranges.cend();++it) {
            if(it.key()!=index++||it.value().first<=prior)return fail(error,"RECOVERY_ASSIGNMENT_SEGMENT_ORDER");prior=it.value().second;
        }
    }
    for(const auto &proof:baselineProofs)if(proof.declared<0||proof.actual!=proof.declared)return fail(error,"RECOVERY_BASELINE_ROWS_MISSING");
    for(const auto &proof:stagingProofs){
        if(!proof.declared||proof.expectedCount!=proof.points.size())return fail(error,"RECOVERY_STAGING_ROWS_MISSING");
        if((!proof.decisionActor.isEmpty()&&proof.decisionActor!=proof.actor)||proof.decisionVersion>proof.taskVersion)return fail(error,"RECOVERY_STAGING_DECISION_VERSION");
        if(proof.preparedVersion>proof.taskVersion||(!proof.preparation.isEmpty()&&proof.decisionVersion>text(proof.preparation,"planTaskRowVersion").toULongLong()))return fail(error,"RECOVERY_PREPARATION_VERSION");
        if(proof.state!="purging"&&proof.state!="purged"){
            if(proof.preparation.isEmpty()){if(proof.preparedCount)return fail(error,"RECOVERY_PREPARATION_TASK_MISSING");}
            else if(proof.preparedCount!=proof.preparation["afterRow"].toInt()||proof.preparedLast!=proof.preparedCount||proof.preparedPoints!=proof.preparation["pointCount"].toInt()||(proof.preparedCount&&proof.preparedVersion!=text(proof.preparation,"planTaskRowVersion").toULongLong()))return fail(error,"RECOVERY_PREPARATION_PROGRESS_MISMATCH");
        }
        if(proof.state!="purging"&&proof.state!="purged")for(const auto seq:proof.sequences)if(seq>proof.expectedCount)return fail(error,"RECOVERY_STAGING_SEQUENCE_GAP");
        for(auto it=proof.expectedCounts.begin();it!=proof.expectedCounts.end();++it)if(it.value().toInt()!=proof.counts[it.key()].toInt())return fail(error,"RECOVERY_STAGING_COUNTS_MISMATCH");
    }
    for(const auto &key:calculationOutputs)if(acquiredPoints.contains(key))return fail(error,"RECOVERY_CALCULATION_DUPLICATE_SOURCE");
    if(!retentionProof.close(error))return false;
    for(const auto &r:retentionProof.heads())if(r.target.kind==u"recoveryObservations"){const auto h=observationHeads.constFind(r.target.streamId);if(h==observationHeads.cend()||text(h->context,"projectId")!=r.target.projectId||text(h->context,"nodeId")!=r.target.nodeId||!ref(global(QStringLiteral("history_retention_task"),tuple({r.recordType,r.recordId})),scoped(QStringLiteral("recovery_observation_stream"),r.target.projectId,text(h->context,"configRevision"),r.target.streamId),Ref::Required,error))return fail(error,"RECOVERY_RETENTION_OBSERVATION_SOURCE_MISSING");}
    for(const auto &[key,value]:streams){const auto &s=value->summary;if(s.participantId!=u"event.inputs"&&s.participantId!=u"alarm.recoveryObservations")continue;const history::RetentionTarget target{s.participantId==u"event.inputs"?QStringLiteral("eventInputs"):QStringLiteral("recoveryObservations"),s.projectId,{},s.nodeId,s.streamId};const auto lower=retentionProof.retainedFrom(target);if(s.firstSequence!=lower||(source<45&&lower!=1))return fail(error,"RECOVERY_RETAINED_RAW_TAIL_START_MISMATCH");}
    for(const auto &requirement:monoRuntimeRequirements){const auto found=runtimeSources.constFind(requirement.key);if(found==runtimeSources.cend())return fail(error,"RECOVERY_MONO_RUNTIME_MISSING");if(found->first==requirement.stream&&found->second==requirement.capture){if(runtimeCores.value(requirement.key)!=requirement.sha&&runtimeCores.value(requirement.key)!=requirement.staleSha)return fail(error,"RECOVERY_MONO_RUNTIME_STATE_MISMATCH");}else check("HISTORICAL_MONO_HEAD_IS_NOT_CURRENT_RUNTIME");}
    for(const auto &requirement:monoRequirements){const auto &cp=requirement.checkpoint;const auto b=monoBoundaries.constFind(cp.baselineBoundaryId);if(b==monoBoundaries.cend()||!alarm::validateObservationMonoZeroOrigins(cp,*b)||(requirement.bound&&!b->boundToAnchor))return fail(error,"RECOVERY_MONO_ZERO_ORIGIN_BASELINE_MISMATCH");const auto head=observationHeads.constFind(cp.streamId);if(head==observationHeads.cend()||cp.context!=head->context||cp.nextSequence>head->nextSequence)return fail(error,"RECOVERY_MONO_CHECKPOINT_SOURCE_MISMATCH");}
    if(source>=45)for(const auto &[key,value]:streams){const auto &s=value->summary;if(s.participantId!=u"event.inputStreamCheckpoints")continue;const auto lower=retentionProof.retainedFrom({"eventInputs",s.projectId,{},s.nodeId,s.streamId});const auto raw=streams.find(tuple(QJsonArray{QStringLiteral("event.inputs"),s.projectId,s.nodeId,s.streamId,QString{},QString{},QStringLiteral("0")}));const auto count=raw==streams.end()?0:raw->second->summary.recordCount;if(eventDeclaredLowers.value(tuple({s.projectId,s.nodeId,s.streamId,QString{}}),1)!=lower||s.nextSequence<lower||count!=s.nextSequence-lower||(count&&(raw->second->summary.firstSequence!=lower||raw->second->summary.lastSequence+1!=s.nextSequence)))return fail(error,"RECOVERY_EVENT_STREAM_WATERMARK_MISMATCH");}
    if(source>=45)for(const auto &[key,value]:streams){const auto &s=value->summary;if(s.participantId!=u"event.consumerCheckpoints")continue;const auto input=streams.find(tuple(QJsonArray{QStringLiteral("event.inputStreamCheckpoints"),s.projectId,s.nodeId,s.streamId,QString{},QString{},QStringLiteral("0")}));const auto lower=retentionProof.retainedFrom({"eventInputs",s.projectId,{},s.nodeId,s.streamId});if(input==streams.end()||s.nextSequence<lower||s.nextSequence>input->second->summary.nextSequence||eventDeclaredLowers.value(tuple({s.projectId,s.nodeId,s.streamId,s.consumerId}),1)!=lower)return fail(error,"RECOVERY_RETAINED_CONSUMER_WATERMARK_MISMATCH");}
    for(auto it=eventDeclaredLowers.cbegin();it!=eventDeclaredLowers.cend();++it)if(source<45&&it.value()!=1)return fail(error,"RECOVERY_RETENTION_SOURCE_VERSION_MISMATCH");
    // The authenticated per-stream head must describe every retained raw byte.
    // These are recovery evidence, never installed live state or authority.
    for(auto it=observationProgress.cbegin();it!=observationProgress.cend();++it)if(!observationHeads.contains(it.key()))return fail(error,"RECOVERY_OBSERVATION_HEAD_OR_INPUT_MISSING");
    // Compare every complete checkpoint at its exact original input prefix.
    // An older genuine point/fence SHA is not proof that it was still latest.
    QMap<QString,QMap<quint64,QVector<const alarm::ObservationMonoCheckpoint *>>> checkpointsAt;
    for(const auto &requirement:monoRequirements)checkpointsAt[requirement.checkpoint.streamId][requirement.checkpoint.nextSequence].append(&requirement.checkpoint);
    for(auto it=observationHeads.cbegin();it!=observationHeads.cend();++it){
        const auto &head=it.value();RecoveryObservationCoverageProof coverage;for(quint64 seq=1;seq<head.nextSequence;++seq){const auto pos=observationPositions.constFind(tuple({it.key(),QString::number(seq)}));if(pos==observationPositions.cend()||!coverage.append(seq,pos->archived))return fail(error,"RECOVERY_OBSERVATION_UNION_PREFIX_DISCONTINUITY");const auto pending=checkpointsAt.constFind(it.key());if(pending!=checkpointsAt.cend()){const auto required=pending->constFind(coverage.next);if(required!=pending->cend())for(const auto *cp:*required)if(!coverage.matchesCheckpoint(*cp,pos->recordSha256))return fail(error,"RECOVERY_MONO_CHECKPOINT_PREFIX_MISMATCH");}}if(!coverage.matches(head))return fail(error,"RECOVERY_OBSERVATION_UNION_HEAD_MISMATCH");const auto &ctx=head.context;const history::RetentionTarget target{"recoveryObservations",text(ctx,"projectId"),{},text(ctx,"nodeId"),it.key()};const auto lower=retentionProof.retainedFrom(target);if(source<45&&lower!=1)return fail(error,"RECOVERY_RETENTION_SOURCE_VERSION_MISMATCH");auto progress=observationProgress.constFind(it.key());const auto baseline=retentionProof.baseline(target);
        if(lower>1){if(!baseline)return fail(error,"RECOVERY_OBSERVATION_RETENTION_BASELINE_MISSING");const auto prior=QJsonDocument::fromJson(QByteArray::fromBase64(baseline->payload["lastRecordBase64"].toString().toLatin1())).object();if(!PowerComm::ForwardWire::Recovery::record(prior)||prior["context"]!=QJsonValue(ctx)||number(prior,"sequence")+1!=lower)return fail(error,"RECOVERY_OBSERVATION_RETENTION_BASELINE_INVALID");if(progress!=observationProgress.cend()){const auto &first=progress->firstRecord;if(progress->first!=lower||number(first,"monotonicNanos")<number(prior,"monotonicNanos")||(text(prior,"kind")==u"gap"&&text(prior,"reason")!=u"captureStarted")||(text(first,"kind")==u"observation"?number(first,"storeSequence")<=number(prior,"storeSequence"):(text(first,"kind")==u"clockFence"||text(first,"kind")==u"sourceValidity")?number(first,"storeSequence")<number(prior,"storeSequence"):number(first,"storeSequence")!=number(prior,"storeSequence")))return fail(error,"RECOVERY_OBSERVATION_RETENTION_TAIL_MISMATCH");}else if(head.nextSequence!=lower||head.lastStoreSequence!=number(prior,"storeSequence")||head.lastMonotonicNanos!=number(prior,"monotonicNanos")||head.captureClosed!=(text(prior,"kind")==u"gap"&&text(prior,"reason")!=u"captureStarted"))return fail(error,"RECOVERY_OBSERVATION_RETENTION_EMPTY_TAIL_MISMATCH");}
        if(progress!=observationProgress.cend()){if(progress->first!=lower||progress->context!=ctx||progress->next!=head.nextSequence||progress->store!=head.lastStoreSequence||progress->mono!=head.lastMonotonicNanos||progress->closed!=head.captureClosed)return fail(error,"RECOVERY_OBSERVATION_WATERMARK_MISMATCH");}
        else if(lower==1)return fail(error,"RECOVERY_OBSERVATION_HEAD_OR_INPUT_MISSING");
    }
    // Schema2 hashes ordered original record commitments. A validated leaf can
    // prove an archived interval without being accepted as reducer input.
    quint64 commitmentSteps=0;for(const auto &interval:observationIntervals){if(interval.through-interval.from>2000000-commitmentSteps)return fail(error,"RECOVERY_MONO_INPUT_COMMITMENT_WORK_BUDGET");commitmentSteps+=interval.through-interval.from;QCryptographicHash hash(QCryptographicHash::Sha256);quint64 bytes=0;for(quint64 seq=interval.from;seq<interval.through;++seq){const auto record=observationPositions.constFind(tuple({interval.stream,QString::number(seq)}));if(record==observationPositions.cend()||record->recordBytes>8ULL*1024*1024-bytes)return fail(error,"RECOVERY_MONO_INPUT_COMMITMENT_MISSING_OR_BUDGET");const auto commitment=alarm::observationMonoInputCommitment(seq,record->recordSha256,record->recordBytes);if(commitment.isEmpty())return fail(error,"RECOVERY_MONO_INPUT_COMMITMENT_INVALID");bytes+=record->recordBytes;hash.addData(commitment);}if(hash.result().toHex()!=interval.sha256)return fail(error,"RECOVERY_MONO_INPUT_COMMITMENT_MISMATCH");}
    for(const auto &record:observationBoundaries){const auto &b=record.boundary;const auto cursor=b["cursor"].toObject();const auto s=text(cursor,"streamId");const auto next=number(cursor,"nextSequence");
        const auto head=observationHeads.constFind(s),tail=observationHeads.cend();if(head==tail||next<2||next>head->nextSequence||head->context!=cursor["context"].toObject())return fail(error,"RECOVERY_OBSERVATION_BOUNDARY_STREAM_MISMATCH");
        const auto position=observationPositions.constFind(tuple({s,QString::number(next-1)}));
        if(position==observationPositions.cend()||position->context!=head->context||position->terminal||position->store!=number(cursor,"lastStoreSequence")||position->mono>number(cursor,"monotonicNanos"))return fail(error,"RECOVERY_OBSERVATION_BOUNDARY_POSITION_MISMATCH");
    }
    for (const auto version : authorizationPayloadVersions)
        if ((source >= 37 && version != 3) || (source < 37 && version > 2))
            return fail(error,"RECOVERY_AUTHORIZATION_SOURCE_VERSION_MISMATCH");
    for(auto it=bindings.begin();it!=bindings.end();++it){
        const auto key=catalog.entities[entities.value(it.key())].key;
        it->node=channelNodes.value(packageRecoveryEntityKeyString(scoped(QStringLiteral("channel"),key.projectId,key.revisionId,it->channel)));
    }
    for(auto it=scopeCurrentPoints.cbegin();it!=scopeCurrentPoints.cend();++it)if(!scopeHeadVersions.contains(it.key()))return fail(error,"RECOVERY_SCOPE_POINTS_WITHOUT_HEAD");
    for(auto it=scopeHeadVersions.cbegin();it!=scopeHeadVersions.cend();++it) {
        if(it.value()==u"0") {if(!scopeCurrentPoints.value(it.key()).isEmpty())return fail(error,"RECOVERY_SCOPE_POINTS_WITHOUT_HEAD");continue;}
        bool matchedActive=false;for(const auto &p:catalog.projects)if(p.projectId==it.key()){matchedActive=p.activeRevisionId==scopeHeadRevisions.value(it.key());break;}if(!matchedActive)return fail(error,"RECOVERY_SCOPE_ACTIVE_REVISION_MISMATCH");
        const auto head=scoped(QStringLiteral("scope_graph"),it.key(),{},it.value());
        for(const auto &resource:scopeGraphResources.value(tuple({it.key(),it.value()}))) {
            const auto key=scoped("scope_security_"+resource.first,it.key(),{},resource.second);const QJsonObject projection{{"scopeType",resource.first},{"scopeId",resource.second},{"graphVersion",it.value()}};
            if(!entity(key,u"equipment.scopeSecurity",projection,Class::RuntimeBoundary,error,nullptr)||!ref(key,head,Ref::Required,error))return false;
        }
        if(!scopeCurrentPoints.value(it.key()).isEmpty()&&scopeCurrentPointVersions.value(it.key())!=QSet<QString>{it.value()})return fail(error,"RECOVERY_SCOPE_POINT_HEAD_VERSION_MISMATCH");
        QJsonArray rows;for(const auto &point:scopeCurrentPoints.value(it.key()))rows.append(point);
        if(!relation({"scope.points",it.key(),it.value()},digest(rows),"RECOVERY_SCOPE_CURRENT_POINTS_INCOMPLETE",error))return false;
    }
    if(verify||source>=45)for(auto it=relationRequirements.cbegin();it!=relationRequirements.cend();++it)if(relationFacts.value(it.key())!=it->sha256)return fail(error,it->reason);
    if(verify){
        for(const auto &key:publishedRevisionsRequired)if(revisionStatus.value(key)!=u"published")return fail(error,"RECOVERY_RUNTIME_REVISION_NOT_PUBLISHED");
        for(const auto &key:historicalPublishedRevisions)if(revisionStatus.contains(key)&&revisionStatus.value(key)!=u"published")return fail(error,"RECOVERY_RUNTIME_REVISION_NOT_PUBLISHED");
        for(auto it=bindingSystemProjects.cbegin();it!=bindingSystemProjects.cend();++it)
            if(systemProjects.value(it.key())!=it.value())return fail(error,"RECOVERY_SYSTEM_PROJECT_MISMATCH");
        QSet<QString> enabledBindings;
        for(auto it=bindings.cbegin();it!=bindings.cend();++it)if(it->enabled&&!it->node.isEmpty()){
            const auto &k=catalog.entities[entities.value(it.key())].key;
            const auto alias=tuple(QJsonArray{k.projectId,k.revisionId,it->node,k.localId});
            if(enabledBindings.contains(alias))return fail(error,"RECOVERY_ENABLED_BINDING_DUPLICATE");enabledBindings.insert(alias);
        }
        for(const auto &expected:bindingRequirements){
            const auto k=packageRecoveryEntityKeyString(scoped(QStringLiteral("source_binding"),expected.project,expected.revision,expected.binding,expected.point));
            const auto found=bindings.constFind(k);
            if(expected.required&&found==bindings.cend())return fail(error,"RECOVERY_BINDING_RELATION_INVALID");
            if(found!=bindings.cend()&&(found->point!=expected.point||(!expected.channel.isEmpty()&&found->channel!=expected.channel)
                ||(!expected.node.isEmpty()&&found->node!=expected.node)))return fail(error,"RECOVERY_BINDING_RELATION_INVALID");
            const auto channel=channelNodes.constFind(packageRecoveryEntityKeyString(scoped(QStringLiteral("channel"),expected.project,expected.revision,expected.channel)));
            if(channel!=channelNodes.cend()&&!expected.node.isEmpty()&&*channel!=expected.node)return fail(error,"RECOVERY_BINDING_RELATION_INVALID");
        }
        for(const auto &r:catalog.references)if(r.referenceKind==Ref::Required){
            bool exists=entities.contains(packageRecoveryEntityKeyString(r.to));
            if(!exists&&r.to.revisionId.isEmpty()&&!r.to.projectId.isEmpty()&&r.to.kind!=u"revision"&&r.to.kind!=u"project"){
                const auto candidates=stableRevisions.value(stable(r.to));QString active;
                for(const auto &p:catalog.projects)if(p.projectId==r.to.projectId){active=p.activeRevisionId;break;}
                exists=active.isEmpty()?!candidates.isEmpty():candidates.contains(active);
            }
            if(!exists&&r.to.kind==u"scope_security_point"&&scopeLegacyExactPoints.contains(packageRecoveryEntityKeyString(r.to))&&scopeHeadVersions.value(r.to.projectId,"0")==u"0") {
                const auto candidates=stableRevisions.value(stable(scoped(QStringLiteral("logical_point"),r.to.projectId,{},r.to.localId)));QString active;for(const auto &p:catalog.projects)if(p.projectId==r.to.projectId){active=p.activeRevisionId;break;}exists=active.isEmpty()?!candidates.isEmpty():candidates.contains(active);
            }
            if(!exists)return fail(error,"RECOVERY_REQUIRED_REFERENCE_MISSING");
        }
        for(auto it=requiredRuleFingerprints.cbegin();it!=requiredRuleFingerprints.cend();++it)
            if(ruleFingerprints.value(it.key())!=it.value())return fail(error,"RECOVERY_RULE_FINGERPRINT_MISMATCH");
        for(const auto &p:catalog.projects)if(!p.activeRevisionId.isEmpty()&&revisionStatus.value(packageRecoveryEntityKeyString(revision(p.projectId,p.activeRevisionId)))!=u"published")return fail(error,"RECOVERY_ACTIVE_REVISION_NOT_PUBLISHED");
        for(const auto &[id,value]:streams){
            const auto &s=value->summary;if(s.participantId!=u"event.inputStreamCheckpoints")continue;
            const auto rawKey=tuple(QJsonArray{QStringLiteral("event.inputs"),s.projectId,s.nodeId,s.streamId,QString{},QString{},QStringLiteral("0")});
            const auto raw=streams.find(rawKey);const auto count=raw==streams.end()?0:raw->second->summary.recordCount;
            const history::RetentionTarget target{"eventInputs",s.projectId,{},s.nodeId,s.streamId};const auto lower=retentionProof.retainedFrom(target);if(eventDeclaredLowers.value(tuple({s.projectId,s.nodeId,s.streamId,QString{}}),1)!=lower||(source<45&&lower!=1)||s.nextSequence<lower||count!=s.nextSequence-lower||(count&&(raw->second->summary.firstSequence!=lower||raw->second->summary.lastSequence+1!=s.nextSequence)))return fail(error,"RECOVERY_EVENT_STREAM_WATERMARK_MISMATCH");
        }
        for(const auto &[id,value]:streams){
            const auto &s=value->summary;if(s.participantId!=u"event.consumerCheckpoints"&&s.participantId!=u"event.inputs")continue;
            const auto inputKey=tuple(QJsonArray{QStringLiteral("event.inputStreamCheckpoints"),s.projectId,s.nodeId,s.streamId,QString{},QString{},QStringLiteral("0")});
            const auto input=streams.find(inputKey);if(input==streams.end())return fail(error,"RECOVERY_EVENT_STREAM_CHECKPOINT_MISSING");
            if(s.participantId==u"event.consumerCheckpoints"){const auto lower=retentionProof.retainedFrom({"eventInputs",s.projectId,{},s.nodeId,s.streamId});if(s.nextSequence<lower||s.nextSequence>input->second->summary.nextSequence||eventDeclaredLowers.value(tuple({s.projectId,s.nodeId,s.streamId,s.consumerId}),1)!=lower)return fail(error,"RECOVERY_CONSUMER_AHEAD_OF_INPUT");}
        }
    }
    for(const auto &descriptor:registry.descriptors()){
        if(!descriptor.coverage.contains(PackageCoverage::FullBackup))continue;
        const auto found=hashes.find(descriptor.participantId);
        if(found==hashes.end())continue;
        if(descriptor.introducedSourceSchemaVersion>source){if(found->second->count)return fail(error,"RECOVERY_SOURCE_VERSION_PARTICIPANT");continue;}
        catalog.participants.append({descriptor.participantId,found->second->count,found->second->bytes,found->second->digest.result().toHex()});
    }
    for(const auto &[id,value]:streams){auto summary=value->summary;summary.contentSha256=value->digest.result().toHex();catalog.streams.append(summary);}
    catalog.requiredNodeIds=nodes.values();catalog.externalSecretRefs=secrets.values();catalog.unresolvedChecks=checks.values();catalog.configurationReferencesVerified=verify;
    if(packageRecoveryCatalogMetadataSizeEstimate(catalog)>limits.maximumMetadataBytes)return fail(error,"RECOVERY_METADATA_LIMIT");
    if(!sealPackageRecoveryCatalog(&catalog,error))return false;
    *out=catalog;return true;
}

PackageRecoveryCatalogProjector::PackageRecoveryCatalogProjector(const PackageParticipantRegistry &registry,const PackageRecoveryCatalogLimits &limits)
    :m_impl(std::make_unique<Impl>()){
    m_impl->registry=registry;m_impl->limits=limits;m_impl->valid=validatePackageRecoveryCatalogLimits(limits);
    for(const auto &d:registry.descriptors())if(d.coverage.contains(PackageCoverage::FullBackup))m_impl->hashes.emplace(d.participantId,std::make_unique<Hash>());
}
PackageRecoveryCatalogProjector::~PackageRecoveryCatalogProjector()=default;
bool PackageRecoveryCatalogProjector::appendValidatedRecord(QStringView id,QByteArrayView payload,QString *error){
    auto &i=*m_impl;if(!i.valid||i.failed||i.finished)return fail(error,"RECOVERY_PROJECTOR_CLOSED");
    const auto found=i.hashes.find(id.toString());
    if(found==i.hashes.end()||!validateProductionPackagePayload(id,payload)){i.failed=true;return fail(error,"RECOVERY_TYPED_RECORD_INVALID");}
    auto &h=*found->second;
    if(h.count==std::numeric_limits<quint64>::max()||static_cast<quint64>(payload.size())+1>std::numeric_limits<quint64>::max()-h.bytes){i.failed=true;return fail(error,"RECOVERY_PARTICIPANT_COUNT_OVERFLOW");}
    if(!i.append(id,payload,error)){i.failed=true;return false;}
    ++h.count;h.bytes+=payload.size()+1;h.digest.addData(payload);h.digest.addData(QByteArrayView("\n",1));return true;
}
bool PackageRecoveryCatalogProjector::finish(quint32 version,bool verify,PackageRecoveryCatalog *out,QString *error){if(out)*out={};return m_impl->close(version,verify,out,error);}
bool finalizePackageRecoverySourceCatalog(const PackageManifest &authenticated,
    const PackageParticipantRegistry &registry, const PackageRecoveryCatalogLimits &catalogLimits,
    PackageRecoveryCatalog *catalog, QString *error) {
    if (!catalog || !validatePackageRecoveryCatalogLimits(catalogLimits)
        || !validatePackageRecoveryCatalog(*catalog)
        || authenticated.formatVersion != 2 || authenticated.scope != PackageScope::Instance
        || authenticated.packageType != PackageCoverage::FullBackup
        || !supportsPackageRecoverySourceSchema(authenticated.sourceSchemaVersion)
        || authenticated.sourceSchemaVersion != catalog->sourceSchemaVersion)
        return fail(error, "RECOVERY_SOURCE_CATALOG_INVALID");
    PackageLimits manifestLimits; manifestLimits.maximumManifestBytes = RecoveryManifestMaximumBytes;
    if (!PackageManifestValidator::validate(authenticated, registry, manifestLimits).isValid())
        return fail(error, "RECOVERY_SOURCE_MANIFEST_INVALID");
    auto candidate = *catalog;
    if (candidate.participants.size() != authenticated.entries.size())
        return fail(error, "RECOVERY_AUTHENTICATED_SUMMARY_MISSING");
    for(const auto &s:candidate.externalSecretRefs)if(!authenticated.externalSecretRefs.contains(s))return fail(error,"STAGING_SECRET_REFERENCE_UNDECLARED");
    candidate.externalSecretRefs=authenticated.externalSecretRefs;
    if(packageRecoveryCatalogMetadataSizeEstimate(candidate)>catalogLimits.maximumMetadataBytes)return fail(error,"RECOVERY_METADATA_LIMIT");
    if(!sealPackageRecoveryCatalog(&candidate,error))return false;
    for(const auto &p:candidate.participants){bool found=false;for(const auto &entry:authenticated.entries)if(entry.participantId==p.participantId){found=true;if(entry.recordCount!=p.recordCount||entry.uncompressedBytes!=p.bytes||entry.sha256!=p.contentSha256)return fail(error,"RECOVERY_AUTHENTICATED_SUMMARY_MISMATCH");break;}if(!found)return fail(error,"RECOVERY_AUTHENTICATED_SUMMARY_MISSING");}
    if(candidate.projects.size()!=authenticated.projects.size())return fail(error,"RECOVERY_MANIFEST_PROJECT_COUNT_MISMATCH");
    quint64 accounts=0,roles=0,bindings=0,revisions=0,declaredRevisions=0;
    QMap<QString,const PackageRecoveryEntity*> revisionEntities;
    QMap<QString,const PackageRecoveryProject*> projectEntries;
    for(const auto &p:candidate.projects)projectEntries.insert(p.projectId,&p);
    for(const auto &identity:candidate.identities)if(identity.subjectKind==u"human_user")++accounts;
    for(const auto &e:candidate.entities){if(e.key.kind==u"role")++roles;if(e.key.kind==u"role_binding")++bindings;if(e.key.kind==u"revision"){++revisions;revisionEntities.insert(packageRecoveryEntityKeyString(e.key),&e);}}
    if(accounts!=authenticated.identitySnapshot.accountCount||roles!=authenticated.identitySnapshot.roleCount||bindings!=authenticated.identitySnapshot.bindingCount)return fail(error,"RECOVERY_MANIFEST_IDENTITY_COUNT_MISMATCH");
    for(const auto &p:authenticated.projects){
        const auto actual=projectEntries.value(p.projectId,nullptr);if(!actual)return fail(error,"RECOVERY_MANIFEST_PROJECT_MISSING");
        if(actual->activeRevisionId!=p.activeRevisionId||actual->rowVersion!=p.projectRowVersion)return fail(error,"RECOVERY_MANIFEST_PROJECT_BOUNDARY_MISMATCH");
        declaredRevisions+=p.revisions.size();
        for(const auto &r:p.revisions){const auto e=revisionEntities.value(packageRecoveryEntityKeyString(revision(p.projectId,r.revisionId)),nullptr);if(!e)return fail(error,"RECOVERY_MANIFEST_REVISION_MISSING");if(!e->hasRowVersion||e->rowVersion!=r.rowVersion)return fail(error,"RECOVERY_MANIFEST_REVISION_BOUNDARY_MISMATCH");}
    }
    if(revisions!=declaredRevisions)return fail(error,"RECOVERY_MANIFEST_REVISION_COUNT_MISMATCH");
    QMap<QString,const PackageRecoveryStreamSummary*> streamEntries;
    QSet<QString> requiredObservationWatermarks,declaredObservationWatermarks;
    for(const auto &s:candidate.streams)if(s.participantId==u"event.inputStreamCheckpoints"||s.participantId==u"alarm.recoveryObservationStreams"){
        streamEntries.insert(tuple(QJsonArray{s.participantId,s.projectId,s.nodeId,s.streamId}),&s);
        if(s.participantId==u"alarm.recoveryObservationStreams")requiredObservationWatermarks.insert(tuple(QJsonArray{s.participantId,s.projectId,s.nodeId,s.streamId}));
    }
    for(const auto &w:authenticated.watermarks)if(w.participantId==u"event.inputStreamCheckpoints"||w.participantId==u"alarm.recoveryObservationStreams"){
        const auto key=tuple(QJsonArray{w.participantId,w.projectId,w.nodeId,w.streamId});
        if(w.projectId.isEmpty()){
            if(w.participantId==u"alarm.recoveryObservationStreams"&&(!requiredObservationWatermarks.isEmpty()||w.nextSequence||w.recordCount))return fail(error,"RECOVERY_MANIFEST_OBSERVATION_WATERMARK_MISSING");
            continue;
        }
        const auto s=streamEntries.value(key,nullptr);
        if(!s||s->nextSequence!=w.nextSequence||s->recordCount!=w.recordCount||s->contentSha256!=w.contentSha256)return fail(error,"RECOVERY_MANIFEST_STREAM_BOUNDARY_MISMATCH");
        if(w.participantId==u"alarm.recoveryObservationStreams"){
            if(declaredObservationWatermarks.contains(key))return fail(error,"RECOVERY_MANIFEST_OBSERVATION_WATERMARK_DUPLICATE");declaredObservationWatermarks.insert(key);
        }
    }
    if(requiredObservationWatermarks!=declaredObservationWatermarks)return fail(error,"RECOVERY_MANIFEST_OBSERVATION_WATERMARK_MISSING");
    *catalog = std::move(candidate); return true;
}
bool PackageRecoverySourceCatalogBuilder::build(QIODevice &source,QByteArrayView key,
    const PackageParticipantRegistry &registry,const PackageCaptureControl &control,const PackageCaptureLimits &captureLimits,
    const PackageRecoveryCatalogLimits &catalogLimits,PackageManifest *manifest,PackageRecoveryCatalog *catalog,QString *error){
    const FrozenPackageKey frozenKey(key);
    if(manifest)*manifest={};if(catalog)*catalog={};
    if(!frozenKey.valid())return fail(error,"CAPTURE_KEY_OR_LIMITS_INVALID");
    if(!manifest||!catalog||control.expectedEncryptedSha256.size()!=64)return fail(error,"RECOVERY_OWNED_ARTIFACT_DIGEST_REQUIRED");
    if(!validatePackageRecoveryCatalogLimits(catalogLimits))return fail(error,"RECOVERY_CATALOG_LIMITS_INVALID");
    PackageRecoveryCatalogProjector projector(registry,catalogLimits);PackageManifest authenticated;
    QSet<QString> declaredSecrets;
    auto checked=control;const auto prior=checked.validateAuthenticatedManifest;
    checked.validateAuthenticatedManifest=[&](const PackageManifest&m,QString *why){
        if(m.formatVersion!=2||m.scope!=PackageScope::Instance||m.packageType!=PackageCoverage::FullBackup)return fail(why,"STAGING_INSTANCE_BACKUP_REQUIRED");
        if(!supportsPackageRecoverySourceSchema(m.sourceSchemaVersion))return fail(why,"STAGING_SOURCE_SCHEMA_UNSUPPORTED");
        declaredSecrets=QSet<QString>(m.externalSecretRefs.cbegin(),m.externalSecretRefs.cend());
        return !prior||prior(m,why);
    };
    if(!EncryptedPackageCaptureVerifier::visitAuthenticated(source,frozenKey.view(),registry,[&](QStringView id,QByteArrayView payload,QString *why){
        if(id==u"identity.accounts"){const auto o=QJsonDocument::fromJson(payload.toByteArray()).object();const auto pepper=text(o["credential"].toObject(),"pepperRef");
            if(!pepper.isEmpty()&&!declaredSecrets.contains(pepper))return fail(why,"STAGING_SECRET_REFERENCE_UNDECLARED");}
        if(id==u"project.recoveryGenerations"&&QJsonDocument::fromJson(payload.toByteArray()).object()["recordType"]==QJsonValue("generation")){
            PackageRecoveryGenerationArchive a;if(!PackageRecoveryGenerationPackageCodec::decodeGeneration(payload,&a))return fail(why,"RECOVERY_TYPED_RECORD_INVALID");
            if(!declaredSecrets.contains(a.original.targetKeyReference))return fail(why,"STAGING_SECRET_REFERENCE_UNDECLARED");}
        return projector.appendValidatedRecord(id,payload,why);},&authenticated,checked,captureLimits,error))return false;
    PackageRecoveryCatalog candidate;if(!projector.finish(authenticated.sourceSchemaVersion,true,&candidate,error))return false;
    if(!finalizePackageRecoverySourceCatalog(authenticated,registry,catalogLimits,&candidate,error))return false;
    if(!control.check(error))return false;*manifest=std::move(authenticated);*catalog=std::move(candidate);return true;
}
} // namespace powercommscada::project
