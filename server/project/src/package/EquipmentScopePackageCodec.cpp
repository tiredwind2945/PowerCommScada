#include "powercommscada/project/EquipmentScopePackageCodec.h"
#include "powercommscada/identity/ScopeGraph.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonArray>
#include <QSet>

namespace powercommscada::project {
namespace {
bool fail(QString *error) { if(error)*error=QStringLiteral("设备安全包记录的类型、引用或版本无效");return false; }
bool exact(const QJsonObject &o, const QSet<QString> &fields) { if(o.size()!=fields.size())return false;for(auto it=o.begin();it!=o.end();++it)if(!fields.contains(it.key()))return false;return true; }
bool version(const QJsonValue &v, quint64 *n) { bool ok=false;const auto text=v.toString();*n=text.toULongLong(&ok);return ok&&text==QString::number(*n); }
bool digest(const QJsonValue &v, QByteArray *bytes) { const auto text=v.toString();*bytes=QByteArray::fromHex(text.toLatin1());return bytes->size()==32&&QString::fromLatin1(bytes->toHex())==text; }
QByteArray bytes(const QJsonObject &o) { return QJsonDocument(o).toJson(QJsonDocument::Compact); }
bool parse(QByteArrayView payload, QJsonObject *out) { if(payload.isEmpty()||payload.size()>equipment::MaximumSecurityGraphBytes+65536)return false;QJsonParseError error;const auto d=QJsonDocument::fromJson(payload.toByteArray(),&error);if(error.error!=QJsonParseError::NoError||!d.isObject())return false;*out=d.object();return true; }
QJsonObject wrapper(QString type, QString projectId, QJsonObject record) { return {{"schemaVersion",1},{"recordType",type},{"projectId",projectId},{"activationEligible",false},{"record",record}}; }
bool archiveEnvelope(const QJsonObject &o, QStringView type) { return exact(o,{"schemaVersion","recordType","projectId","activationEligible","record"})&&o["schemaVersion"]==1&&o["recordType"].toString()==type&&o["activationEligible"]==false&&o["record"].isObject()&&equipment::isEquipmentIdentifier(o["projectId"].toString()); }
bool rewrite(const ReferenceRewriteMap &map, QStringView type, QString *id) { if(!map.contains(type,*id))return false;*id=map.rewrite(type,*id);return equipment::isEquipmentIdentifier(*id); }
bool securityRecord(const EquipmentScopeSecurityArchive &a) {
    if(!equipment::isEquipmentIdentifier(a.projectId))return false;
    const auto &o=a.record;quint64 graph=0,iam=0;QByteArray sha;
    if(a.kind=="head") {
        if(!exact(o,{"revisionId","graphVersion","iamVersion","contentSha256","pendingPublicationId"})||!version(o["graphVersion"],&graph)||!version(o["iamVersion"],&iam)||!iam||(!o["pendingPublicationId"].toString().isEmpty()&&!equipment::isEquipmentIdentifier(o["pendingPublicationId"].toString())))return false;
        return graph?equipment::isEquipmentIdentifier(o["revisionId"].toString())&&digest(o["contentSha256"],&sha):o["revisionId"]==""&&o["contentSha256"]=="";
    }
    if(a.kind=="graph") {
        if(!exact(o,{"graph","contentSha256","createdAt"})||!o["graph"].isObject()||!digest(o["contentSha256"],&sha))return false;
        const auto payload=bytes(o["graph"].toObject());identity::ScopeGraph value;const auto time=QDateTime::fromString(o["createdAt"].toString(),Qt::ISODateWithMs);
        return identity::decodeScopeGraph(payload,&value)&&value.projectId==a.projectId&&QCryptographicHash::hash(payload,QCryptographicHash::Sha256)==sha&&time.isValid()&&time.toUTC().toString(Qt::ISODateWithMs)==o["createdAt"].toString();
    }
    if(a.kind=="point") {
        identity::PointOwnerType owner;
        return exact(o,{"pointId","graphVersion","ownerType","ownerId","tombstone"})&&equipment::isEquipmentIdentifier(o["pointId"].toString())&&version(o["graphVersion"],&graph)&&graph&&identity::parsePointOwnerType(o["ownerType"].toString(),&owner)&&o["tombstone"].isBool()&&(owner==identity::PointOwnerType::Unassigned?o["ownerId"]=="":equipment::isEquipmentIdentifier(o["ownerId"].toString()));
    }
    return false;
}
}
PackageParticipantDescriptor PointAssignmentPackageCodec::descriptor() { return {"equipment.pointAssignments","equipment",1,{"project.revisions","project.logicalPoints","equipment.directory"},{PackageCoverage::FullProject,PackageCoverage::FullBackup},37}; }
QByteArray PointAssignmentPackageCodec::encode(const equipment::PointAssignmentRecord &record, PackageCoverage coverage) {
    if(coverage==PackageCoverage::SanitizedTemplate||!record.rowVersion)return {};const auto body=equipment::encodePointAssignments(record);if(body.isEmpty())return {};
    return bytes({{"schemaVersion",1},{"recordType","pointAssignments"},{"projectId",record.projectId},{"revisionId",record.revisionId},{"rowVersion",QString::number(record.rowVersion)},{"assignments",QJsonDocument::fromJson(body).object()}});
}
bool PointAssignmentPackageCodec::decode(QByteArrayView payload, ProjectPackageImportMode mode,const ReferenceRewriteMap &rewrites,equipment::PointAssignmentRecord *out,QString *error) {
    QJsonObject o;if(!out||!parse(payload,&o)||!exact(o,{"schemaVersion","recordType","projectId","revisionId","rowVersion","assignments"})||o["schemaVersion"]!=1||o["recordType"]!="pointAssignments"||!o["assignments"].isObject())return fail(error);
    equipment::PointAssignmentRecord record;if(!equipment::decodePointAssignments(bytes(o["assignments"].toObject()),&record,error)||!record.rowVersion||record.projectId!=o["projectId"].toString()||record.revisionId!=o["revisionId"].toString()||o["rowVersion"].toString()!=QString::number(record.rowVersion))return fail(error);
    if(mode==ProjectPackageImportMode::Clone) {
        if(!rewrite(rewrites,u"project",&record.projectId)||!rewrite(rewrites,u"projectRevision",&record.revisionId))return fail(error);
        for(auto &row:record.assignments) { if(!rewrite(rewrites,u"logicalPoint",&row.pointId)||(row.ownerType!="unassigned"&&!rewrite(rewrites,row.ownerType,&row.ownerId)))return fail(error); }
    }
    if(mode!=ProjectPackageImportMode::BackupRestore) {record.rowVersion=1;for(auto &row:record.assignments)row.rowVersion=1;}
    *out=std::move(record);if(error)error->clear();return true;
}
QByteArray PointAssignmentSegmentPackageCodec::encode(const PointAssignmentSegment &s,PackageCoverage coverage) {
    if(s.totalCount<1||s.totalCount>equipment::MaximumPublishedScopePoints||s.index<0||s.index>=(s.totalCount+499)/500
        ||s.record.assignments.size()!=qMin(500,s.totalCount-s.index*500))return {};
    QString prior;for(const auto &row:s.record.assignments){if(row.pointId<=prior)return {};prior=row.pointId;}
    const auto plain=PointAssignmentPackageCodec::encode(s.record,coverage);if(plain.isEmpty())return {};
    auto o=QJsonDocument::fromJson(plain).object();o["recordType"]="pointAssignmentsSegment";
    o["segment"]=QJsonObject{{"index",s.index},{"count",(s.totalCount+499)/500},{"totalCount",s.totalCount}};return bytes(o);
}
bool PointAssignmentSegmentPackageCodec::decode(QByteArrayView raw,ProjectPackageImportMode mode,const ReferenceRewriteMap &rewrites,PointAssignmentSegment *out,QString *error) {
    QJsonObject o;if(!out||raw.size()>512*1024||!parse(raw,&o)||!exact(o,{"schemaVersion","recordType","projectId","revisionId","rowVersion","assignments","segment"})||o["recordType"]!="pointAssignmentsSegment")return fail(error);
    const auto part=o.take("segment").toObject();
    if(!exact(part,{"index","count","totalCount"}))return fail(error);
    for(const auto *key:{"index","count","totalCount"})if(!part[key].isDouble()||part[key].toDouble()!=double(part[key].toInt(-1)))return fail(error);
    const int index=part["index"].toInt(),total=part["totalCount"].toInt();
    if(total<1||total>equipment::MaximumPublishedScopePoints||index<0||index>=(total+499)/500||part["count"].toInt()!=(total+499)/500)return fail(error);
    o["recordType"]="pointAssignments";equipment::PointAssignmentRecord record;
    if(!PointAssignmentPackageCodec::decode(bytes(o),ProjectPackageImportMode::BackupRestore,{},&record,error)
        ||record.assignments.size()!=qMin(500,total-index*500))return fail(error);
    QString prior;for(const auto &row:record.assignments){if(row.pointId<=prior)return fail(error);prior=row.pointId;}
    if(mode!=ProjectPackageImportMode::BackupRestore&&!PointAssignmentPackageCodec::decode(bytes(o),mode,rewrites,&record,error))return false;
    *out={std::move(record),index,total};if(error)error->clear();return true;
}
PackageParticipantDescriptor EquipmentScopeSecurityPackageCodec::descriptor() { return {"equipment.scopeSecurity","equipment",1,{"project.revisions","equipment.pointAssignments"},{PackageCoverage::FullBackup},37}; }
QByteArray EquipmentScopeSecurityPackageCodec::encode(const EquipmentScopeSecurityArchive &record) {
    if(!securityRecord(record))return {};auto o=wrapper("scopeSecurity",record.projectId,record.record);o["kind"]=record.kind;return bytes(o);
}
bool EquipmentScopeSecurityPackageCodec::decode(QByteArrayView payload,ProjectPackageImportMode mode,std::optional<EquipmentScopeSecurityArchive> *out,QString *error) {
    QJsonObject o;if(!out||!parse(payload,&o)||!o["kind"].isString())return fail(error);const auto kind=o.take("kind").toString();if(!archiveEnvelope(o,u"scopeSecurity"))return fail(error);
    EquipmentScopeSecurityArchive a{kind,o["projectId"].toString(),o["record"].toObject()};if(!securityRecord(a))return fail(error);if(mode==ProjectPackageImportMode::BackupRestore)*out=std::move(a);else out->reset();return true;
}
PackageParticipantDescriptor EquipmentScopePlanPackageCodec::descriptor() { return {"equipment.scopePlans","equipment",1,{"equipment.scopeSecurity","identity.accounts","project.publicationTasks"},{PackageCoverage::FullBackup},37}; }
QByteArray EquipmentScopePlanPackageCodec::encode(const EquipmentScopePlanArchive &a) {
    auto record=equipment::scopePlanToJson(a.plan);equipment::EquipmentScopePlan verified;if(!equipment::scopePlanFromJson(record,&verified)||(!a.publicationId.isEmpty()&&!equipment::isEquipmentIdentifier(a.publicationId)))return {};
    auto o=wrapper("scopePlan",a.plan.projectId,record);o["publicationId"]=a.publicationId;return bytes(o);
}
bool EquipmentScopePlanPackageCodec::decode(QByteArrayView payload,ProjectPackageImportMode mode,std::optional<EquipmentScopePlanArchive> *out,QString *error) {
    QJsonObject o;if(!out||!parse(payload,&o)||!o["publicationId"].isString())return fail(error);const auto publication=o.take("publicationId").toString();if(!archiveEnvelope(o,u"scopePlan"))return fail(error);
    EquipmentScopePlanArchive a;a.publicationId=publication;if((!publication.isEmpty()&&!equipment::isEquipmentIdentifier(publication))||!equipment::scopePlanFromJson(o["record"].toObject(),&a.plan,error)||a.plan.projectId!=o["projectId"].toString())return fail(error);if(mode==ProjectPackageImportMode::BackupRestore)*out=std::move(a);else out->reset();return true;
}
PackageParticipantDescriptor EquipmentScopeOperationPackageCodec::descriptor() { return {"equipment.scopeOperations","equipment",1,{"equipment.pointAssignments","equipment.scopePlans","identity.accounts"},{PackageCoverage::FullBackup},37}; }
QByteArray EquipmentScopeOperationPackageCodec::encode(const equipment::EquipmentScopeOperation &record) {
    const auto o=equipment::scopeOperationToJson(record);equipment::EquipmentScopeOperation verified;if(!equipment::scopeOperationFromJson(o,&verified))return {};return bytes(wrapper("scopeOperation",record.projectId,o));
}
bool EquipmentScopeOperationPackageCodec::decode(QByteArrayView payload,ProjectPackageImportMode mode,std::optional<equipment::EquipmentScopeOperation> *out,QString *error) {
    QJsonObject o;if(!out||!parse(payload,&o)||!archiveEnvelope(o,u"scopeOperation"))return fail(error);equipment::EquipmentScopeOperation record;if(!equipment::scopeOperationFromJson(o["record"].toObject(),&record,error)||record.projectId!=o["projectId"].toString())return fail(error);if(mode==ProjectPackageImportMode::BackupRestore)*out=std::move(record);else out->reset();return true;
}
}
