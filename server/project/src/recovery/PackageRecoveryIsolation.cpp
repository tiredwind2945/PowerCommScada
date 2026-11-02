#include "powercommscada/project/PackageRecoveryIsolation.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "../package/PackageSensitiveKeyPrivate.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <limits>

namespace powercommscada::project {
namespace {
bool fail(QString *error,const char *code){if(error)*error=QString::fromLatin1(code);return false;}
bool id(QStringView value,int maximum=64){static const QRegularExpression p(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]*\\z"));return !value.isEmpty()&&value.size()<=maximum&&p.matchView(value).hasMatch();}
bool hash(QByteArrayView value){if(value.size()!=64)return false;for(char c:value)if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))return false;return true;}
bool code(QStringView value){static const QRegularExpression p(QStringLiteral("\\A[A-Z][A-Z0-9_]{0,63}\\z"));return value.size()<=64&&p.matchView(value).hasMatch();}
QByteArray json(const QJsonObject &o){return QJsonDocument(o).toJson(QJsonDocument::Compact);}
QByteArray sha(QByteArrayView b){return QCryptographicHash::hash(b,QCryptographicHash::Sha256).toHex();}
QString hex(const QByteArray &b){return QString::fromLatin1(b);}
QString b64(const QByteArray &b){return QString::fromLatin1(b.toBase64());}
QString utc(const QDateTime &t){return t.toUTC().toString(Qt::ISODateWithMs);}
bool fields(const QJsonObject&o,const QSet<QString>&f){if(o.size()!=f.size())return false;for(auto i=o.begin();i!=o.end();++i)if(!f.contains(i.key()))return false;return true;}
bool string(const QJsonObject&o,const char *field,QString*out){const auto v=o[QLatin1String(field)];if(!v.isString())return false;*out=v.toString();return true;}
bool digest(const QJsonObject&o,const char *field,QByteArray*out,bool optional=false){QString s;if(!string(o,field,&s))return false;*out=s.toLatin1();return optional&&s.isEmpty()||hash(*out);}
bool number(const QJsonObject&o,const char *field,quint64*out){QString s;if(!string(o,field,&s)||s.isEmpty()||s.size()>20)return false;bool ok=false;*out=s.toULongLong(&ok);return ok&&QString::number(*out)==s;}
bool binary(const QJsonObject&o,const char *field,QByteArray*out,qsizetype maximum,bool empty=false){QString s;if(!string(o,field,&s)||s.size()>4*((maximum+2)/3))return false;*out=QByteArray::fromBase64(s.toLatin1(),QByteArray::AbortOnBase64DecodingErrors);return (empty||!out->isEmpty())&&out->size()<=maximum&&QString::fromLatin1(out->toBase64())==s;}
bool time(const QJsonObject&o,const char *field,QDateTime*out){QString s;if(!string(o,field,&s)||s.size()!=24)return false;*out=QDateTime::fromString(s,Qt::ISODateWithMs);return out->isValid()&&out->timeSpec()==Qt::UTC&&utc(*out)==s;}
QJsonObject sourceJson(const PackageRecoveryIsolationSource &s){return {{"packageId",s.packageId},{"deploymentId",s.deploymentId},{"identityDomainId",s.identityDomainId},{"schemaVersion",int(s.schemaVersion)},
    {"encryptedSha256",hex(s.encryptedSha256)},{"manifestSha256",hex(s.manifestSha256)},{"validationReportSha256",hex(s.validationReportSha256)},{"stagingReportSha256",hex(s.stagingReportSha256)},{"catalogSha256",hex(s.catalogSha256)}};}
QJsonObject targetJson(const PackageRecoveryTargetEvidence &t){return {{"instanceId",t.binding.instanceId},{"deploymentId",t.binding.deploymentId},{"identityDomainId",t.binding.identityDomainId},{"schemaVersion",int(t.schemaVersion)},
    {"inventorySha256",hex(t.inventorySha256)},{"configurationSha256",hex(t.configurationSha256)},{"identitySha256",hex(t.identitySha256)},{"authzVectorSha256",hex(t.authzVectorSha256)}};}
QJsonObject generationJson(const PackageRecoveryGeneration &g){return {{"generationId",g.generationId},{"jobId",g.jobId},{"ownerActorId",g.ownerActorId},{"source",sourceJson(g.source)},{"target",targetJson(g.target)},
    {"targetKeyReference",g.targetKeyReference},{"targetKeyVersion",g.targetKeyVersion},{"planSha256",hex(g.planSha256)},{"sourceManifest",b64(g.sourceManifest)},{"blockers",QJsonArray::fromStringList(g.blockers)},
    {"expectedRecords",QString::number(g.expectedRecords)},{"expectedPayloadBytes",QString::number(g.expectedPayloadBytes)},{"state",packageRecoveryGenerationStateName(g.state)},{"rowVersion",QString::number(g.rowVersion)},
    {"writtenRecords",QString::number(g.writtenRecords)},{"writtenPayloadBytes",QString::number(g.writtenPayloadBytes)},{"writtenChunks",QString::number(g.writtenChunks)},{"storedCiphertextBytes",QString::number(g.storedCiphertextBytes)},
    {"encryptedChunksSha256",hex(g.encryptedChunksSha256)},{"rejectionCode",g.rejectionCode},{"createdAt",utc(g.createdAtUtc)},{"updatedAt",utc(g.updatedAtUtc)}};}
QJsonObject chunkJson(const PackageRecoveryEncryptedChunk &c){return {{"generationId",c.generationId},{"recordOrdinal",QString::number(c.recordOrdinal)},{"participantId",c.participantId},{"recordBytes",QString::number(c.recordBytes)},
    {"recordSha256",hex(c.recordSha256)},{"chunkIndex",QString::number(c.chunkIndex)},{"chunkCount",QString::number(c.chunkCount)},{"nonce",b64(c.nonce)},{"ciphertext",b64(c.ciphertext)},{"tag",b64(c.tag)}};}
QByteArray aad(const PackageRecoveryGeneration &g,const PackageRecoveryEncryptedChunk &c){return json({{"schemaVersion",1},{"purpose","powercommscada.recovery.packet.v1"},{"generationId",g.generationId},{"jobId",g.jobId},{"ownerActorId",g.ownerActorId},
    {"source",sourceJson(g.source)},{"target",targetJson(g.target)},{"targetKeyReference",g.targetKeyReference},{"targetKeyVersion",g.targetKeyVersion},{"planSha256",hex(g.planSha256)},
    {"sourceManifestSha256",hex(g.source.manifestSha256)},{"blockers",QJsonArray::fromStringList(g.blockers)},{"expectedRecords",QString::number(g.expectedRecords)},{"expectedPayloadBytes",QString::number(g.expectedPayloadBytes)},{"createdAt",utc(g.createdAtUtc)},
    {"packet",QJsonObject{{"generationId",c.generationId},{"recordOrdinal",QString::number(c.recordOrdinal)},{"participantId",c.participantId},{"recordBytes",QString::number(c.recordBytes)},
        {"recordSha256",hex(c.recordSha256)},{"chunkIndex",QString::number(c.chunkIndex)},{"chunkCount",QString::number(c.chunkCount)},{"plaintextBytes",QString::number(c.ciphertext.size())}}}});}
bool parseSource(const QJsonObject&o,PackageRecoveryIsolationSource*s){
    if(!fields(o,{"packageId","deploymentId","identityDomainId","schemaVersion","encryptedSha256","manifestSha256","validationReportSha256","stagingReportSha256","catalogSha256"})||!o["schemaVersion"].isDouble())return false;
    const auto v=o["schemaVersion"].toDouble();if(v!=30&&v!=31&&v!=32&&v!=33&&v!=34&&v!=35&&v!=36&&v!=37&&v!=38&&v!=39&&v!=40&&v!=41&&v!=42&&v!=43&&v!=44&&v!=45&&v!=46)return false;s->schemaVersion=quint32(v);
    return string(o,"packageId",&s->packageId)&&string(o,"deploymentId",&s->deploymentId)&&string(o,"identityDomainId",&s->identityDomainId)&&digest(o,"encryptedSha256",&s->encryptedSha256)&&digest(o,"manifestSha256",&s->manifestSha256)&&digest(o,"validationReportSha256",&s->validationReportSha256)&&digest(o,"stagingReportSha256",&s->stagingReportSha256)&&digest(o,"catalogSha256",&s->catalogSha256);
}
bool parseTarget(const QJsonObject&o,PackageRecoveryTargetEvidence*t){
    if(!fields(o,{"instanceId","deploymentId","identityDomainId","schemaVersion","inventorySha256","configurationSha256","identitySha256","authzVectorSha256"})||!o["schemaVersion"].isDouble())return false;
    const auto v=o["schemaVersion"].toDouble();if(v!=31&&v!=32&&v!=33&&v!=34&&v!=35&&v!=36&&v!=37&&v!=38&&v!=39&&v!=40&&v!=41&&v!=42&&v!=43&&v!=44&&v!=45&&v!=46)return false;t->schemaVersion=quint32(v);
    return string(o,"instanceId",&t->binding.instanceId)&&string(o,"deploymentId",&t->binding.deploymentId)&&string(o,"identityDomainId",&t->binding.identityDomainId)&&digest(o,"inventorySha256",&t->inventorySha256)&&digest(o,"configurationSha256",&t->configurationSha256)&&digest(o,"identitySha256",&t->identitySha256)&&digest(o,"authzVectorSha256",&t->authzVectorSha256);
}
bool duplicateKeys(QByteArrayView bytes){
    QVector<QSet<QString>> objects;
    for(qsizetype i=0;i<bytes.size();++i){const auto c=bytes[i];
        if(c=='{'){if(objects.size()>=16)return true;objects.emplaceBack();}
        else if(c=='}'){if(objects.isEmpty())return true;objects.removeLast();}
        else if(c=='"'){
            const auto begin=i;bool ended=false;
            while(++i<bytes.size()){if(bytes[i]=='\\'){++i;continue;}if(bytes[i]=='"'){ended=true;break;}}
            if(!ended)return true;auto next=i+1;while(next<bytes.size()&&(bytes[next]==' '||bytes[next]=='\n'||bytes[next]=='\r'||bytes[next]=='\t'))++next;
            if(next<bytes.size()&&bytes[next]==':'){
                if(objects.isEmpty())return true;QByteArray token("[");token.append(bytes.data()+begin,i-begin+1);token.append(']');
                const auto name=QJsonDocument::fromJson(token).array().first().toString();
                if(objects.last().contains(name))return true;objects.last().insert(name);
            }
        }
    }
    return !objects.isEmpty();
}
bool envelope(QByteArrayView bytes,QStringView type,QJsonObject *inner,qsizetype maximum){
    if(bytes.isEmpty()||bytes.size()>maximum)return false;QJsonParseError e;const auto d=QJsonDocument::fromJson(bytes.toByteArray(),&e);const auto o=d.object();
    const auto key=type.toString();if(e.error!=QJsonParseError::NoError||!d.isObject()||duplicateKeys(bytes)||!fields(o,{"schemaVersion","recordType",key})||o["schemaVersion"]!=QJsonValue(1)||o["recordType"]!=key||!o[key].isObject())return false;*inner=o[key].toObject();return true;
}
struct WipeBytes{QByteArray&bytes;~WipeBytes(){if(!bytes.isEmpty())OPENSSL_cleanse(bytes.data(),bytes.size());}};
} // namespace
QString packageRecoveryGenerationStateName(PackageRecoveryGenerationState s){switch(s){case PackageRecoveryGenerationState::Writing:return "writing";case PackageRecoveryGenerationState::Sealed:return "sealed";case PackageRecoveryGenerationState::Cancelled:return "cancelled";case PackageRecoveryGenerationState::Interrupted:return "interrupted";}return {};}
bool parsePackageRecoveryGenerationState(QStringView s,PackageRecoveryGenerationState*out){if(!out)return false;for(auto v:{PackageRecoveryGenerationState::Writing,PackageRecoveryGenerationState::Sealed,PackageRecoveryGenerationState::Cancelled,PackageRecoveryGenerationState::Interrupted})if(packageRecoveryGenerationStateName(v)==s){*out=v;return true;}return false;}
bool validatePackageRecoveryIsolationLimits(const PackageRecoveryIsolationLimits &l){return l.maximumGenerations>0&&l.maximumGenerations<=10000&&l.maximumGenerationPayloadBytes>0&&l.maximumGenerationPayloadBytes<=10ULL*1024*1024*1024&&l.maximumStoredCiphertextBytes>0&&l.maximumStoredCiphertextBytes<=20ULL*1024*1024*1024&&l.maximumChunks>0&&l.maximumChunks<=100000000;}
bool validatePackageRecoveryGeneration(const PackageRecoveryGeneration &g,QString*error){
    const auto &s=g.source;const auto &t=g.target;
    if(!id(g.generationId)||!id(g.jobId)||!id(g.ownerActorId)||!id(s.packageId,128)||!id(s.deploymentId,128)||!id(s.identityDomainId,128)||s.schemaVersion<30||s.schemaVersion>46
        ||!hash(s.encryptedSha256)||!hash(s.manifestSha256)||!hash(s.validationReportSha256)||!hash(s.stagingReportSha256)||!hash(s.catalogSha256)||!validatePackageRecoveryTargetBinding(t.binding)||t.schemaVersion<31||t.schemaVersion>46
        ||!hash(t.inventorySha256)||!hash(t.configurationSha256)||!hash(t.identitySha256)||!hash(t.authzVectorSha256)||!id(g.targetKeyReference,256)||!id(g.targetKeyVersion,128)||!hash(g.planSha256)
        ||g.sourceManifest.isEmpty()||quint64(g.sourceManifest.size())>RecoveryManifestMaximumBytes||g.blockers.size()>128||!g.blockers.contains("RECOVERY_SQL_COMMIT_UNIMPLEMENTED")||packageRecoveryGenerationStateName(g.state).isEmpty()
        ||!g.createdAtUtc.isValid()||!g.updatedAtUtc.isValid()||g.createdAtUtc.timeSpec()!=Qt::UTC||g.updatedAtUtc.timeSpec()!=Qt::UTC||g.updatedAtUtc<g.createdAtUtc)
        return fail(error,"RECOVERY_GENERATION_INVALID");
    QSet<QString> blockers;for(const auto &b:g.blockers){if(!code(b)||blockers.contains(b))return fail(error,"RECOVERY_GENERATION_BLOCKERS_INVALID");blockers.insert(b);}
    if(g.expectedRecords>100000000||g.expectedPayloadBytes>10ULL*1024*1024*1024||g.writtenRecords>g.expectedRecords||g.writtenPayloadBytes>g.expectedPayloadBytes||g.writtenChunks>100000000
        ||g.writtenChunks>RecoveryRecordMaximumChunks*g.expectedRecords||g.writtenRecords>g.writtenChunks||g.storedCiphertextBytes>20ULL*1024*1024*1024||g.storedCiphertextBytes!=g.writtenPayloadBytes+28*g.writtenChunks
        ||(!g.expectedRecords&&g.expectedPayloadBytes)||(g.expectedRecords&&!g.expectedPayloadBytes)||(!g.rowVersion&&(g.state!=PackageRecoveryGenerationState::Writing||g.writtenChunks||g.writtenRecords||g.writtenPayloadBytes)))
        return fail(error,"RECOVERY_GENERATION_PROGRESS_INVALID");
    if(g.state==PackageRecoveryGenerationState::Writing){if(!g.encryptedChunksSha256.isEmpty()||!g.rejectionCode.isEmpty())return fail(error,"RECOVERY_GENERATION_STATE_INVALID");}
    else {
        if(g.state==PackageRecoveryGenerationState::Sealed?(!hash(g.encryptedChunksSha256)||!g.rejectionCode.isEmpty()):!code(g.rejectionCode))return fail(error,"RECOVERY_GENERATION_STATE_INVALID");
        // Completed storage evidence survives cancellation/interruption; it
        // never turns a non-Sealed lifecycle into usable isolation authority.
        if(!g.encryptedChunksSha256.isEmpty()&&(g.writtenRecords!=g.expectedRecords||g.writtenPayloadBytes!=g.expectedPayloadBytes||!hash(g.encryptedChunksSha256)||(!g.expectedRecords&&g.encryptedChunksSha256!=sha(QByteArrayView{}))))return fail(error,"RECOVERY_GENERATION_SEAL_INVALID");
    }
    PackageLimits limits;limits.maximumManifestBytes=RecoveryManifestMaximumBytes;PackageManifest manifest;
    if(!PackageManifestCodec::decode(g.sourceManifest,limits,&manifest)||PackageManifestCodec::encode(manifest)!=g.sourceManifest||sha(g.sourceManifest)!=s.manifestSha256
        ||manifest.formatVersion!=2||manifest.scope!=PackageScope::Instance||manifest.packageType!=PackageCoverage::FullBackup||manifest.packageId!=s.packageId||manifest.sourceDeploymentId!=s.deploymentId||manifest.sourceIdentityDomainId!=s.identityDomainId||manifest.sourceSchemaVersion!=s.schemaVersion)
        return fail(error,"RECOVERY_GENERATION_SOURCE_MANIFEST_INVALID");
    PackageParticipantRegistry registry;for(const auto&d:productionPackageParticipantDescriptors())registry.add(d);
    if(!PackageManifestValidator::validate(manifest,registry,limits).isValid())return fail(error,"RECOVERY_GENERATION_SOURCE_MANIFEST_INVALID");
    quint64 count=0,bytes=0;for(const auto&e:manifest.entries){if(e.recordCount>100000000-count||e.uncompressedBytes<e.recordCount||e.uncompressedBytes-e.recordCount>10ULL*1024*1024*1024-bytes)return fail(error,"RECOVERY_GENERATION_SOURCE_COUNTS_INVALID");count+=e.recordCount;bytes+=e.uncompressedBytes-e.recordCount;}
    if(count!=g.expectedRecords||bytes!=g.expectedPayloadBytes)return fail(error,"RECOVERY_GENERATION_SOURCE_COUNTS_INVALID");return true;
}
bool validatePackageRecoveryEncryptedChunk(const PackageRecoveryEncryptedChunk &c,QString*error){
    if(!id(c.generationId)||!c.recordOrdinal||c.recordOrdinal>100000000||!id(c.participantId,128)||!c.recordBytes||c.recordBytes>RecoveryRecordMaximumBytes||!hash(c.recordSha256)||!c.chunkCount||c.chunkCount>RecoveryRecordMaximumChunks||!c.chunkIndex||c.chunkIndex>c.chunkCount
        ||c.chunkCount!=(c.recordBytes+RecoveryChunkMaximumBytes-1)/RecoveryChunkMaximumBytes||c.nonce.size()!=12||c.tag.size()!=16||c.ciphertext.isEmpty()||c.ciphertext.size()>RecoveryChunkMaximumBytes)
        return fail(error,"RECOVERY_CHUNK_INVALID");
    const auto expected=c.chunkIndex==c.chunkCount?c.recordBytes-quint64(c.chunkIndex-1)*RecoveryChunkMaximumBytes:RecoveryChunkMaximumBytes;
    if(quint64(c.ciphertext.size())!=expected)return fail(error,"RECOVERY_CHUNK_LENGTH_INVALID");return true;
}
persistence::DbResult<PackageRecoveryIsolationKey> UnavailablePackageRecoveryIsolationKeys::readCurrent(const PackageRecoveryTargetBinding&){return persistence::DbResult<PackageRecoveryIsolationKey>::failure({persistence::DbErrorCode::Unavailable,QStringLiteral("目标隔离密钥提供者未装配"),QStringLiteral("RECOVERY_ISOLATION_KEY_UNAVAILABLE"),false});}
PackageParticipantDescriptor PackageRecoveryGenerationPackageCodec::descriptor(){return {QStringLiteral("project.recoveryGenerations"),QStringLiteral("project"),SchemaVersion,{}, {PackageCoverage::FullBackup},32};}
QByteArray PackageRecoveryGenerationPackageCodec::encodeGeneration(const PackageRecoveryGeneration &g,QString*error){if(!g.rowVersion||!validatePackageRecoveryGeneration(g,error))return {};return json({{"schemaVersion",1},{"recordType","generation"},{"generation",generationJson(g)}});}
QByteArray PackageRecoveryGenerationPackageCodec::encodeChunk(const PackageRecoveryEncryptedChunk &c,QString*error){if(!validatePackageRecoveryEncryptedChunk(c,error))return {};return json({{"schemaVersion",1},{"recordType","chunk"},{"chunk",chunkJson(c)}});}
bool PackageRecoveryGenerationPackageCodec::decodeGeneration(QByteArrayView bytes,PackageRecoveryGenerationArchive*out,QString*error){
    const auto frozen=bytes.size()<=16*1024*1024?bytes.toByteArray():QByteArray{};if(out)*out={};QJsonObject o;
    if(!out||!envelope(frozen,u"generation",&o,16*1024*1024)||!fields(o,{"generationId","jobId","ownerActorId","source","target","targetKeyReference","targetKeyVersion","planSha256","sourceManifest","blockers","expectedRecords","expectedPayloadBytes","state","rowVersion","writtenRecords","writtenPayloadBytes","writtenChunks","storedCiphertextBytes","encryptedChunksSha256","rejectionCode","createdAt","updatedAt"})||!o["source"].isObject()||!o["target"].isObject()||!o["blockers"].isArray())return fail(error,"RECOVERY_GENERATION_ARCHIVE_INVALID");
    PackageRecoveryGeneration g;QString state;
    if(!string(o,"generationId",&g.generationId)||!string(o,"jobId",&g.jobId)||!string(o,"ownerActorId",&g.ownerActorId)||!parseSource(o["source"].toObject(),&g.source)||!parseTarget(o["target"].toObject(),&g.target)
        ||!string(o,"targetKeyReference",&g.targetKeyReference)||!string(o,"targetKeyVersion",&g.targetKeyVersion)||!digest(o,"planSha256",&g.planSha256)||!binary(o,"sourceManifest",&g.sourceManifest,RecoveryManifestMaximumBytes)
        ||!number(o,"expectedRecords",&g.expectedRecords)||!number(o,"expectedPayloadBytes",&g.expectedPayloadBytes)||!string(o,"state",&state)||!parsePackageRecoveryGenerationState(state,&g.state)||!number(o,"rowVersion",&g.rowVersion)||!g.rowVersion
        ||!number(o,"writtenRecords",&g.writtenRecords)||!number(o,"writtenPayloadBytes",&g.writtenPayloadBytes)||!number(o,"writtenChunks",&g.writtenChunks)||!number(o,"storedCiphertextBytes",&g.storedCiphertextBytes)
        ||!digest(o,"encryptedChunksSha256",&g.encryptedChunksSha256,true)||!string(o,"rejectionCode",&g.rejectionCode)||!time(o,"createdAt",&g.createdAtUtc)||!time(o,"updatedAt",&g.updatedAtUtc))return fail(error,"RECOVERY_GENERATION_ARCHIVE_INVALID");
    const auto b=o["blockers"].toArray();if(b.size()>128)return fail(error,"RECOVERY_GENERATION_ARCHIVE_INVALID");for(const auto&v:b){if(!v.isString())return fail(error,"RECOVERY_GENERATION_ARCHIVE_INVALID");g.blockers.append(v.toString());}
    if(!validatePackageRecoveryGeneration(g,error))return false;out->original=std::move(g);return true;
}
bool PackageRecoveryGenerationPackageCodec::decodeChunk(QByteArrayView bytes,PackageRecoveryEncryptedChunk*out,QString*error){
    const auto frozen=bytes.size()<=2*1024*1024?bytes.toByteArray():QByteArray{};if(out)*out={};QJsonObject o;
    if(!out||!envelope(frozen,u"chunk",&o,2*1024*1024)||!fields(o,{"generationId","recordOrdinal","participantId","recordBytes","recordSha256","chunkIndex","chunkCount","nonce","ciphertext","tag"}))return fail(error,"RECOVERY_CHUNK_ARCHIVE_INVALID");
    PackageRecoveryEncryptedChunk c;quint64 index=0,count=0;
    if(!string(o,"generationId",&c.generationId)||!number(o,"recordOrdinal",&c.recordOrdinal)||!string(o,"participantId",&c.participantId)||!number(o,"recordBytes",&c.recordBytes)||!digest(o,"recordSha256",&c.recordSha256)
        ||!number(o,"chunkIndex",&index)||!number(o,"chunkCount",&count)||index>RecoveryRecordMaximumChunks||count>RecoveryRecordMaximumChunks||!binary(o,"nonce",&c.nonce,12)||!binary(o,"ciphertext",&c.ciphertext,RecoveryChunkMaximumBytes)||!binary(o,"tag",&c.tag,16))return fail(error,"RECOVERY_CHUNK_ARCHIVE_INVALID");
    c.chunkIndex=quint32(index);c.chunkCount=quint32(count);if(!validatePackageRecoveryEncryptedChunk(c,error))return false;*out=std::move(c);return true;
}
bool PackageRecoveryGenerationPackageCodec::validateArchive(QByteArrayView b,QString*error){if(b.isEmpty()||b.size()>16*1024*1024)return fail(error,"RECOVERY_GENERATION_ARCHIVE_INVALID");const auto type=QJsonDocument::fromJson(b.toByteArray()).object()["recordType"].toString();if(type==u"generation"){PackageRecoveryGenerationArchive g;return decodeGeneration(b,&g,error);}if(type==u"chunk"){PackageRecoveryEncryptedChunk c;return decodeChunk(b,&c,error);}return fail(error,"RECOVERY_GENERATION_ARCHIVE_INVALID");}
bool PackageRecoveryChunkCipher::encrypt(const PackageRecoveryGeneration &generation,quint64 ordinal,QStringView participant,quint64 recordBytes,QByteArrayView recordSha,quint32 index,quint32 count,QByteArrayView plain,QByteArrayView key,PackageRecoveryEncryptedChunk*out,QString*error){
    const FrozenPackageKey frozenKey(key);const auto g=generation;const auto part=participant.size()<=128?participant.toString():QString{};const auto digest=recordSha.size()==64?recordSha.toByteArray():QByteArray{};
    auto input=plain.size()<=RecoveryChunkMaximumBytes?plain.toByteArray():QByteArray{};WipeBytes wipe{input};if(out)*out={};
    if(!out||!frozenKey.valid()||!validatePackageRecoveryGeneration(g,error))return fail(error,"RECOVERY_ENCRYPT_CONTEXT_INVALID");
    PackageRecoveryEncryptedChunk c{g.generationId,ordinal,part,recordBytes,digest,index,count,QByteArray(12,Qt::Uninitialized),QByteArray(input.size(),Qt::Uninitialized),QByteArray(16,Qt::Uninitialized)};
    if(!validatePackageRecoveryEncryptedChunk(c,error)||ordinal>g.expectedRecords)return fail(error,"RECOVERY_ENCRYPT_COORDINATES_INVALID");
    if(RAND_bytes(reinterpret_cast<unsigned char*>(c.nonce.data()),12)!=1)return fail(error,"RECOVERY_ENCRYPT_NONCE_FAILED");
    std::unique_ptr<EVP_CIPHER_CTX,decltype(&EVP_CIPHER_CTX_free)> ctx(EVP_CIPHER_CTX_new(),EVP_CIPHER_CTX_free);int length=0,tail=0;const auto binding=aad(g,c);const auto k=frozenKey.view();
    if(!ctx||EVP_EncryptInit_ex(ctx.get(),EVP_aes_256_gcm(),nullptr,reinterpret_cast<const unsigned char*>(k.data()),reinterpret_cast<const unsigned char*>(c.nonce.constData()))!=1
        ||EVP_EncryptUpdate(ctx.get(),nullptr,&length,reinterpret_cast<const unsigned char*>(binding.constData()),binding.size())!=1
        ||EVP_EncryptUpdate(ctx.get(),reinterpret_cast<unsigned char*>(c.ciphertext.data()),&length,reinterpret_cast<const unsigned char*>(input.constData()),input.size())!=1
        ||length!=input.size()||EVP_EncryptFinal_ex(ctx.get(),reinterpret_cast<unsigned char*>(c.ciphertext.data()+length),&tail)!=1||tail!=0||EVP_CIPHER_CTX_ctrl(ctx.get(),EVP_CTRL_GCM_GET_TAG,16,c.tag.data())!=1)return fail(error,"RECOVERY_ENCRYPT_FAILED");
    *out=std::move(c);return true;
}
bool PackageRecoveryChunkCipher::decrypt(const PackageRecoveryGeneration &generation,const PackageRecoveryEncryptedChunk &chunk,QByteArrayView key,QByteArray*out,QString*error){
    const FrozenPackageKey frozenKey(key);const auto g=generation;const auto c=chunk;if(out)*out={};
    if(!out||!frozenKey.valid()||!validatePackageRecoveryGeneration(g,error)||!validatePackageRecoveryEncryptedChunk(c,error)||c.generationId!=g.generationId||c.recordOrdinal>g.expectedRecords)return fail(error,"RECOVERY_DECRYPT_CONTEXT_INVALID");
    QByteArray plain(c.ciphertext.size()+EVP_MAX_BLOCK_LENGTH,Qt::Uninitialized);WipeBytes wipe{plain};const auto binding=aad(g,c);auto tag=c.tag;int length=0,tail=0;const auto k=frozenKey.view();
    std::unique_ptr<EVP_CIPHER_CTX,decltype(&EVP_CIPHER_CTX_free)> ctx(EVP_CIPHER_CTX_new(),EVP_CIPHER_CTX_free);
    if(!ctx||EVP_DecryptInit_ex(ctx.get(),EVP_aes_256_gcm(),nullptr,reinterpret_cast<const unsigned char*>(k.data()),reinterpret_cast<const unsigned char*>(c.nonce.constData()))!=1
        ||EVP_DecryptUpdate(ctx.get(),nullptr,&length,reinterpret_cast<const unsigned char*>(binding.constData()),binding.size())!=1
        ||EVP_DecryptUpdate(ctx.get(),reinterpret_cast<unsigned char*>(plain.data()),&length,reinterpret_cast<const unsigned char*>(c.ciphertext.constData()),c.ciphertext.size())!=1
        ||EVP_CIPHER_CTX_ctrl(ctx.get(),EVP_CTRL_GCM_SET_TAG,16,tag.data())!=1||EVP_DecryptFinal_ex(ctx.get(),reinterpret_cast<unsigned char*>(plain.data()+length),&tail)!=1||length+tail!=c.ciphertext.size())return fail(error,"RECOVERY_CHUNK_AUTHENTICATION_FAILED");
    *out=QByteArray(plain.constData(),length+tail);return true;
}
} // namespace powercommscada::project
