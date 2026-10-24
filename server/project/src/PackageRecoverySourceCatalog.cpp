#include "powercommscada/project/PackageRecoverySourceCatalog.h"
#include "powercommscada/project/PackageRecoveryIsolation.h"
#include "PackageSensitiveKeyPrivate.h"
#include "powercommscada/project/ProductionPackagePayloadValidator.h"
#include "powercommscada/project/HistorySamplePackageCodec.h"
#include "powercommscada/project/EventHistorySamplePackageCodec.h"
#include "powercommscada/project/PointCheckpointPackageCodec.h"
#include "powercommscada/project/AlarmRecoveryAnchorPackageCodec.h"
#include "powercommscada/project/AlarmRecoveryCheckpointPackageCodec.h"
#include "powercommscada/project/AlarmRuntimePackageCodec.h"
#include "powercommscada/project/AlarmRulePackageCodec.h"
#include "powercommscada/integration/forward/EventBatch.h"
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
    QString lastPoint;
};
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
    QMap<QString,BindingRequirement> bindingRequirements;
    QMap<QString,QString> systemProjects;
    QMap<QString,QString> bindingSystemProjects;
    QMap<QString,QByteArray> ruleFingerprints;
    QMap<QString,QByteArray> requiredRuleFingerprints;
    QSet<QString> publishedRevisionsRequired,historicalPublishedRevisions;
    QMap<QString,quint64> lastOrdinal;
    QMap<QString,QString> scopeHeadVersions,scopeHeadRevisions;
    QSet<QString> scopeLegacyExactPoints;
    QMap<QString,QMap<QString,QJsonObject>> scopeCurrentPoints;
    QMap<QString,QSet<QString>> scopeCurrentPointVersions;
    QMap<QString,QVector<QPair<QString,QString>>> scopeGraphResources;
    QMap<QString,QString> scopeHeadVersions,scopeHeadRevisions;
    QSet<QString> scopeLegacyExactPoints;
    QMap<QString,QMap<QString,QJsonObject>> scopeCurrentPoints;
    QMap<QString,QSet<QString>> scopeCurrentPointVersions;
    QSet<QString> nodes,secrets,checks;
    QSet<int> authorizationPayloadVersions;
    std::map<QString,std::unique_ptr<Hash>> hashes;
    std::map<QString,std::unique_ptr<Stream>> streams;
    bool charge(quint64 bytes,QString *error){
        if(bytes>limits.maximumMetadataBytes-metadataBytes)return fail(error,"RECOVERY_METADATA_LIMIT");
        metadataBytes+=bytes;return true;
    }
    void check(const char *code){checks.insert(QString::fromLatin1(code));}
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
        const auto content=digest(QJsonObject{{"kind",k.kind},{"record",o}});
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
                quint64 epoch,quint64 sequence,quint64 next,QByteArrayView payload,QString *error,QString point={}){
        const auto encoded=tuple(QJsonArray{participant,p,n,streamId,consumer,instance,QString::number(epoch)});
        auto found=streams.find(encoded);
        if(found==streams.end()){
            if(streams.size()>=limits.maximumStreams||!charge(1024+participant.size()*3+p.size()*3+n.size()*3+streamId.size()*3,error))return fail(error,"RECOVERY_STREAM_LIMIT");
            auto value=std::make_unique<Stream>();value->summary={participant,p,n,streamId,consumer,instance,epoch,0,0,0,0,{}};
            found=streams.emplace(encoded,std::move(value)).first;
        }
        auto &value=*found->second;auto &s=value.summary;
        if(sequence){
            if(s.lastSequence&&(sequence<s.lastSequence||(sequence==s.lastSequence&&(point.isEmpty()||point<=value.lastPoint))))return fail(error,"RECOVERY_STREAM_SEQUENCE_DUPLICATE_OR_UNORDERED");
            if(participant==u"event.inputs"&&sequence!=(s.lastSequence?s.lastSequence+1:1))return fail(error,"RECOVERY_EVENT_STREAM_GAP");
            if(!s.firstSequence)s.firstSequence=sequence;s.lastSequence=sequence;value.lastPoint=point;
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

bool PackageRecoveryCatalogProjector::Impl::append(QStringView participant,QByteArrayView bytes,QString *error){
    const auto o=QJsonDocument::fromJson(bytes.toByteArray()).object();
    const auto p=text(o,"projectId"),r=text(o,"revisionId");
    const auto payload=participant.toString();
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
    if(participant==u"project.engineeringSetups"){
        const auto k=scoped(QStringLiteral("engineering_setup"),p,r,QStringLiteral("setup"));
        if(!entity(k,participant,o,Class::Configuration,error)||!parent(k,p,r,error))return false;
        const auto setup=o["setup"].toObject();
        for(const auto &v:setup["sources"].toArray()){
            const auto source=v.toObject();if(!node(k,text(source,"nodeId"),error))return false;
        }
        // Previous generator baselines are provenance, not additional live entities.
        const auto g=setup["generated"].toObject();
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
            const auto b=scoped(QStringLiteral("source_binding"),p,r,binding,point);
            if(!entity(b,participant,input,Class::Configuration,error,nullptr)||!ref(b,k,Ref::Required,error)
                ||!required(b,scoped(QStringLiteral("channel"),p,r,channel),input["enabled"].toBool(),error))return false;
            bindings[packageRecoveryEntityKeyString(b)]={point,channel,{},input["enabled"].toBool()};
        }
        return true;
    }
    if(participant==u"equipment.pointAssignments") {
        const auto body=o["assignments"].toObject();const auto k=scoped(QStringLiteral("point_assignment_set"),p,r,"assignments");
        if(!entity(k,participant,o,Class::Configuration,error)||!parent(k,p,r,error))return false;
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
            if(!entity(key,participant,body,Class::RuntimeBoundary,error,nullptr)||!parent(key,p,revisionId,error)||!fact({"scope.graph",p,version},text(body,"contentSha256").toLatin1(),error)||!fact({"scope.points",p,version},digest(graph["points"]),error))return false;
            auto &resources=scopeGraphResources[tuple({p,version})];
            for(const auto &field:{"stations","areas","equipment"})for(const auto &value:graph[QLatin1String(field)].toArray()) {
                const auto type=QByteArrayView(field)==QByteArrayView("stations",8)?QStringLiteral("station"):QByteArrayView(field)==QByteArrayView("areas",5)?QStringLiteral("area"):QStringLiteral("equipment");
                const auto local=text(value.toObject(),type==u"station"?"stationId":type==u"area"?"areaId":"equipmentId");
                if(!charge(256+quint64(local.size())*3,error))return false;resources.append({type,local});
            }
            for(const auto &value:graph["points"].toArray()) {const auto row=value.toObject();if(!fact({"scope.point",p,version,text(row,"pointId")},digest(row),error)||(!row["tombstone"].toBool()&&!ref(key,scoped(QStringLiteral("logical_point"),p,revisionId,text(row,"pointId")),Ref::Required,error)))return false;}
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
    if(participant==u"equipment.pointAssignments") {
        const auto body=o["assignments"].toObject();const auto k=scoped(QStringLiteral("point_assignment_set"),p,r,"assignments");
        if(!entity(k,participant,o,Class::Configuration,error)||!parent(k,p,r,error))return false;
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
            if(!entity(key,participant,body,Class::RuntimeBoundary,error,nullptr)||!parent(key,p,revisionId,error)||!fact({"scope.graph",p,version},text(body,"contentSha256").toLatin1(),error)||!fact({"scope.points",p,version},digest(graph["points"]),error))return false;
            for(const auto &value:graph["points"].toArray()) {const auto row=value.toObject();if(!fact({"scope.point",p,version,text(row,"pointId")},digest(row),error)||(!row["tombstone"].toBool()&&!ref(key,scoped(QStringLiteral("logical_point"),p,revisionId,text(row,"pointId")),Ref::Required,error)))return false;}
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
                if(!pointRefs(sub,cp,cr,text(input,"pointId"),text(input,"bindingId"),{},text(target,"nodeId"),error,enabled))return false;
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
        ruleFingerprints[packageRecoveryEntityKeyString(k)]=alarm::alarmRuleFingerprint(a);return true;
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
        if(!consumer.isEmpty()&&!ref(k,scoped(QStringLiteral("event_input_stream"),p,{},streamOwner),Ref::Required,error))return false;
        return stream(payload,p,n,s,consumer,{},0,0,number(o,"nextSequence"),bytes,error);
    }
    if(participant==u"event.inputs"){
        const auto n=text(o,"nodeId"),s=text(o,"streamId");
        for(const auto &value:o["events"].toArray()){
            integration::forward_::ForwardEvent e;if(!integration::forward_::EventBatchCodec::decodeEvent(value.toObject(),&e))return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
            const auto from=archive(payload,p,e.effectiveConfigRevision);
            if(!pointProvenance(from,p,e.effectiveConfigRevision,e.pointId.value_or(QString{}),e.bindingId.value_or(QString{}),e.channelId,n,error)
                ||!stream(payload,p,n,s,{},{},0,e.sequence,0,json(value),error))return false;
        }
        check("HISTORICAL_NATURAL_KEY_DEDUP_NOT_PROVEN");return true;
    }
    if(participant==u"history.samples"){
        std::optional<history::HistorySample> sample;if(!HistorySamplePackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&sample)||!sample)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto &s=*sample;const auto from=archive(payload,s.identity.projectId,s.identity.configRevision);
        return pointProvenance(from,s.identity.projectId,s.identity.configRevision,s.point.pointId,s.point.bindingId,s.point.channelId,s.identity.nodeId,error)
            &&stream(payload,s.identity.projectId,s.identity.nodeId,s.identity.streamId,{},s.identity.instanceId,s.sessionEpoch,s.sequence,0,bytes,error,s.point.pointId);
    }
    if(participant==u"history.eventSamples"){
        std::optional<history::EventHistorySample> sample;if(!EventHistorySamplePackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&sample)||!sample)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        integration::forward_::ForwardEvent e;if(!integration::forward_::EventBatchCodec::decodeEvent(sample->event,&e))return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto &s=sample->stream;const auto from=archive(payload,s.projectId,e.effectiveConfigRevision);
        check("HISTORICAL_INPUT_CONTENT_JOIN_NOT_PROVEN");check("HISTORICAL_NATURAL_KEY_DEDUP_NOT_PROVEN");
        return pointProvenance(from,s.projectId,e.effectiveConfigRevision,e.pointId.value_or(QString{}),e.bindingId.value_or(QString{}),e.channelId,s.nodeId,error)
            &&stream(payload,s.projectId,s.nodeId,s.streamId,{},{},0,e.sequence,0,bytes,error);
    }
    if(participant==u"realtime.pointCheckpoints"){
        std::optional<realtime::PointCheckpoint> record;if(!PointCheckpointPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&record)||!record)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        realtime::PointPartitionSnapshot snapshot;if(!realtime::validatePointCheckpoint(*record,&snapshot))return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto k=scoped(QStringLiteral("point_checkpoint"),record->projectId,record->configRevision,record->nodeId);
        if(!entity(k,participant,o,Class::RuntimeBoundary,error,nullptr))return false;
        for(const auto &point:snapshot.points)if(!pointRefs(k,record->projectId,record->configRevision,point.pointId,point.bindingId,point.channelId,record->nodeId,error))return false;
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
        if(!value->state.acknowledgedBy.isEmpty()&&!ref(k,global(QStringLiteral("human_user"),value->state.acknowledgedBy),Ref::HistoricalProvenance,error))return false;
        return true;
    }
    if(participant==u"alarm.recoveryAnchors"){
        std::optional<alarm::AlarmRecoveryAnchorRecord> value;if(!AlarmRecoveryAnchorPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&value)||!value)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto &a=value->anchor;const auto k=scoped(QStringLiteral("alarm_recovery_anchor"),a.identity.projectId,a.identity.configRevision,a.anchorId);
        if(!ordinal(participant,value->ordinal,error)||!entity(k,participant,o,Class::RuntimeBoundary,error,nullptr)||!parent(k,a.identity.projectId,a.identity.configRevision,error)||!node(k,a.identity.nodeId,error))return false;
        const auto ordinalKey=scoped(QStringLiteral("alarm_anchor_ordinal"),{},{},QString::number(value->ordinal));
        if(!entity(ordinalKey,participant,QJsonObject{{"anchorId",a.anchorId},{"projectId",a.identity.projectId}},Class::RuntimeBoundary,error,nullptr))return false;
        for(const auto &point:value->snapshot.points)if(!pointRefs(k,a.identity.projectId,a.identity.configRevision,point.pointId,point.bindingId,point.channelId,a.identity.nodeId,error))return false;
        for(const auto &rule:value->rules){const auto rk=scoped(QStringLiteral("alarm_rule"),rule.projectId,rule.configRevision,rule.ruleId);if(!ref(k,rk,Ref::Required,error))return false;if(!requireRuleFingerprint(rk,alarm::alarmRuleFingerprint(rule),error))return false;}
        check("HISTORICAL_INPUT_CONTENT_JOIN_NOT_PROVEN");return true;
    }
    if(participant==u"alarm.recoveryCheckpoints"){
        std::optional<alarm::AlarmRecoveryCheckpointRecord> value;if(!AlarmRecoveryCheckpointPackageCodec::decode(bytes,ProjectPackageImportMode::BackupRestore,&value)||!value)return fail(error,"RECOVERY_TYPED_RECORD_INVALID");
        const auto &a=value->anchor;const auto &rule=value->runtime.rule;
        const auto k=scoped(QStringLiteral("alarm_recovery_checkpoint"),rule.projectId,rule.configRevision,value->checkpointId);
        if(!entity(k,participant,o,Class::RuntimeBoundary,error,nullptr)||!ref(k,scoped(QStringLiteral("alarm_anchor_ordinal"),{},{},QString::number(value->anchorOrdinal)),Ref::Required,error)
            ||!ref(k,scoped(QStringLiteral("alarm_recovery_anchor"),a.identity.projectId,a.identity.configRevision,a.anchorId),Ref::Required,error)
            ||!ref(k,scoped(QStringLiteral("alarm_rule"),rule.projectId,rule.configRevision,rule.ruleId),Ref::Required,error))return false;
        return requireRuleFingerprint(scoped(QStringLiteral("alarm_rule"),rule.projectId,rule.configRevision,rule.ruleId),alarm::alarmRuleFingerprint(rule),error);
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
    if(participant==u"identity.administrationAudit"){
        const auto from=archive(payload,p);if(!ordinal(participant,number(o,"auditSequence"),error))return false;
        if(!p.isEmpty()&&!ref(from,project(p),Ref::HistoricalProvenance,error))return false;
        if(!ref(from,global(QStringLiteral("historical_actor"),text(o,"actorId")),Ref::HistoricalProvenance,error))return false;
    }else if(participant==u"project.publicationTasks"){
        const auto from=archive(payload,p,r);if(!historical(from,p,r,{},{},{},error)||!node(from,text(o,"nodeId"),error))return false;
        if(!text(o,"expectedActualRevision").isEmpty()&&!ref(from,revision(p,text(o,"expectedActualRevision")),Ref::HistoricalProvenance,error))return false;
        if(!ref(from,global(QStringLiteral("historical_actor"),text(o,"initiatedBy")),Ref::HistoricalProvenance,error))return false;
    }else if(participant==u"project.engineeringOperations"||participant==u"equipment.operations"||participant==u"project.forwardingOperations"){
        const auto from=archive(payload,p,r);if(!historical(from,p,r,{},{},{},error))return false;
        if(!ref(from,global(QStringLiteral("historical_actor"),text(o,"actorUserId")),Ref::HistoricalProvenance,error))return false;
    }else if(participant==u"control.commands"||participant==u"control.targetOperations"){
        const auto record=o["record"].toObject();const auto cp=text(record,"projectId");const auto from=archive(payload,cp);
        if(!ref(from,project(cp),Ref::HistoricalProvenance,error))return false;
        const auto actor=participant==u"control.commands"?text(record["actor"].toObject(),"actorId"):text(record,"actorId");
        if(!actor.isEmpty()&&!ref(from,global(QStringLiteral("historical_actor"),actor),Ref::HistoricalProvenance,error))return false;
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
    }else if(participant==u"alarm.recoveryRecords"){
        if(!ordinal(participant,number(o,"ordinal"),error))return false;
        const auto record=o["record"].toObject();const auto from=archive(payload,text(record,"projectId"),text(record,"configRevision"));
        if(!historical(from,from.projectId,from.revisionId,text(record,"pointId"),text(record,"bindingId"),text(record,"channelId"),error)||!node(from,text(record,"nodeId"),error))return false;
        if(!text(record,"ruleId").isEmpty()&&!ref(from,scoped(QStringLiteral("alarm_rule"),from.projectId,from.revisionId,text(record,"ruleId")),Ref::HistoricalProvenance,error))return false;
        check("HISTORICAL_INPUT_CONTENT_JOIN_NOT_PROVEN");
    }else return fail(error,"RECOVERY_PARTICIPANT_UNSUPPORTED");
    check("HISTORICAL_PROVENANCE_REVIEW_REQUIRED");check("HISTORICAL_NATURAL_KEY_DEDUP_NOT_PROVEN");return true;
}

