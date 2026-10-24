#include "powercommscada/project/PackageRecoveryCatalog.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>

namespace powercommscada::project {
QByteArray packageRecoveryEntityContentSha256(QStringView kind,const QJsonObject &record){
    return QCryptographicHash::hash(QJsonDocument(QJsonObject{{"kind",kind.toString()},{"record",record}}).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex();
}
namespace {
bool fail(QString *error, const char *code) { if (error) *error = QString::fromLatin1(code); return false; }
bool id(QStringView value, bool optional = false, int maximum = 64) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]*\\z"));
    return (optional && value.isEmpty()) || (!value.isEmpty() && value.size() <= maximum && pattern.matchView(value).hasMatch());
}
bool hash(QByteArrayView bytes) {
    if (bytes.size() != 64) return false;
    for (char value : bytes) if (!((value >= '0' && value <= '9') || (value >= 'a' && value <= 'f'))) return false;
    return true;
}
QJsonArray key(const PackageRecoveryEntityKey &value) {
    return {value.kind, value.projectId, value.revisionId, value.localId, value.containerId};
}
QByteArray digest(const QJsonValue &value) {
    const auto bytes = value.isArray() ? QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact)
                                      : QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact);
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}
QJsonObject metadata(const PackageRecoveryCatalog &c, QJsonArray *configuration,
                     QJsonArray *identity, QJsonArray *versions) {
    QJsonArray entities, subjects, projects, references, participants, streams;
    for (const auto &e : c.entities) {
        const QJsonObject object{{"key", key(e.key)}, {"participantId", e.participantId},
            {"entityClass", packageRecoveryEntityClassName(e.entityClass)},
            {"contentSha256", QString::fromLatin1(e.contentSha256)},
            {"hasRowVersion", e.hasRowVersion}, {"rowVersion", QString::number(e.rowVersion)}};
        entities.append(object);
        if (e.entityClass == PackageRecoveryEntityClass::Identity) identity->append(object);
        else if (e.entityClass != PackageRecoveryEntityClass::RuntimeBoundary) configuration->append(object);
    }
    for (const auto &s : c.identities) {
        const QJsonObject object{{"subjectId", s.subjectId}, {"subjectKind", s.subjectKind},
            {"normalizedUsernameSha256", QString::fromLatin1(s.normalizedUsernameSha256)},
            {"authzVersion", QString::number(s.authzVersion)}, {"hasPasswordHash", s.hasPasswordHash}, {"pepperRef", s.pepperRef}};
        subjects.append(object); identity->append(object);
        versions->append(QJsonArray{s.subjectKind, s.subjectId, QString::number(s.authzVersion)});
    }
    for (const auto &p : c.projects) projects.append(QJsonObject{{"projectId", p.projectId},
        {"status", p.status}, {"activeRevisionId", p.activeRevisionId}, {"rowVersion", QString::number(p.rowVersion)}});
    for (const auto &r : c.references) references.append(QJsonObject{{"from", key(r.from)}, {"to", key(r.to)},
        {"kind", packageRecoveryReferenceKindName(r.referenceKind)}, {"occurrenceCount", QString::number(r.occurrenceCount)}});
    for (const auto &p : c.participants) participants.append(QJsonObject{{"participantId", p.participantId},
        {"recordCount", QString::number(p.recordCount)}, {"bytes", QString::number(p.bytes)}, {"contentSha256", QString::fromLatin1(p.contentSha256)}});
    for (const auto &s : c.streams) streams.append(QJsonObject{{"participantId", s.participantId},
        {"projectId", s.projectId}, {"nodeId", s.nodeId}, {"streamId", s.streamId}, {"consumerId", s.consumerId},
        {"instanceId", s.instanceId}, {"sessionEpoch", QString::number(s.sessionEpoch)}, {"recordCount", QString::number(s.recordCount)},
        {"firstSequence", QString::number(s.firstSequence)}, {"lastSequence", QString::number(s.lastSequence)},
        {"nextSequence", QString::number(s.nextSequence)}, {"contentSha256", QString::fromLatin1(s.contentSha256)}});
    return {{"schemaVersion", int(c.schemaVersion)}, {"sourceSchemaVersion", double(c.sourceSchemaVersion)},
        {"entities", entities}, {"identities", subjects}, {"projects", projects}, {"references", references},
        {"participants", participants}, {"streams", streams}, {"externalSecretRefs", QJsonArray::fromStringList(c.externalSecretRefs)},
        {"requiredNodeIds", QJsonArray::fromStringList(c.requiredNodeIds)}, {"unresolvedChecks", QJsonArray::fromStringList(c.unresolvedChecks)},
        {"configurationReferencesVerified", c.configurationReferencesVerified}};
}
bool shape(const PackageRecoveryCatalog &c, QString *error) {
    if (c.schemaVersion != 1 || !c.sourceSchemaVersion || c.entities.size() > 1000000
        || c.references.size() > 4000000 || c.streams.size() > 10000 || c.identities.size() > 1000000
        || c.projects.size() > 10000 || c.participants.size() > 10000 || c.externalSecretRefs.size() > 10000
        || c.requiredNodeIds.size() > 10000 || c.unresolvedChecks.size() > 128) return fail(error, "RECOVERY_CATALOG_SHAPE_INVALID");
    QSet<QString> entities, identities, projects, participants, refs, streamKeys, usernames;
    for (const auto &e : c.entities) {
        if (!validatePackageRecoveryEntityKey(e.key)) return fail(error, "RECOVERY_ENTITY_INVALID");
        const auto k = packageRecoveryEntityKeyString(e.key);
        if (!validatePackageRecoveryEntityKey(e.key) || !id(e.participantId, false, 128) || !hash(e.contentSha256)
            || packageRecoveryEntityClassName(e.entityClass).isEmpty() || entities.contains(k)
            || (e.hasRowVersion ? !e.rowVersion : e.rowVersion != 0)) return fail(error, "RECOVERY_ENTITY_INVALID");
        entities.insert(k);
    }
    for (const auto &s : c.identities) {
        if (!id(s.subjectId) || s.subjectKind.size() > 32) return fail(error, "RECOVERY_IDENTITY_INVALID");
        const auto k = s.subjectKind + u':' + s.subjectId;
        if (!id(s.subjectId) || (s.subjectKind != u"human_user" && s.subjectKind != u"system_subject")
            || !s.authzVersion || identities.contains(k) || (s.subjectKind == u"human_user" && !hash(s.normalizedUsernameSha256))
            || (s.subjectKind == u"system_subject" && (!s.normalizedUsernameSha256.isEmpty() || s.hasPasswordHash || !s.pepperRef.isEmpty()))
            || (s.hasPasswordHash ? !id(s.pepperRef, false, 256) : !s.pepperRef.isEmpty())) return fail(error, "RECOVERY_IDENTITY_INVALID");
        if (!s.normalizedUsernameSha256.isEmpty()) {
            if (usernames.contains(QString::fromLatin1(s.normalizedUsernameSha256))) return fail(error, "RECOVERY_USERNAME_DUPLICATE");
            usernames.insert(QString::fromLatin1(s.normalizedUsernameSha256));
        }
        identities.insert(k);
    }
    for (const auto &p : c.projects) {
        if (!id(p.projectId) || !id(p.activeRevisionId, true) || !p.rowVersion || projects.contains(p.projectId)
            || (p.status != u"active" && p.status != u"pending_activation" && p.status != u"disabled")) return fail(error, "RECOVERY_PROJECT_INVALID");
        projects.insert(p.projectId);
    }
    for (const auto &p : c.participants) {
        if (!id(p.participantId, false, 128) || !hash(p.contentSha256) || participants.contains(p.participantId)
            || (p.recordCount ? !p.bytes : p.bytes != 0)) return fail(error, "RECOVERY_PARTICIPANT_INVALID");
        participants.insert(p.participantId);
    }
    for (const auto &r : c.references) {
        if (!validatePackageRecoveryEntityKey(r.from) || !validatePackageRecoveryEntityKey(r.to)) return fail(error, "RECOVERY_REFERENCE_INVALID");
        const auto k = QString::fromUtf8(QJsonDocument(QJsonArray{key(r.from), key(r.to), packageRecoveryReferenceKindName(r.referenceKind)}).toJson(QJsonDocument::Compact));
        if (!validatePackageRecoveryEntityKey(r.from) || !validatePackageRecoveryEntityKey(r.to) || !r.occurrenceCount
            || packageRecoveryReferenceKindName(r.referenceKind).isEmpty() || refs.contains(k)) return fail(error, "RECOVERY_REFERENCE_INVALID");
        refs.insert(k);
    }
    for (const auto &s : c.streams) {
        if (!id(s.participantId, false, 128) || !id(s.projectId) || !id(s.nodeId) || !id(s.streamId)
            || !id(s.consumerId, true) || !id(s.instanceId, true)) return fail(error, "RECOVERY_STREAM_INVALID");
        const auto k = QString::fromUtf8(QJsonDocument(QJsonArray{s.participantId,s.projectId,s.nodeId,s.streamId,s.consumerId,s.instanceId,QString::number(s.sessionEpoch)}).toJson(QJsonDocument::Compact));
        if (!id(s.participantId, false, 128) || !id(s.projectId) || !id(s.nodeId) || !id(s.streamId)
            || !id(s.consumerId, true) || !id(s.instanceId, true) || !hash(s.contentSha256) || streamKeys.contains(k)
            || ((s.firstSequence || s.lastSequence) && (!s.firstSequence || s.firstSequence > s.lastSequence))) return fail(error, "RECOVERY_STREAM_INVALID");
        streamKeys.insert(k);
    }
    for (const auto &list : {c.externalSecretRefs,c.requiredNodeIds,c.unresolvedChecks}) {
        QSet<QString> seen;
        for (const auto &value : list) {
            if (!id(value, false, 256) || seen.contains(value)) return fail(error, "RECOVERY_DEPENDENCY_INVALID");
            seen.insert(value);
        }
    }
    return true;
}
} // namespace
QString packageRecoveryEntityClassName(PackageRecoveryEntityClass value) {
    switch (value) {
    case PackageRecoveryEntityClass::Configuration: return QStringLiteral("configuration");
    case PackageRecoveryEntityClass::Identity: return QStringLiteral("identity");
    case PackageRecoveryEntityClass::DerivedArtifact: return QStringLiteral("derived_artifact");
    case PackageRecoveryEntityClass::RuntimeBoundary: return QStringLiteral("runtime_boundary");
    }
    return {};
}
QString packageRecoveryReferenceKindName(PackageRecoveryReferenceKind value) {
    switch (value) {
    case PackageRecoveryReferenceKind::Required: return QStringLiteral("required");
    case PackageRecoveryReferenceKind::HistoricalProvenance: return QStringLiteral("historical_provenance");
    case PackageRecoveryReferenceKind::ExternalTrust: return QStringLiteral("external_trust");
    }
    return {};
}
QString packageRecoveryEntityKeyString(const PackageRecoveryEntityKey &value) {
    return QString::fromUtf8(QJsonDocument(key(value)).toJson(QJsonDocument::Compact));
}
bool validatePackageRecoveryEntityKey(const PackageRecoveryEntityKey &k) {
    return id(k.kind) && id(k.projectId, true) && id(k.revisionId, true) && id(k.localId, true, 128)
        && id(k.containerId, true, 128) && (!k.projectId.isEmpty() || !k.localId.isEmpty() || !k.containerId.isEmpty());
}
bool validatePackageRecoveryCatalogLimits(const PackageRecoveryCatalogLimits &l) {
    return l.maximumEntities > 0 && l.maximumEntities <= 1000000 && l.maximumDistinctReferences > 0
        && l.maximumDistinctReferences <= 4000000 && l.maximumStreams > 0 && l.maximumStreams <= 10000
        && l.maximumMetadataBytes >= 1024 && l.maximumMetadataBytes <= 256ULL * 1024 * 1024;
}
quint64 packageRecoveryCatalogMetadataSizeEstimate(const PackageRecoveryCatalog &c) {
    quint64 bytes=4096;
    const auto keyBytes=[](const PackageRecoveryEntityKey &k){return quint64(k.kind.size()+k.projectId.size()+k.revisionId.size()+k.localId.size()+k.containerId.size())*3;};
    for(const auto &e:c.entities)bytes+=512+keyBytes(e.key)+quint64(e.participantId.size())*3;
    for(const auto &r:c.references)bytes+=768+keyBytes(r.from)+keyBytes(r.to);
    bytes+=quint64(c.identities.size())*1024+quint64(c.projects.size())*768+quint64(c.participants.size())*512;
    for(const auto &s:c.streams)bytes+=1024+quint64(s.participantId.size()+s.projectId.size()+s.nodeId.size()+s.streamId.size()+s.consumerId.size()+s.instanceId.size())*3;
    for(const auto &list:{c.externalSecretRefs,c.requiredNodeIds,c.unresolvedChecks})for(const auto &value:list)bytes+=128+quint64(value.size())*3;
    return bytes;
}
bool sealPackageRecoveryCatalog(PackageRecoveryCatalog *c, QString *error) {
    if (!c || !shape(*c, error)) return false;
    if(packageRecoveryCatalogMetadataSizeEstimate(*c)>256ULL*1024*1024)return fail(error,"RECOVERY_METADATA_LIMIT");
    auto result = *c;
    std::sort(result.entities.begin(), result.entities.end(), [](const auto &a,const auto &b){return packageRecoveryEntityKeyString(a.key)<packageRecoveryEntityKeyString(b.key);});
    std::sort(result.identities.begin(), result.identities.end(), [](const auto &a,const auto &b){return a.subjectKind==b.subjectKind?a.subjectId<b.subjectId:a.subjectKind<b.subjectKind;});
    std::sort(result.projects.begin(), result.projects.end(), [](const auto &a,const auto &b){return a.projectId<b.projectId;});
    std::sort(result.references.begin(), result.references.end(), [](const auto &a,const auto &b){
        return packageRecoveryEntityKeyString(a.from)+packageRecoveryEntityKeyString(a.to)+packageRecoveryReferenceKindName(a.referenceKind)
            <packageRecoveryEntityKeyString(b.from)+packageRecoveryEntityKeyString(b.to)+packageRecoveryReferenceKindName(b.referenceKind);});
    std::sort(result.participants.begin(),result.participants.end(),[](const auto&a,const auto&b){return a.participantId<b.participantId;});
    std::sort(result.streams.begin(),result.streams.end(),[](const auto&a,const auto&b){
        return QJsonDocument(QJsonArray{a.participantId,a.projectId,a.nodeId,a.streamId,a.consumerId,a.instanceId,QString::number(a.sessionEpoch)}).toJson(QJsonDocument::Compact)
            <QJsonDocument(QJsonArray{b.participantId,b.projectId,b.nodeId,b.streamId,b.consumerId,b.instanceId,QString::number(b.sessionEpoch)}).toJson(QJsonDocument::Compact);});
    for (auto *list : {&result.externalSecretRefs,&result.requiredNodeIds,&result.unresolvedChecks}) std::sort(list->begin(),list->end());
    QJsonArray config,identity,versions;
    const auto content = metadata(result,&config,&identity,&versions);
    if (QJsonDocument(content).toJson(QJsonDocument::Compact).size() > 256 * 1024 * 1024) return fail(error,"RECOVERY_METADATA_LIMIT");
    result.catalogSha256=digest(content);result.configurationSha256=digest(config);
    result.identitySha256=digest(identity);result.authzVectorSha256=digest(versions);
    *c=std::move(result);return true;
}
bool validatePackageRecoveryCatalog(const PackageRecoveryCatalog &c, QString *error) {
    if (!hash(c.catalogSha256)||!hash(c.configurationSha256)||!hash(c.identitySha256)||!hash(c.authzVectorSha256)) return fail(error,"RECOVERY_CATALOG_DIGEST_INVALID");
    auto expected=c;if(!sealPackageRecoveryCatalog(&expected,error))return false;
    return (expected.catalogSha256==c.catalogSha256&&expected.configurationSha256==c.configurationSha256
        &&expected.identitySha256==c.identitySha256&&expected.authzVectorSha256==c.authzVectorSha256)
        ||fail(error,"RECOVERY_CATALOG_DIGEST_MISMATCH");
}
} // namespace powercommscada::project
