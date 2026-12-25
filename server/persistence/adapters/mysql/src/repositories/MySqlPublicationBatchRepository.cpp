#include "powercommscada/persistence/mysql/MySqlPublicationBatchRepository.h"
#include "../infrastructure/AutomaticHistoryPublicationPrivate.h"
#include "powercommscada/persistence/mysql/MySqlEquipmentScopeRepository.h"
#include "powercommscada/persistence/mysql/MySqlAuditAppend.h"
#include "powercommscada/persistence/ThreadBoundResource.h"
#include "powercommscada/integration/forward/RuntimeModelValidator.h"
#include "powercommscada/project/ProjectRevision.h"
#include "../infrastructure/MySqlDriverRegistration.h"
#include "../infrastructure/ForwardingArtifactPrivate.h"
#include "../infrastructure/RuntimeBundlePrivate.h"
#include "../infrastructure/PublicationNodeOwnershipPrivate.h"
#include "../infrastructure/EquipmentPersistencePrivate.h"
#include "../infrastructure/ControlPersistencePrivate.h"
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QTimeZone>
#include <QJsonDocument>
#include <QJsonArray>
#include <QCryptographicHash>
#include <QUuid>
#include <limits>
#include <algorithm>

namespace powercommscada::persistence::mysql {
namespace {
using namespace project;
template<typename T>DbResult<T> problem(DbErrorCode code,QString diagnostic){return DbResult<T>::failure({code,QStringLiteral("聚合发布条件未满足，请查询原批次逐节点状态"),std::move(diagnostic),false});}
template<typename T>DbResult<T> storage(const QSqlError &error){return DbResult<T>::failure({error.type()==QSqlError::ConnectionError?DbErrorCode::Unavailable:DbErrorCode::Internal,QStringLiteral("聚合发布存储不可用"),QStringLiteral("PUBLICATION_BATCH_SQL_FAILED"),true});}
bool execute(QSqlQuery &q,const QString &sql,const QVariantList &args={}){q.prepare(sql);for(const auto &v:args)q.addBindValue(v);return q.exec();}
QDateTime utc(const QVariant &v){auto time=v.toDateTime();time.setTimeZone(QTimeZone::UTC);return time;}
struct BatchArtifact {
    QString format = QStringLiteral("legacy");
    QByteArray digest, planDigest;
    quint64 version = 0;
    bool derived = false;
    QSet<QString> inputs;
};
// Project/revision locks pin the source while blocks are validated. The shared
// admission lease is released after each node, never copied into a receipt.
DbResult<BatchArtifact> artifact(QSqlDatabase &db, QStringView project, QStringView revision,
    QStringView node, quint64 sourceVersion,
    const std::shared_ptr<PowerComm::ForwardWire::RuntimeBundleBudget> &budget) {
    QSqlQuery q(db);
    if(!execute(q,"SELECT (SELECT COUNT(*) FROM project_runtime_bundles WHERE revision_id=? AND node_id=?),(SELECT COUNT(*) FROM project_node_runtime_artifacts WHERE revision_id=? AND node_id=?)",{revision.toString(),node.toString(),revision.toString(),node.toString()})||!q.next())return storage<BatchArtifact>(q.lastError());
    const bool bundle=q.value(0).toBool(),legacy=q.value(1).toBool();q.finish();
    if(bundle==legacy)return problem<BatchArtifact>(DbErrorCode::Conflict,"PUBLICATION_BATCH_ARTIFACT_FORMAT_CONFLICT");
    BatchArtifact result;
    if(bundle) {
        if(!budget)return problem<BatchArtifact>(DbErrorCode::Unavailable,"PUBLICATION_BUNDLE_NOT_READY");
        const auto lease=budget->tryAcquire(PowerComm::ForwardWire::RuntimeBundleBudget::MaximumBytes);
        if(!lease)return problem<BatchArtifact>(DbErrorCode::CapacityExceeded,"PUBLICATION_BUNDLE_BUDGET_EXHAUSTED");
        auto loaded=readRuntimeBundle(db,revision,node);
        if(!loaded)return DbResult<BatchArtifact>::failure(loaded.error());
        if(!loaded.value())return problem<BatchArtifact>(DbErrorCode::Conflict,"PUBLICATION_BATCH_ARTIFACT_MISSING");
        const auto &a=*loaded.value();const auto &manifest=a.bundle.manifest;
        if(manifest.projectId!=project||manifest.sourceRowVersion!=sourceVersion)return problem<BatchArtifact>(DbErrorCode::Conflict,"PUBLICATION_BATCH_ARTIFACT_STALE");
        result.format="bundle_v1";result.version=a.rowVersion;result.planDigest=manifest.planSha256;
        result.digest=QCryptographicHash::hash(PowerComm::ForwardWire::encodeRuntimeBundleManifest(manifest),QCryptographicHash::Sha256).toHex();
        // readRuntimeBundle has already decoded the complete model and
        // compared its derived plan with the stored canonical plan. Its point
        // IDs are exactly the validated DataInput bindings needed here; do not
        // decode the same large artifact a second time just to collect keys.
        for(const auto &partition:a.plan.partitions)
            for(const auto &point:partition.points)result.inputs.insert(point.pointId);
    } else {
        if(!execute(q,"SELECT model_json,model_sha256,row_version,source_row_version FROM project_node_runtime_artifacts WHERE revision_id=? AND node_id=? FOR UPDATE",{revision.toString(),node.toString()})||!q.next()||q.value(3).toULongLong()!=sourceVersion)return problem<BatchArtifact>(DbErrorCode::Conflict,"PUBLICATION_BATCH_ARTIFACT_MISSING_OR_STALE");
        const auto bytes=q.value(0).toByteArray();result.digest=q.value(1).toByteArray();result.version=q.value(2).toULongLong();q.finish();
        if(!validateForwardRuntimeModelArtifact(bytes,result.digest))return problem<BatchArtifact>(DbErrorCode::InvalidData,"PUBLICATION_BATCH_ARTIFACT_DIGEST_INVALID");
        const auto valid=validateNodeForwardingArtifact(db,project,revision,node,bytes);if(!valid)return DbResult<BatchArtifact>::failure(valid.error());
        QHash<QString,integration::forward_::PublishedInputBinding> inputs;
        if(!integration::forward_::FrameworkAppRuntimeModelValidator{}.inputBindings(bytes,&inputs))return problem<BatchArtifact>(DbErrorCode::InvalidData,"PUBLICATION_BATCH_INPUT_MODEL_INVALID");
        for(auto it=inputs.cbegin();it!=inputs.cend();++it)result.inputs.insert(it.key());
        result.derived=QJsonDocument::fromJson(bytes).object().contains("scadaDerivedInputs");
    }
    return DbResult<BatchArtifact>::success(std::move(result));
}
DbResult<std::optional<PublicationBatch>> read(QSqlDatabase &db,QStringView p,QStringView id,bool lock=false){
    using R=DbResult<std::optional<PublicationBatch>>;QSqlQuery q(db);
    if(!execute(q,QStringLiteral("SELECT batch_id,project_id,revision_id,operation_id,initiated_by,expected_actual_revision,request_sha256,source_row_version,project_row_version,batch_status,row_version,created_at,updated_at FROM project_publication_batches WHERE project_id=? AND batch_id=?")+(lock?QStringLiteral(" FOR UPDATE"):QString{}),{p.toString(),id.toString()}))return storage<std::optional<PublicationBatch>>(q.lastError());
    if(!q.next())return R::success({});PublicationBatch b;b.batchId=q.value(0).toString();b.projectId=q.value(1).toString();b.revisionId=q.value(2).toString();b.operationId=q.value(3).toString();b.initiatedBy=q.value(4).toString();b.expectedActualRevision=q.value(5).toString();b.requestSha256=QByteArray::fromHex(q.value(6).toByteArray());b.sourceRowVersion=q.value(7).toULongLong();b.projectRowVersion=q.value(8).toULongLong();b.status=q.value(9).toString();b.rowVersion=q.value(10).toULongLong();b.createdAtUtc=utc(q.value(11));b.updatedAtUtc=utc(q.value(12));q.finish();
    if(!execute(q,QStringLiteral("SELECT t.publication_id,t.node_id,t.initiated_by,t.expected_actual_revision,t.source_row_version,t.artifact_row_version,t.model_sha256,t.activation_required,t.task_status,t.row_version,t.created_at,t.updated_at,COALESCE(n.partition_input_count,n.input_count),n.derived,n.applied_proof,n.ready_proof,n.row_version,t.artifact_format FROM project_publication_batch_nodes n JOIN project_publication_tasks t ON t.publication_id=n.publication_id WHERE n.batch_id=? ORDER BY n.node_id LIMIT 17")+(lock?QStringLiteral(" FOR UPDATE"):QString{}),{id.toString()}))return storage<std::optional<PublicationBatch>>(q.lastError());
    while(q.next()){PublicationBatchNode n;auto &t=n.task;t.projectId=b.projectId;t.revisionId=b.revisionId;t.publicationId=q.value(0).toString();t.nodeId=q.value(1).toString();t.initiatedBy=q.value(2).toString();t.expectedActualRevision=q.value(3).toString();t.sourceRowVersion=q.value(4).toULongLong();t.artifactRowVersion=q.value(5).toULongLong();t.modelSha256=q.value(6).toByteArray();t.activationRequired=q.value(7).toBool();if(!parsePublicationTaskStatus(q.value(8).toString(),&t.status))return problem<std::optional<PublicationBatch>>(DbErrorCode::InvalidData,"PUBLICATION_BATCH_TASK_INVALID");t.rowVersion=q.value(9).toULongLong();t.createdAtUtc=utc(q.value(10));t.updatedAtUtc=utc(q.value(11));n.inputCount=q.value(12).toULongLong();n.derived=q.value(13).toBool();
        for(int i=14;i<=15;++i)if(!q.value(i).isNull()){const auto bytes=q.value(i).toByteArray();const auto json=QJsonDocument::fromJson(bytes);if(!json.isObject()||bytes.size()>65536)return problem<std::optional<PublicationBatch>>(DbErrorCode::InvalidData,"PUBLICATION_BATCH_PROOF_INVALID");if(i==14)n.appliedProof=json.object();else n.readyProof=json.object();}n.rowVersion=q.value(16).toULongLong();t.artifactFormat=q.value(17).toString();b.nodes.append(n);}
    if(q.lastError().isValid())return storage<std::optional<PublicationBatch>>(q.lastError());if(!validatePublicationBatch(b))return problem<std::optional<PublicationBatch>>(DbErrorCode::InvalidData,"PUBLICATION_BATCH_RECORD_INVALID");return R::success(std::move(b));
}
DbResult<void> audit(QSqlDatabase &db,const PublicationBatch &b,const identity::CurrentSessionResult &session,QStringView action){
    identity::audit::AuditEvent e;e.projectId=b.projectId;e.actorId=b.initiatedBy;e.action=QStringLiteral("project.publication.batch.")+action.toString();e.subjectType="publication_task";e.subjectId=b.batchId;e.moduleId="project";e.outcome="success";e.occurredAtUtc=QDateTime::currentDateTimeUtc();e.context.sessionId=session.success->session.sessionId;e.context.authzVersion=session.success->user.authzVersion;e.context.taskId=b.batchId;e.context.configRevision=b.revisionId;e.context.sourceId="publication.batch.repository";e.context.reasonCode="PUBLICATION_BATCH_TRANSITION";e.details={{"count",b.nodes.size()},{"taskState",b.status},{"rowVersion",QString::number(b.rowVersion)}};const auto result=appendAuditWithinTransaction(db,e);return result?DbResult<void>::success():DbResult<void>::failure(result.error());
}
DbResult<void> saveOperation(QSqlDatabase &db,const PublicationBatch &b,QStringView op,QStringView action,const QByteArray &sha,QStringView actor){QSqlQuery q(db);if(!execute(q,"INSERT INTO project_publication_batch_operations(project_id,operation_id,batch_id,actor_id,request_sha256,action,receipt_json,created_at) VALUES(?,?,?,?,?,?,?,UTC_TIMESTAMP(6))",{b.projectId,op.toString(),b.batchId,actor.toString(),QString::fromLatin1(sha.toHex()),action.toString(),QJsonDocument(publicationBatchJson(b)).toJson(QJsonDocument::Compact)}))return storage<void>(q.lastError());return DbResult<void>::success();}
DbResult<std::optional<PublicationBatch>> prior(QSqlDatabase &db,QStringView p,QStringView op,QStringView actor,const QByteArray &sha){QSqlQuery q(db);if(!execute(q,"SELECT actor_id,request_sha256,receipt_json FROM project_publication_batch_operations WHERE project_id=? AND operation_id=? FOR UPDATE",{p.toString(),op.toString()}))return storage<std::optional<PublicationBatch>>(q.lastError());if(!q.next())return DbResult<std::optional<PublicationBatch>>::success({});if(q.value(0).toString()!=actor||q.value(1).toByteArray()!=sha.toHex())return problem<std::optional<PublicationBatch>>(DbErrorCode::Conflict,"PUBLICATION_BATCH_OPERATION_CONFLICT");PublicationBatch b;if(!decodePublicationBatch(QJsonDocument::fromJson(q.value(2).toByteArray()).object(),&b))return problem<std::optional<PublicationBatch>>(DbErrorCode::InvalidData,"PUBLICATION_BATCH_RECEIPT_INVALID");return DbResult<std::optional<PublicationBatch>>::success(b);}
bool matchingProof(const QJsonObject &proof,const PublicationBatchNode &n,const PublicationBatch &b,bool old=false){
    if(proof.size()>16||QJsonDocument(proof).toJson(QJsonDocument::Compact).size()>65536||proof["nodeId"]!=QJsonValue(n.task.nodeId)||proof["projectId"]!=QJsonValue(b.projectId)||proof["configRevision"]!=QJsonValue(old?b.expectedActualRevision:b.revisionId)||proof["instanceId"].toString().isEmpty()||proof["sessionEpoch"].toString().toULongLong()==0)return false;
    const auto at=QDateTime::fromString(proof["observedAt"].toString(),Qt::ISODateWithMs).toUTC(),now=QDateTime::currentDateTimeUtc();if(!at.isValid()||at>now||at.msecsTo(now)>2000)return false;
    if(old)return proof["kind"]==QJsonValue("knownOld")&&proof["committed"].isBool();
    return proof["publicationId"]==QJsonValue(n.task.publicationId)&&proof["modelSha256"]==QJsonValue(QString::fromLatin1(n.task.modelSha256));
}
equipment::ScopeAuthorization scopeActor(const identity::CurrentSessionResult &s){return {s.success->user.userId,s.success->session.sessionId,s.success->user.authzVersion,false,false,{},true};}
}
class MySqlPublicationBatchRepository::Impl{public:std::shared_ptr<PowerComm::ForwardWire::RuntimeBundleBudget> budget;ThreadBoundResource owner;QString name;QSqlDatabase db;~Impl(){db.close();db={};removeMySqlDatabase(name);}};
MySqlPublicationBatchRepository::MySqlPublicationBatchRepository(std::unique_ptr<Impl> impl):m_impl(std::move(impl)){}
MySqlPublicationBatchRepository::~MySqlPublicationBatchRepository()=default;
DbResult<std::unique_ptr<MySqlPublicationBatchRepository>> MySqlPublicationBatchRepository::connect(const MySqlProbeConfig &c,QStringView password,std::shared_ptr<PowerComm::ForwardWire::RuntimeBundleBudget> budget){using R=DbResult<std::unique_ptr<MySqlPublicationBatchRepository>>;auto p=std::make_unique<Impl>();p->budget=std::move(budget);p->name="publication-batch-"+QUuid::createUuid().toString(QUuid::WithoutBraces);p->db=registerMySqlDatabase(p->name);p->db.setHostName(c.host);p->db.setPort(c.port);p->db.setDatabaseName(c.databaseName);p->db.setConnectOptions(c.connectOptions+QStringLiteral(";MYSQL_OPT_RECONNECT=FALSE"));if(!p->db.open(c.username,password.toString()))return storage<std::unique_ptr<MySqlPublicationBatchRepository>>(p->db.lastError());QSqlQuery q(p->db);if(!q.exec("SET time_zone='+00:00'")||!q.exec("SET SESSION innodb_lock_wait_timeout=5"))return storage<std::unique_ptr<MySqlPublicationBatchRepository>>(q.lastError());return R::success(std::unique_ptr<MySqlPublicationBatchRepository>(new MySqlPublicationBatchRepository(std::move(p))));}
DbResult<std::optional<PublicationBatch>> MySqlPublicationBatchRepository::find(QStringView p,QStringView id){auto t=m_impl->owner.verifyAccess(u"mysql-publication-batch");if(!t)return DbResult<std::optional<PublicationBatch>>::failure(t.error());return read(m_impl->db,p,id);}
DbResult<std::optional<PublicationBatch>> MySqlPublicationBatchRepository::operation(QStringView p,QStringView op){auto t=m_impl->owner.verifyAccess(u"mysql-publication-batch");if(!t)return DbResult<std::optional<PublicationBatch>>::failure(t.error());QSqlQuery q(m_impl->db);if(!execute(q,"SELECT receipt_json FROM project_publication_batch_operations WHERE project_id=? AND operation_id=?",{p.toString(),op.toString()}))return storage<std::optional<PublicationBatch>>(q.lastError());if(!q.next())return DbResult<std::optional<PublicationBatch>>::success({});PublicationBatch b;if(!decodePublicationBatch(QJsonDocument::fromJson(q.value(0).toByteArray()).object(),&b))return problem<std::optional<PublicationBatch>>(DbErrorCode::InvalidData,"PUBLICATION_BATCH_RECEIPT_INVALID");return DbResult<std::optional<PublicationBatch>>::success(b);}
DbResult<QJsonObject> MySqlPublicationBatchRepository::sources(QStringView p,QStringView r){
    auto t=m_impl->owner.verifyAccess(u"mysql-publication-batch");if(!t)return DbResult<QJsonObject>::failure(t.error());auto &db=m_impl->db;if(!db.transaction())return storage<QJsonObject>(db.lastError());
    const auto reject=[&](QString code){db.rollback();return problem<QJsonObject>(DbErrorCode::Conflict,std::move(code));};QSqlQuery q(db);
    if(!execute(q,"SELECT row_version,active_revision_id FROM projects WHERE project_id=? FOR UPDATE",{p.toString()})||!q.next())return reject("PUBLICATION_BATCH_PROJECT_INVALID");const auto pv=q.value(0).toULongLong();const auto active=q.value(1).toString();q.finish();
    if(!execute(q,"SELECT row_version,based_on_revision_id FROM project_revisions WHERE project_id=? AND revision_id=? AND revision_status='draft' FOR UPDATE",{p.toString(),r.toString()})||!q.next())return reject("PUBLICATION_BATCH_SOURCE_INVALID");const auto rv=q.value(0).toULongLong();
    if (!active.isEmpty() && q.value(1).toString()!=active) return reject("PUBLICATION_BATCH_BASELINE_CHANGED");
    q.finish();
    const auto drawings = validateScreenPublication(db,p,r);
    if (!drawings) {db.rollback();return DbResult<QJsonObject>::failure(drawings.error());}
    const auto owners=authoritativePublicationNodes(db,p,r);if(!owners){db.rollback();return DbResult<QJsonObject>::failure(owners.error());}if(owners.value().isEmpty()||owners.value().size()>16)return reject("PUBLICATION_BATCH_NODE_COUNT_INVALID");auto nodes=owners.value().values();std::sort(nodes.begin(),nodes.end());QJsonArray result;integration::forward_::FrameworkAppRuntimeModelValidator validator;
    for(const auto &node:nodes){const auto a=artifact(db,p,r,node,rv,m_impl->budget);if(!a){db.rollback();return DbResult<QJsonObject>::failure(a.error());}const auto &v=a.value();result.append(QJsonObject{{"nodeId",node},{"artifactFormat",v.format},{"artifactRowVersion",QString::number(v.version)},{"modelSha256",QString::fromLatin1(v.digest)},{"inputCount",QString::number(v.inputs.size())},{"derived",v.derived}});}
    db.rollback();return DbResult<QJsonObject>::success({{"schemaVersion",1},{"projectId",p.toString()},{"revisionId",r.toString()},{"projectRowVersion",QString::number(pv)},{"revisionRowVersion",QString::number(rv)},{"nodes",result}});
}
DbResult<PublicationBatch> MySqlPublicationBatchRepository::create(const PublicationBatchCreate &r,const identity::CurrentSessionResult &session){
    using R=DbResult<PublicationBatch>;auto t=m_impl->owner.verifyAccess(u"mysql-publication-batch");if(!t)return R::failure(t.error());if(!publicationBatchAuthorized(session,r.projectId,false)||!isForwardingIdentifier(r.batchId)||!isForwardingIdentifier(r.operationId)||r.nodes.isEmpty()||r.nodes.size()>16)return problem<PublicationBatch>(DbErrorCode::PermissionDenied,"PUBLICATION_BATCH_CREATE_DENIED");
    auto &db=m_impl->db;if(!db.transaction())return storage<PublicationBatch>(db.lastError());const auto fail=[&](DbError e){db.rollback();return R::failure(std::move(e));};const auto reject=[&](QString code){db.rollback();return problem<PublicationBatch>(DbErrorCode::Conflict,std::move(code));};
    QSqlQuery q(db);if(!execute(q,"SELECT row_version,COALESCE(active_revision_id,''),project_status FROM projects WHERE project_id=? FOR UPDATE",{r.projectId})||!q.next())return reject("PUBLICATION_BATCH_PROJECT_INVALID");const auto projectVersion=q.value(0).toULongLong();const auto active=q.value(1).toString();const bool activate=q.value(2).toString()==u"pending_activation";if((q.value(2).toString()!=u"active"&&!activate)||!publicationBatchAuthorized(session,r.projectId,activate))return reject("PUBLICATION_BATCH_PROJECT_CONFLICT");q.finish();
    const auto actor=session.success->user.userId;const auto request=publicationBatchRequestDigest(r,actor);const auto existing=prior(db,r.projectId,r.operationId,actor,request);if(!existing)return fail(existing.error());if(existing.value()){db.rollback();return R::success(*existing.value());}
    if(projectVersion!=r.expectedProjectRowVersion)return reject("PUBLICATION_BATCH_PROJECT_CONFLICT");
    const auto authority=MySqlEquipmentScopeRepository::validatePublicationAuthorizationInTransaction(db,r.projectId,scopeActor(session),activate);if(!authority)return fail(authority.error());
    if(!execute(q,"SELECT publication_id FROM project_publication_tasks WHERE project_id=? AND task_status IN ('preparing','prepared','activating','node_applied_pending_commit','actual_unknown') LIMIT 1 FOR UPDATE",{r.projectId}))return fail(storage<void>(q.lastError()).error());
    if(q.next())return reject("PUBLICATION_BATCH_UNSETTLED_TASK");q.finish();
    if(!execute(q,"SELECT project_id,revision_status,row_version,based_on_revision_id FROM project_revisions WHERE revision_id=? FOR UPDATE",{r.revisionId})||!q.next()||q.value(0).toString()!=r.projectId||q.value(1).toString()!=u"draft"||q.value(2).toULongLong()!=r.expectedRevisionRowVersion)return reject("PUBLICATION_BATCH_SOURCE_CONFLICT");
    if (!active.isEmpty() && q.value(3).toString()!=active) return reject("PUBLICATION_BATCH_BASELINE_CHANGED");
    q.finish();
    const auto cleanupAuthorization = automatic_history::applyPublication(db, r.projectId, r.revisionId, active, scopeActor(session), false);
    if (!cleanupAuthorization) return fail(cleanupAuthorization.error());
    if(!execute(q,"SELECT batch_id FROM project_publication_batches WHERE project_id=? AND batch_status<>'ready' LIMIT 1 FOR UPDATE",{r.projectId}))return fail(storage<void>(q.lastError()).error());if(q.next())return reject("PUBLICATION_BATCH_PROJECT_BUSY");q.finish();
    const auto owners=authoritativePublicationNodes(db,r.projectId,r.revisionId);if(!owners)return fail(owners.error());QSet<QString> selected;QString previous;for(const auto &n:r.nodes){if(!n.artifactRowVersion||n.nodeId<=previous)return reject("PUBLICATION_BATCH_NODE_SET_INVALID");selected.insert(n.nodeId);previous=n.nodeId;}if(selected!=owners.value())return reject("PUBLICATION_BATCH_NODE_SET_MISMATCH");
    const auto equipment=validateEquipmentReferences(db,r.projectId,r.revisionId);if(!equipment)return fail(equipment.error());const auto controls=validateControlReferences(db,r.projectId,r.revisionId);if(!controls)return fail(controls.error());
    const auto drawings = validateScreenPublication(db,r.projectId,r.revisionId);
    if (!drawings) return fail(drawings.error());
    PublicationBatch b;b.batchId=r.batchId;b.projectId=r.projectId;b.revisionId=r.revisionId;b.operationId=r.operationId;b.initiatedBy=actor;b.expectedActualRevision=active;b.requestSha256=request;b.sourceRowVersion=r.expectedRevisionRowVersion;b.projectRowVersion=projectVersion;b.createdAtUtc=b.updatedAtUtc=QDateTime::currentDateTimeUtc();
    QSet<QString> inputIds;QHash<QString,QByteArray> plans;
    for(const auto &n:r.nodes){const auto loadedArtifact=artifact(db,r.projectId,r.revisionId,n.nodeId,r.expectedRevisionRowVersion,m_impl->budget);if(!loadedArtifact)return fail(loadedArtifact.error());const auto &a=loadedArtifact.value();if(a.version!=n.artifactRowVersion)return reject("PUBLICATION_BATCH_ARTIFACT_CONFLICT");for(const auto &point:a.inputs){if(inputIds.contains(point))return reject("PUBLICATION_BATCH_MULTIPLE_WRITERS");inputIds.insert(point);}
        PublicationBatchNode member;member.inputCount=a.inputs.size();member.derived=a.derived;auto &task=member.task;task.artifactFormat=a.format;task.publicationId=publicationBatchTaskId(r.batchId,n.nodeId,b.nodes.isEmpty());task.projectId=r.projectId;task.revisionId=r.revisionId;task.nodeId=n.nodeId;task.initiatedBy=actor;task.expectedActualRevision=active;task.sourceRowVersion=r.expectedRevisionRowVersion;task.artifactRowVersion=n.artifactRowVersion;task.modelSha256=a.digest;task.activationRequired=activate;task.createdAtUtc=task.updatedAtUtc=b.createdAtUtc;b.nodes.append(member);plans.insert(n.nodeId,a.planDigest);}
    if(std::any_of(b.nodes.cbegin(),b.nodes.cend(),[](const auto &n){return n.task.artifactFormat==u"bundle_v1";})&&std::any_of(b.nodes.cbegin(),b.nodes.cend(),[](const auto &n){return n.task.artifactFormat!=u"bundle_v1";}))return reject("PUBLICATION_BATCH_MIXED_FORMAT_UNSUPPORTED");
    if(!validatePublicationBatch(b))return reject("PUBLICATION_BATCH_INVALID");
    if(!execute(q,"INSERT INTO project_publication_batches(batch_id,project_id,revision_id,operation_id,initiated_by,expected_actual_revision,request_sha256,source_row_version,project_row_version,batch_status,row_version,created_at,updated_at) VALUES(?,?,?,?,?,?,?,?,?,'pending_authorization',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6))",{b.batchId,b.projectId,b.revisionId,b.operationId,b.initiatedBy,b.expectedActualRevision,QString::fromLatin1(request.toHex()),QVariant::fromValue(b.sourceRowVersion),QVariant::fromValue(b.projectRowVersion)}))return fail(storage<void>(q.lastError()).error());
    for(const auto &n:b.nodes){const auto &task=n.task;if(!execute(q,"INSERT INTO project_publication_tasks(publication_id,project_id,revision_id,node_id,initiated_by,expected_actual_revision,source_row_version,artifact_row_version,model_sha256,activation_required,task_status,row_version,created_at,updated_at,legacy_revision_id,legacy_node_id,bundle_revision_id,bundle_node_id,artifact_format) VALUES(?,?,?,?,?,?,?,?,?,?,'pending_authorization',1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6),?,?,?,?,?)",{task.publicationId,b.projectId,b.revisionId,task.nodeId,b.initiatedBy,b.expectedActualRevision,QVariant::fromValue(b.sourceRowVersion),QVariant::fromValue(task.artifactRowVersion),QString::fromLatin1(task.modelSha256),activate?1:0,task.artifactFormat==u"legacy"?QVariant(b.revisionId):QVariant{},task.artifactFormat==u"legacy"?QVariant(task.nodeId):QVariant{},task.artifactFormat==u"bundle_v1"?QVariant(b.revisionId):QVariant{},task.artifactFormat==u"bundle_v1"?QVariant(task.nodeId):QVariant{},task.artifactFormat}))return fail(storage<void>(q.lastError()).error());if(task.artifactFormat==u"bundle_v1"&&!execute(q,"INSERT INTO project_publication_bundle_bindings(publication_id,manifest_sha256,plan_sha256) VALUES(?,?,?)",{task.publicationId,QString::fromLatin1(task.modelSha256),QString::fromLatin1(plans.value(task.nodeId))}))return fail(storage<void>(q.lastError()).error());if(!execute(q,"INSERT INTO project_publication_batch_nodes(batch_id,node_id,publication_id,input_count,derived,partition_input_count,row_version) VALUES(?,?,?,?,?,?,1)",{b.batchId,task.nodeId,task.publicationId,task.artifactFormat==u"legacy"?QVariant::fromValue(n.inputCount):QVariant{},n.derived?1:0,task.artifactFormat==u"bundle_v1"?QVariant::fromValue(n.inputCount):QVariant{}}))return fail(storage<void>(q.lastError()).error());}
    const auto loaded=read(db,b.projectId,b.batchId);if(!loaded||!loaded.value())return reject("PUBLICATION_BATCH_CREATE_READBACK_FAILED");b=*loaded.value();auto op=saveOperation(db,b,r.operationId,u"create",request,actor);if(!op)return fail(op.error());auto logged=audit(db,b,session,u"create");if(!logged)return fail(logged.error());{const auto finalAuth=MySqlEquipmentScopeRepository::validatePublicationAuthorizationInTransaction(db,b.projectId,scopeActor(session),activate);if(!finalAuth)return fail(finalAuth.error());}if(!db.commit()){db.close();return problem<PublicationBatch>(DbErrorCode::CommitResultUnknown,"PUBLICATION_BATCH_COMMIT_UNKNOWN");}return R::success(b);
}

DbResult<PublicationBatch> MySqlPublicationBatchRepository::command(const PublicationBatchCommand &r,const identity::CurrentSessionResult &session){
    using R=DbResult<PublicationBatch>;auto thread=m_impl->owner.verifyAccess(u"mysql-publication-batch");if(!thread)return R::failure(thread.error());if(!publicationBatchAuthorized(session,r.projectId,false)||!isForwardingIdentifier(r.operationId))return problem<PublicationBatch>(DbErrorCode::PermissionDenied,"PUBLICATION_BATCH_COMMAND_DENIED");auto &db=m_impl->db;if(!db.transaction())return storage<PublicationBatch>(db.lastError());const auto fail=[&](DbError e){db.rollback();return R::failure(std::move(e));};const auto reject=[&](QString code){db.rollback();return problem<PublicationBatch>(DbErrorCode::Conflict,std::move(code));};QSqlQuery q(db);
    if(!execute(q,"SELECT row_version,COALESCE(active_revision_id,'') FROM projects WHERE project_id=? FOR UPDATE",{r.projectId})||!q.next())return reject("PUBLICATION_BATCH_PROJECT_INVALID");const auto projectVersion=q.value(0).toULongLong();const auto active=q.value(1).toString();q.finish();
    const auto input=QJsonDocument(QJsonObject{{"projectId",r.projectId},{"batchId",r.batchId},{"operationId",r.operationId},{"action",r.action},{"nodeId",r.nodeId},{"version",QString::number(r.expectedBatchRowVersion)},{"proof",r.action==u"retryKnownOld"?QJsonObject{}:r.proof}}).toJson(QJsonDocument::Compact),sha=QCryptographicHash::hash(input,QCryptographicHash::Sha256);
    const auto old=prior(db,r.projectId,r.operationId,session.success->user.userId,sha);if(!old)return fail(old.error());if(old.value()){db.rollback();return R::success(*old.value());}
    const auto loaded=read(db,r.projectId,r.batchId,true);if(!loaded)return fail(loaded.error());if(!loaded.value())return reject("PUBLICATION_BATCH_NOT_FOUND");auto b=*loaded.value();if(b.rowVersion!=r.expectedBatchRowVersion||b.initiatedBy!=session.success->user.userId||!publicationBatchAuthorized(session,b.projectId,b.expectedActualRevision.isEmpty()))return reject("PUBLICATION_BATCH_CAS_OR_ACTOR_CONFLICT");
    const auto authority=MySqlEquipmentScopeRepository::validatePublicationAuthorizationInTransaction(db,b.projectId,scopeActor(session),b.expectedActualRevision.isEmpty());if(!authority)return fail(authority.error());
    if(r.action==u"begin"){
        if(!execute(q,"SELECT t.publication_id FROM project_publication_tasks t LEFT JOIN project_publication_batch_nodes n ON n.publication_id=t.publication_id WHERE t.project_id=? AND t.task_status IN ('preparing','prepared','activating','node_applied_pending_commit','actual_unknown') AND (n.batch_id IS NULL OR n.batch_id<>?) LIMIT 1 FOR UPDATE",{b.projectId,b.batchId}))return fail(storage<void>(q.lastError()).error());
        if(q.next())return reject("PUBLICATION_BATCH_UNSETTLED_TASK");q.finish();
    }
    // A pending batch may have outlived an edit. Reject it before dispatch,
    // and recheck the locked draft before changing the active revision.
    // Reconciliation after commit must still be able to inspect old receipts.
    const bool starting = r.action==u"begin" && (b.status==u"pending_authorization"
        || b.status==u"blocked" || b.status==u"applying");
    if (starting || r.action==u"commit") {
        if (projectVersion!=b.projectRowVersion || active!=b.expectedActualRevision)
            return reject("PUBLICATION_BATCH_BASELINE_CHANGED");
        if (!execute(q,"SELECT based_on_revision_id FROM project_revisions WHERE project_id=? "
                       "AND revision_id=? AND revision_status='draft' AND row_version=? FOR UPDATE",
                     {b.projectId,b.revisionId,QVariant::fromValue(b.sourceRowVersion)}))
            return fail(storage<void>(q.lastError()).error());
        if (!q.next() || (!active.isEmpty() && q.value(0).toString()!=active))
            return reject("PUBLICATION_BATCH_REVISION_CHANGED");
        q.finish();
        const auto drawings = validateScreenPublication(db,b.projectId,b.revisionId);
        if (!drawings) return fail(drawings.error());
        const auto equipment = validateEquipmentReferences(db,b.projectId,b.revisionId);
        if (!equipment) return fail(equipment.error());
    }
    auto *member=static_cast<PublicationBatchNode*>(nullptr);for(auto &n:b.nodes)if(n.task.nodeId==r.nodeId)member=&n;
    if(r.action==u"begin") {if(b.status!=u"pending_authorization"&&b.status!=u"blocked"&&b.status!=u"applying"&&b.status!=u"committed_waiting_ready"&&b.status!=u"ready")return reject("PUBLICATION_BATCH_BEGIN_INVALID");
        const bool reconcileReady=b.status==u"ready"&&r.proof["mode"]==QJsonValue("reconcile");
        if(b.status==u"ready"&&active!=b.revisionId)return reject("PUBLICATION_BATCH_NOT_CURRENT");
        if(b.status==u"pending_authorization"||b.status==u"blocked")b.status="applying";
        if(reconcileReady){for(const auto &n:b.nodes)if(n.task.status!=PublicationTaskStatus::Completed||n.appliedProof.isEmpty())return reject("PUBLICATION_BATCH_ALL_APPLIED_REQUIRED");b.status="committed_waiting_ready";}
        if(b.status==u"applying"||reconcileReady){const auto head=MySqlEquipmentScopeRepository::lockHeadInTransaction(db,b.projectId);if(!head)return fail(head.error());if(!head.value().pendingPublicationId.isEmpty()&&head.value().pendingPublicationId!=b.batchId)return reject("PUBLICATION_BATCH_OTHER_INSTALLATION_PENDING");if(reconcileReady&&head.value().revisionId!=b.revisionId)return reject("PUBLICATION_BATCH_HEAD_CHANGED");if(!execute(q,"UPDATE project_scope_security_heads SET pending_publication_id=? WHERE project_id=?",{b.batchId,b.projectId}))return fail(storage<void>(q.lastError()).error());}
        // Explicit reconciliation rechecks current sessions/snapshots in this
        // same drive. Applied receipts and completed activation tasks stay fixed.
        if(reconcileReady&&!execute(q,"UPDATE project_publication_batch_nodes SET ready_proof=NULL,row_version=row_version+1 WHERE batch_id=?",{b.batchId}))return fail(storage<void>(q.lastError()).error());}
    else if(r.action==u"block"){if(b.status!=u"committed_waiting_ready"&&b.status!=u"ready")b.status="blocked";else b.status="committed_waiting_ready";if(!execute(q,"UPDATE project_scope_security_heads SET pending_publication_id=? WHERE project_id=?",{b.batchId,b.projectId}))return fail(storage<void>(q.lastError()).error());}
    else if(r.action==u"applied"){
        if(!member||!matchingProof(r.proof,*member,b)||!QStringList{"appliedReceipt","configState"}.contains(r.proof["kind"].toString())||r.proof["committed"]!=QJsonValue(true)||!(member->task.status==PublicationTaskStatus::NodeAppliedPendingCommit||member->task.status==PublicationTaskStatus::ActualUnknown))return reject("PUBLICATION_BATCH_APPLIED_PROOF_INVALID");
        if((r.proof.contains("schemaVersion")||r.proof.contains("requiredCapability"))
            &&(member->task.artifactFormat!=u"legacy"||!validateConfigurationAppliedProof(r.proof)))return reject("PUBLICATION_BATCH_APPLIED_PROOF_INVALID");
        if(pointDependencyPublication(*member)&&!validateConfigurationAppliedProof(r.proof))return reject("PUBLICATION_BATCH_CAPABILITY_DOWNGRADE");
        if(member->task.status==PublicationTaskStatus::ActualUnknown){if(!execute(q,"UPDATE project_publication_tasks SET task_status='node_applied_pending_commit',row_version=row_version+1,updated_at=UTC_TIMESTAMP(6) WHERE publication_id=? AND task_status='actual_unknown' AND row_version=?",{member->task.publicationId,QVariant::fromValue(member->task.rowVersion)})||q.numRowsAffected()!=1)return reject("PUBLICATION_BATCH_MEMBER_CAS_CONFLICT");}
        if(!execute(q,"UPDATE project_publication_batch_nodes SET applied_proof=?,row_version=row_version+1 WHERE batch_id=? AND node_id=?",{QJsonDocument(r.proof).toJson(QJsonDocument::Compact),b.batchId,r.nodeId}))return fail(storage<void>(q.lastError()).error());
    }else if(r.action==u"readyProof"){
        if(!member||!matchingProof(r.proof,*member,b)||member->task.status!=PublicationTaskStatus::Completed)return reject("PUBLICATION_BATCH_READY_PROOF_INVALID");
        if(pointDependencyPublication(*member)){
            if(!validateConfigurationReadyProof(r.proof))return reject("PUBLICATION_BATCH_CONFIGURATION_PROOF_REQUIRED");
        }else if(member->task.artifactFormat==u"bundle_v1") {
            if(!validatePartitionReadyProof(r.proof,member->inputCount))return reject("PUBLICATION_BATCH_READY_PROOF_INVALID");
            if(!execute(q,"SELECT b.plan_sha256,CASE WHEN OCTET_LENGTH(b.manifest_bytes)<=8388608 THEN b.manifest_bytes END FROM project_runtime_bundles b JOIN project_publication_bundle_bindings t ON t.plan_sha256=b.plan_sha256 AND t.manifest_sha256=b.manifest_sha256 WHERE b.revision_id=? AND b.node_id=? AND t.publication_id=?",{b.revisionId,member->task.nodeId,member->task.publicationId})||!q.next()||q.value(0).toByteArray()!=r.proof["planSha256"].toString().toLatin1())return reject("PUBLICATION_BATCH_READY_PLAN_CHANGED");
            const auto bytes=q.value(1).toByteArray();const auto plan=PowerComm::ForwardWire::decodeRuntimeBundleManifest(bytes);q.finish();
            if(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()!=member->task.modelSha256)return reject("PUBLICATION_BATCH_READY_MANIFEST_CHANGED");
            if(!plan)return reject("PUBLICATION_BATCH_READY_PLAN_INVALID");
            QHash<QString,qsizetype> expected;for(const auto &part:plan->partitions)if(part.pointCount)expected.insert(part.partitionId,part.pointCount);
            const auto rows=r.proof["partitions"].toArray();if(rows.size()!=expected.size())return reject("PUBLICATION_BATCH_READY_PARTITIONS_MISSING");
            for(const auto &row:rows){const auto a=row.toArray();if(expected.value(a[0].toString(),-1)!=a[5].toString().toLongLong())return reject("PUBLICATION_BATCH_READY_PARTITIONS_MISMATCH");}
        } else if(member->inputCount ? r.proof["kind"]!=QJsonValue("inputSnapshot")||r.proof["inputCount"]!=QJsonValue(QString::number(member->inputCount)) : r.proof["kind"]!=QJsonValue("outputState")||r.proof["committed"]!=QJsonValue(true)||r.proof["derivedCapability"]!=QJsonValue(true))return reject("PUBLICATION_BATCH_READY_PROOF_INVALID");
        if(!execute(q,"UPDATE project_publication_batch_nodes SET ready_proof=?,row_version=row_version+1 WHERE batch_id=? AND node_id=?",{QJsonDocument(r.proof).toJson(QJsonDocument::Compact),b.batchId,r.nodeId}))return fail(storage<void>(q.lastError()).error());
    }else if(r.action==u"retryKnownOld"){
        if(!member||b.status!=u"blocked"||!member->appliedProof.isEmpty()||!matchingProof(r.proof,*member,b,true)||!(member->task.status==PublicationTaskStatus::Failed||member->task.status==PublicationTaskStatus::Rejected||member->task.status==PublicationTaskStatus::ActualUnknown))return reject("PUBLICATION_BATCH_RETRY_NOT_KNOWN_OLD");
        if(b.expectedActualRevision.isEmpty()){if(r.proof["committed"]!=QJsonValue(false)||!r.proof["publicationId"].toString().isEmpty()||!r.proof["modelSha256"].toString().isEmpty())return reject("PUBLICATION_BATCH_OLD_STATE_INVALID");}
        else {
            if(r.proof["committed"]!=QJsonValue(true)||!execute(q,"SELECT artifact_format,source_row_version,model_sha256 FROM project_publication_tasks WHERE project_id=? AND revision_id=? AND node_id=? AND publication_id=? AND task_status='completed'",{b.projectId,b.expectedActualRevision,member->task.nodeId,r.proof["publicationId"].toString()})||!q.next())return reject("PUBLICATION_BATCH_OLD_STATE_INVALID");
            const auto format=q.value(0).toString();const auto source=q.value(1).toULongLong();const auto digest=q.value(2).toByteArray();q.finish();
            const auto old=artifact(db,b.projectId,b.expectedActualRevision,member->task.nodeId,source,m_impl->budget);
            if(!old||old.value().format!=format||old.value().digest!=digest||digest!=r.proof["modelSha256"].toString().toLatin1())return reject("PUBLICATION_BATCH_OLD_STATE_INVALID");
        }
        if(!execute(q,"UPDATE project_publication_tasks SET task_status='pending_authorization',row_version=row_version+1,updated_at=UTC_TIMESTAMP(6) WHERE publication_id=? AND row_version=?",{member->task.publicationId,QVariant::fromValue(member->task.rowVersion)})||q.numRowsAffected()!=1)return reject("PUBLICATION_BATCH_MEMBER_CAS_CONFLICT");
    }else if(r.action==u"commit"){
        const auto owners=authoritativePublicationNodes(db,b.projectId,b.revisionId);if(!owners)return fail(owners.error());QSet<QString> actual;for(const auto &n:b.nodes){actual.insert(n.task.nodeId);if(n.task.status!=PublicationTaskStatus::NodeAppliedPendingCommit||n.appliedProof.isEmpty()||n.appliedProof["configRevision"]!=QJsonValue(b.revisionId)||n.appliedProof["publicationId"]!=QJsonValue(n.task.publicationId)||n.appliedProof["modelSha256"]!=QJsonValue(QString::fromLatin1(n.task.modelSha256)))return reject("PUBLICATION_BATCH_ALL_APPLIED_REQUIRED");const auto a=artifact(db,b.projectId,b.revisionId,n.task.nodeId,b.sourceRowVersion,m_impl->budget);if(!a)return fail(a.error());if(a.value().format!=n.task.artifactFormat||a.value().version!=n.task.artifactRowVersion||a.value().digest!=n.task.modelSha256||quint64(a.value().inputs.size())!=n.inputCount)return reject("PUBLICATION_BATCH_ARTIFACT_CHANGED");if(n.task.artifactFormat==u"bundle_v1"){if(!execute(q,"SELECT manifest_sha256,plan_sha256 FROM project_publication_bundle_bindings WHERE publication_id=? FOR UPDATE",{n.task.publicationId})||!q.next()||q.value(0).toByteArray()!=a.value().digest||q.value(1).toByteArray()!=a.value().planDigest)return reject("PUBLICATION_BATCH_BUNDLE_BINDING_CHANGED");q.finish();}}if(actual!=owners.value())return reject("PUBLICATION_BATCH_NODE_SET_CHANGED");
        auto plan=MySqlEquipmentScopeRepository::lookupInstallationPlanInTransaction(db,b.projectId,b.revisionId,b.batchId);if(!plan)return fail(plan.error());if(!plan.value())return reject("PUBLICATION_BATCH_SCOPE_PLAN_MISSING");const auto actor=scopeActor(session);auto installed=MySqlEquipmentScopeRepository::installInTransaction(db,b.projectId,b.revisionId,plan.value()->planId,b.batchId,plan.value()->versions.graphVersion,[actor]{return actor;});if(!installed)return fail(installed.error());
        if(!execute(q,"UPDATE project_revisions SET revision_status='published',row_version=row_version+1,updated_at=UTC_TIMESTAMP(6) WHERE revision_id=? AND project_id=? AND revision_status='draft' AND row_version=?",{b.revisionId,b.projectId,QVariant::fromValue(b.sourceRowVersion)})||q.numRowsAffected()!=1)return reject("PUBLICATION_BATCH_REVISION_CHANGED");
        if(!execute(q,"UPDATE projects SET active_revision_id=?,project_status='active',row_version=row_version+1,updated_at=UTC_TIMESTAMP(6) WHERE project_id=? AND row_version=? AND COALESCE(active_revision_id,'')=?",{b.revisionId,b.projectId,QVariant::fromValue(b.projectRowVersion),b.expectedActualRevision})||q.numRowsAffected()!=1)return reject("PUBLICATION_BATCH_PROJECT_CHANGED");
        for(const auto &n:b.nodes)if(!execute(q,"UPDATE project_publication_tasks SET task_status='completed',row_version=row_version+1,updated_at=UTC_TIMESTAMP(6) WHERE publication_id=? AND row_version=? AND task_status='node_applied_pending_commit'",{n.task.publicationId,QVariant::fromValue(n.task.rowVersion)})||q.numRowsAffected()!=1)return reject("PUBLICATION_BATCH_MEMBER_CHANGED");
        const auto final=MySqlEquipmentScopeRepository::validateInstallationAuthorizationInTransaction(db,b.projectId,b.revisionId,b.batchId,[actor]{return actor;});if(!final)return fail(final.error());
        const auto cleanupAuthorization = automatic_history::applyPublication(db, b.projectId, b.revisionId, active, actor, true);
        if (!cleanupAuthorization) return fail(cleanupAuthorization.error());
        if(!execute(q,"UPDATE project_scope_security_heads SET pending_publication_id=? WHERE project_id=? AND revision_id=?",{b.batchId,b.projectId,b.revisionId}))return fail(storage<void>(q.lastError()).error());b.status="committed_waiting_ready";
    }else if(r.action==u"ready"){
        if(active!=b.revisionId||(b.status!=u"committed_waiting_ready"&&b.status!=u"ready"))return reject("PUBLICATION_BATCH_NOT_COMMITTED");for(const auto &n:b.nodes)if(n.task.status!=PublicationTaskStatus::Completed||n.appliedProof.isEmpty()||n.readyProof.isEmpty()||!matchingProof(n.readyProof,n,b))return reject("PUBLICATION_BATCH_CURRENT_PROOFS_REQUIRED");
        if(!execute(q,"UPDATE project_scope_security_heads SET pending_publication_id=NULL WHERE project_id=? AND revision_id=? AND pending_publication_id=?",{b.projectId,b.revisionId,b.batchId})||q.numRowsAffected()!=1)return reject("PUBLICATION_BATCH_HEAD_CHANGED");const auto actor=scopeActor(session);auto final=MySqlEquipmentScopeRepository::validateCommittedAuthorizationInTransaction(db,b.projectId,b.revisionId,b.batchId,[actor]{return actor;});if(!final)return fail(final.error());b.status="ready";
    }else return reject("PUBLICATION_BATCH_ACTION_INVALID");
    if(!execute(q,"UPDATE project_publication_batches SET batch_status=?,row_version=row_version+1,updated_at=UTC_TIMESTAMP(6) WHERE batch_id=? AND row_version=?",{b.status,b.batchId,QVariant::fromValue(b.rowVersion)})||q.numRowsAffected()!=1)return reject("PUBLICATION_BATCH_CAS_CONFLICT");const auto changed=read(db,b.projectId,b.batchId);if(!changed||!changed.value())return reject("PUBLICATION_BATCH_READBACK_FAILED");b=*changed.value();auto op=saveOperation(db,b,r.operationId,r.action,sha,session.success->user.userId);if(!op)return fail(op.error());auto logged=audit(db,b,session,r.action);if(!logged)return fail(logged.error());{const auto finalAuth=MySqlEquipmentScopeRepository::validatePublicationAuthorizationInTransaction(db,b.projectId,scopeActor(session),b.expectedActualRevision.isEmpty());if(!finalAuth)return fail(finalAuth.error());}if(!db.commit()){db.close();return problem<PublicationBatch>(DbErrorCode::CommitResultUnknown,"PUBLICATION_BATCH_COMMIT_UNKNOWN");}return R::success(b);
}
DbResult<quint64> MySqlPublicationBatchRepository::recover(){auto t=m_impl->owner.verifyAccess(u"mysql-publication-batch");if(!t)return DbResult<quint64>::failure(t.error());auto &db=m_impl->db;if(!db.transaction())return storage<quint64>(db.lastError());QSqlQuery q(db);if(!q.exec("UPDATE project_publication_batches b JOIN projects p ON p.project_id=b.project_id SET b.batch_status=CASE WHEN b.batch_status IN ('ready','committed_waiting_ready') THEN 'committed_waiting_ready' WHEN b.batch_status='pending_authorization' THEN 'pending_authorization' ELSE 'blocked' END,b.row_version=b.row_version+1,b.updated_at=UTC_TIMESTAMP(6) WHERE b.batch_status NOT IN ('ready','committed_waiting_ready') OR p.active_revision_id=b.revision_id")){db.rollback();return storage<quint64>(q.lastError());}const auto count=q.numRowsAffected();if(!q.exec("UPDATE project_publication_batch_nodes SET ready_proof=NULL,row_version=row_version+1")||!q.exec("UPDATE project_scope_security_heads h JOIN projects p ON p.project_id=h.project_id JOIN project_publication_batches b ON b.project_id=h.project_id SET h.pending_publication_id=b.batch_id WHERE (b.batch_status='committed_waiting_ready' AND b.revision_id=h.revision_id) OR (b.batch_status='blocked' AND COALESCE(p.active_revision_id,'')=b.expected_actual_revision)")){db.rollback();return storage<quint64>(q.lastError());}if(!db.commit()){db.close();return problem<quint64>(DbErrorCode::CommitResultUnknown,"PUBLICATION_BATCH_RECOVERY_UNKNOWN");}return DbResult<quint64>::success(count);}
}