bool PackageRecoveryCatalogProjector::Impl::close(quint32 source,bool verify,PackageRecoveryCatalog *out,QString *error){
    if(!out||!valid||failed||finished||!source)return fail(error,"RECOVERY_PROJECTOR_CLOSED");
    finished=true;
    catalog.sourceSchemaVersion=source;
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
    for(auto it=scopeCurrentPoints.cbegin();it!=scopeCurrentPoints.cend();++it)if(!scopeHeadVersions.contains(it.key()))return fail(error,"RECOVERY_SCOPE_POINTS_WITHOUT_HEAD");
    for(auto it=scopeHeadVersions.cbegin();it!=scopeHeadVersions.cend();++it) {
        if(it.value()==u"0") {if(!scopeCurrentPoints.value(it.key()).isEmpty())return fail(error,"RECOVERY_SCOPE_POINTS_WITHOUT_HEAD");continue;}
        bool matchedActive=false;for(const auto &p:catalog.projects)if(p.projectId==it.key()){matchedActive=p.activeRevisionId==scopeHeadRevisions.value(it.key());break;}if(!matchedActive)return fail(error,"RECOVERY_SCOPE_ACTIVE_REVISION_MISMATCH");
        if(!scopeCurrentPoints.value(it.key()).isEmpty()&&scopeCurrentPointVersions.value(it.key())!=QSet<QString>{it.value()})return fail(error,"RECOVERY_SCOPE_POINT_HEAD_VERSION_MISMATCH");
        QJsonArray rows;for(const auto &point:scopeCurrentPoints.value(it.key()))rows.append(point);
        if(!relation({"scope.points",it.key(),it.value()},digest(rows),"RECOVERY_SCOPE_CURRENT_POINTS_INCOMPLETE",error))return false;
    }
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
            if(count==std::numeric_limits<quint64>::max()||s.nextSequence!=count+1)return fail(error,"RECOVERY_EVENT_STREAM_WATERMARK_MISMATCH");
        }
        for(const auto &[id,value]:streams){
            const auto &s=value->summary;if(s.participantId!=u"event.consumerCheckpoints"&&s.participantId!=u"event.inputs")continue;
            const auto inputKey=tuple(QJsonArray{QStringLiteral("event.inputStreamCheckpoints"),s.projectId,s.nodeId,s.streamId,QString{},QString{},QStringLiteral("0")});
            const auto input=streams.find(inputKey);if(input==streams.end())return fail(error,"RECOVERY_EVENT_STREAM_CHECKPOINT_MISSING");
            if(s.participantId==u"event.consumerCheckpoints"&&s.nextSequence>input->second->summary.nextSequence)return fail(error,"RECOVERY_CONSUMER_AHEAD_OF_INPUT");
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
        if(m.sourceSchemaVersion!=30&&m.sourceSchemaVersion!=31&&m.sourceSchemaVersion!=32&&m.sourceSchemaVersion!=33&&m.sourceSchemaVersion!=34)return fail(why,"STAGING_SOURCE_SCHEMA_UNSUPPORTED");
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
    for(const auto &s:candidate.streams)if(s.participantId==u"event.inputStreamCheckpoints")
        streamEntries.insert(tuple(QJsonArray{s.participantId,s.projectId,s.nodeId,s.streamId}),&s);
    for(const auto &w:authenticated.watermarks)if(w.participantId==u"event.inputStreamCheckpoints"&&!w.projectId.isEmpty()){
        const auto s=streamEntries.value(tuple(QJsonArray{w.participantId,w.projectId,w.nodeId,w.streamId}),nullptr);
        if(!s||s->nextSequence!=w.nextSequence||s->recordCount!=w.recordCount||s->contentSha256!=w.contentSha256)return fail(error,"RECOVERY_MANIFEST_STREAM_BOUNDARY_MISMATCH");
    }
    if(!control.check(error))return false;*manifest=std::move(authenticated);*catalog=std::move(candidate);return true;
}
} // namespace powercommscada::project
