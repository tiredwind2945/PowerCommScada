#include "powercommscada/project/PackageRecoveryIsolation.h"
#include "powercommscada/project/PackageRecoverySourceCatalog.h"
#include "powercommscada/project/ProductionPackageParticipants.h"
#include "powercommscada/project/ProductionPackagePayloadValidator.h"
#include "powercommscada/project/ProjectPackageCodec.h"
#include <QBuffer>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

using namespace powercommscada;
using namespace project;
namespace {
const QByteArray Key(32,'k');
const auto Now=QDateTime::fromString("2026-10-13T04:00:00.000Z",Qt::ISODateWithMs);
QByteArray hash(QByteArrayView b){return QCryptographicHash::hash(b,QCryptographicHash::Sha256).toHex();}
QByteArray payload(){return ProjectPackageCodec::encode({"project-a","Sensitive ordinary configuration",ProjectStatus::PendingActivation,{},7,Now,Now});}
PackageParticipantRegistry registry(quint32 schema=32){PackageParticipantRegistry r;for(const auto&d:productionPackageParticipantDescriptors())if(d.introducedSourceSchemaVersion<=schema)r.add(d);return r;}
PackageManifest manifest(const QVector<PackageEntry>&entries,quint32 schema=31){
    PackageManifest m;m.packageId="source-package";m.formatVersion=2;m.scope=PackageScope::Instance;m.packageType=PackageCoverage::FullBackup;m.producerVersion="test";m.sourceDeploymentId="source-deployment";m.sourceIdentityDomainId="source-domain";m.sourceSchemaVersion=schema;m.exportBoundaryUtc=Now;m.security={true,"AES-256-GCM","source.package.key.v1"};
    m.projects={{"project-a",{},7,{},hash(payload()+'\n')}};const auto empty=hash(QByteArrayView{});m.identitySnapshot={0,0,0,empty,empty};m.entries=entries;
    for(const auto&d:registry(schema).descriptors())m.modules.append({d.participantId,productionPackageParticipantSchemaVersion(d,m.sourceSchemaVersion),true});
    for(const auto&e:entries)m.watermarks.append({e.participantId,{},{},{},0,e.recordCount,e.sha256});return m;
}
PackageRecoveryGeneration generationForRecord(quint64 recordBytes,const QByteArray &framedHash){
    QVector<PackageEntry> entries;for(const auto&d:registry(31).descriptors()){const bool actual=d.participantId==u"project.metadata";entries.append({QStringLiteral("records/")+d.participantId+QStringLiteral(".ndjson"),d.participantId,actual?quint64(1):quint64(0),actual?recordBytes+1:quint64(0),actual?framedHash:hash(QByteArrayView{})});}
    PackageRecoveryGeneration g;g.generationId="generation-a";g.jobId="job-a";g.ownerActorId="human-a";g.sourceManifest=PackageManifestCodec::encode(manifest(entries));const auto h=QByteArray(64,'a');
    g.source={"source-package","source-deployment","source-domain",31,h,hash(g.sourceManifest),h,h,h};g.target={{"target-instance","target-deployment","target-domain"},32,h,h,h,h};g.targetKeyReference="target.storage.key.v1";g.targetKeyVersion="key-version-1";g.planSha256=h;
    g.blockers={"RECOVERY_SQL_COMMIT_UNIMPLEMENTED","TARGET_IDENTITY_REVIEW_UNRESOLVED"};g.expectedRecords=1;g.expectedPayloadBytes=recordBytes;g.state=PackageRecoveryGenerationState::Writing;g.rowVersion=1;g.createdAtUtc=g.updatedAtUtc=Now;return g;
}
PackageRecoveryGeneration generation(QByteArray bytes=payload()){return generationForRecord(bytes.size(),hash(bytes+'\n'));}
PackageRecoveryGeneration sealed(PackageRecoveryGeneration g,const PackageRecoveryEncryptedChunk&c){g.state=PackageRecoveryGenerationState::Sealed;g.rowVersion=2;g.writtenRecords=1;g.writtenPayloadBytes=c.recordBytes;g.writtenChunks=c.chunkCount;g.storedCiphertextBytes=c.recordBytes+28*c.chunkCount;g.encryptedChunksSha256=hash(PackageRecoveryGenerationPackageCodec::encodeChunk(c)+'\n');return g;}
PackageCaptureControl allowed(){PackageCaptureControl c;c.authorize=[](QString*){return true;};return c;}
QByteArray capture(const QString&path,quint32 schema,const PackageRecoveryGeneration*g=nullptr,const PackageRecoveryEncryptedChunk*c=nullptr,bool declare=true){
    auto r=registry(schema);auto w=EncryptedPackageCaptureWriter::open(path,Key,r);if(!w||!w->append(u"project.metadata",payload()))return {};
    if(g&&(!w->append(u"project.recoveryGenerations",PackageRecoveryGenerationPackageCodec::encodeGeneration(*g))||!w->append(u"project.recoveryGenerations",PackageRecoveryGenerationPackageCodec::encodeChunk(*c))))return {};
    auto m=manifest(w->entries(),schema);if(g&&declare)m.externalSecretRefs={g->targetKeyReference};if(!w->finish(m))return {};QFile f(path);if(!f.open(QIODevice::ReadOnly))return {};return f.readAll();
}
}
class TestPackageRecoveryIsolationCrypto final:public QObject{
    Q_OBJECT
private slots:
    void completeCanonicalArchivesContainOnlyCipherAndBoundedMetadata();
    void strictFieldsVersionsNumbersBase64AndManifestBoundaries();
    void originalPayloadRoundTripAndFreshPacketNonce();
    void everyImmutableBindingAndChunkTamperFailsClosed();
    void lifecycleEvidenceDoesNotChangeAadOrGrantExecution();
    void packetAndGenerationQuotasAreExplicit();
    void keyAndPacketViewsCanAliasClearedOutputs();
    void authenticatedSource32AndOld31VisitOriginalRecordsWithoutEffects();
};
void TestPackageRecoveryIsolationCrypto::completeCanonicalArchivesContainOnlyCipherAndBoundedMetadata(){
    const auto p=payload();auto g=generation(p);QString error;QVERIFY2(validatePackageRecoveryGeneration(g,&error),qPrintable(error));PackageRecoveryEncryptedChunk c;
    QVERIFY2(PackageRecoveryChunkCipher::encrypt(g,1,u"project.metadata",p.size(),hash(p),1,1,p,Key,&c,&error),qPrintable(error));QVERIFY(validatePackageRecoveryEncryptedChunk(c));g=sealed(g,c);
    const auto header=PackageRecoveryGenerationPackageCodec::encodeGeneration(g,&error);const auto packet=PackageRecoveryGenerationPackageCodec::encodeChunk(c,&error);QVERIFY(!header.isEmpty());QVERIFY(!packet.isEmpty());QVERIFY(!packet.contains("Sensitive ordinary configuration"));QVERIFY(!packet.contains(p));
    PackageRecoveryGenerationArchive archive;PackageRecoveryEncryptedChunk decoded;QVERIFY2(PackageRecoveryGenerationPackageCodec::decodeGeneration(header,&archive,&error),qPrintable(error));QVERIFY(PackageRecoveryGenerationPackageCodec::decodeChunk(packet,&decoded));
    QCOMPARE(PackageRecoveryGenerationPackageCodec::encodeGeneration(archive.original),header);QCOMPARE(PackageRecoveryGenerationPackageCodec::encodeChunk(decoded),packet);QVERIFY(validateProductionPackagePayload(u"project.recoveryGenerations",packet));
    const auto descriptor=PackageRecoveryGenerationPackageCodec::descriptor();QCOMPARE(descriptor.introducedSourceSchemaVersion,quint32(32));QCOMPARE(descriptor.coverage.size(),qsizetype(1));QVERIFY(descriptor.coverage.contains(PackageCoverage::FullBackup));
    UnavailablePackageRecoveryIsolationKeys keys;const auto unavailable=keys.readCurrent(g.target.binding);QVERIFY(!unavailable);QCOMPARE(unavailable.error().diagnosticCode,QStringLiteral("RECOVERY_ISOLATION_KEY_UNAVAILABLE"));
}
void TestPackageRecoveryIsolationCrypto::strictFieldsVersionsNumbersBase64AndManifestBoundaries(){
    auto g=generation();auto bytes=PackageRecoveryGenerationPackageCodec::encodeGeneration(g);QVERIFY(!bytes.isEmpty());PackageRecoveryGenerationArchive out;QString error;
    auto duplicate=bytes;duplicate.insert(1,QByteArray("\"schemaVersion\":2,"));QVERIFY(QJsonDocument::fromJson(duplicate).isObject());QVERIFY(!PackageRecoveryGenerationPackageCodec::decodeGeneration(duplicate,&out));
    auto o=QJsonDocument::fromJson(bytes).object();o["unknown"]=true;QVERIFY(!PackageRecoveryGenerationPackageCodec::decodeGeneration(QJsonDocument(o).toJson(),&out));
    o=QJsonDocument::fromJson(bytes).object();o["schemaVersion"]=2;QVERIFY(!PackageRecoveryGenerationPackageCodec::decodeGeneration(QJsonDocument(o).toJson(),&out));
    for(const auto &v:{QJsonValue("01"),QJsonValue(1),QJsonValue("18446744073709551616")}){o=QJsonDocument::fromJson(bytes).object();auto inner=o["generation"].toObject();inner["expectedRecords"]=v;o["generation"]=inner;QVERIFY(!PackageRecoveryGenerationPackageCodec::decodeGeneration(QJsonDocument(o).toJson(),&out));}
    o=QJsonDocument::fromJson(bytes).object();auto inner=o["generation"].toObject();inner["sourceManifest"]="%%%";o["generation"]=inner;QVERIFY(!PackageRecoveryGenerationPackageCodec::decodeGeneration(QJsonDocument(o).toJson(),&out));
    g.sourceManifest+=' ';QVERIFY(!validatePackageRecoveryGeneration(g));g=generation();g.source.manifestSha256[0]='f';QVERIFY(!validatePackageRecoveryGeneration(g));g=generation();g.expectedPayloadBytes++;QVERIFY(!validatePackageRecoveryGeneration(g));
    g=generation();g.rowVersion=0;QVERIFY(validatePackageRecoveryGeneration(g));QVERIFY(PackageRecoveryGenerationPackageCodec::encodeGeneration(g).isEmpty());
}
void TestPackageRecoveryIsolationCrypto::originalPayloadRoundTripAndFreshPacketNonce(){
    const auto p=payload();const auto g=generation(p);PackageRecoveryEncryptedChunk a,b;QVERIFY(PackageRecoveryChunkCipher::encrypt(g,1,u"project.metadata",p.size(),hash(p),1,1,p,Key,&a));QVERIFY(PackageRecoveryChunkCipher::encrypt(g,1,u"project.metadata",p.size(),hash(p),1,1,p,Key,&b));
    QVERIFY(a.nonce!=b.nonce);QVERIFY(a.ciphertext!=b.ciphertext);QCOMPARE(a.nonce.size(),qsizetype(12));QCOMPARE(a.tag.size(),qsizetype(16));QByteArray restored;QVERIFY(PackageRecoveryChunkCipher::decrypt(g,a,Key,&restored));QCOMPARE(restored,p);QVERIFY(validateProductionPackagePayload(u"project.metadata",restored));
}
void TestPackageRecoveryIsolationCrypto::everyImmutableBindingAndChunkTamperFailsClosed(){
    const auto p=payload();const auto g=generation(p);PackageRecoveryEncryptedChunk c;QVERIFY(PackageRecoveryChunkCipher::encrypt(g,1,u"project.metadata",p.size(),hash(p),1,1,p,Key,&c));QByteArray out="stale";QString error;
    auto changed=g;changed.ownerActorId="other-human";QVERIFY(!PackageRecoveryChunkCipher::decrypt(changed,c,Key,&out));QVERIFY(out.isEmpty());changed=g;changed.jobId="other-job";QVERIFY(!PackageRecoveryChunkCipher::decrypt(changed,c,Key,&out));
    changed=g;changed.generationId="other-generation";QVERIFY(!PackageRecoveryChunkCipher::decrypt(changed,c,Key,&out));changed=g;changed.target.binding.instanceId="other-instance";QVERIFY(!PackageRecoveryChunkCipher::decrypt(changed,c,Key,&out));changed=g;changed.target.binding.deploymentId="other-deployment";QVERIFY(!PackageRecoveryChunkCipher::decrypt(changed,c,Key,&out));
    changed=g;changed.target.binding.identityDomainId="other-domain";QVERIFY(!PackageRecoveryChunkCipher::decrypt(changed,c,Key,&out));changed=g;changed.targetKeyVersion="other-version";QVERIFY(!PackageRecoveryChunkCipher::decrypt(changed,c,Key,&out));changed=g;changed.targetKeyReference="other.key";QVERIFY(!PackageRecoveryChunkCipher::decrypt(changed,c,Key,&out));changed=g;changed.target.inventorySha256=QByteArray(64,'b');QVERIFY(!PackageRecoveryChunkCipher::decrypt(changed,c,Key,&out));changed=g;changed.planSha256=QByteArray(64,'b');QVERIFY(!PackageRecoveryChunkCipher::decrypt(changed,c,Key,&out));changed=g;changed.createdAtUtc=changed.createdAtUtc.addMSecs(-1);QVERIFY(!PackageRecoveryChunkCipher::decrypt(changed,c,Key,&out));
    for(int field=0;field!=6;++field){auto packet=c;if(field==0)packet.nonce[0]^=1;if(field==1)packet.tag[0]^=1;if(field==2)packet.ciphertext[0]^=1;if(field==3)packet.participantId="identity.accounts";if(field==4)packet.recordSha256=QByteArray(64,'b');if(field==5)packet.recordOrdinal=2;out="stale";QVERIFY(!PackageRecoveryChunkCipher::decrypt(g,packet,Key,&out,&error));QVERIFY(out.isEmpty());}
    QVERIFY(!PackageRecoveryChunkCipher::decrypt(g,c,QByteArray(32,'w'),&out));QVERIFY(out.isEmpty());
}
void TestPackageRecoveryIsolationCrypto::lifecycleEvidenceDoesNotChangeAadOrGrantExecution(){
    const auto p=payload();const auto g=generation(p);PackageRecoveryEncryptedChunk c;QVERIFY(PackageRecoveryChunkCipher::encrypt(g,1,u"project.metadata",p.size(),hash(p),1,1,p,Key,&c));auto done=sealed(g,c);QVERIFY(validatePackageRecoveryGeneration(done));QByteArray out;
    done.updatedAtUtc=done.updatedAtUtc.addSecs(1);QVERIFY(PackageRecoveryChunkCipher::decrypt(done,c,Key,&out));QCOMPARE(out,p);
    done.state=PackageRecoveryGenerationState::Cancelled;done.rejectionCode="USER_CANCELLED";done.rowVersion++;QVERIFY(validatePackageRecoveryGeneration(done));QVERIFY(!PackageRecoveryGenerationPackageCodec::encodeGeneration(done).isEmpty());QVERIFY(PackageRecoveryChunkCipher::decrypt(done,c,Key,&out));
    done.writtenRecords=0;QVERIFY(!validatePackageRecoveryGeneration(done));auto partial=g;partial.state=PackageRecoveryGenerationState::Interrupted;partial.rejectionCode="WORKER_RESTARTED";QVERIFY(validatePackageRecoveryGeneration(partial));
}
void TestPackageRecoveryIsolationCrypto::packetAndGenerationQuotasAreExplicit(){
    const QByteArray p(RecoveryChunkMaximumBytes+1,'x');const auto g=generation(p);QString error;QVERIFY2(validatePackageRecoveryGeneration(g,&error),qPrintable(error));PackageRecoveryEncryptedChunk a,b;QByteArray out;
    QVERIFY(PackageRecoveryChunkCipher::encrypt(g,1,u"project.metadata",p.size(),hash(p),1,2,QByteArrayView(p).first(RecoveryChunkMaximumBytes),Key,&a));QVERIFY(PackageRecoveryChunkCipher::encrypt(g,1,u"project.metadata",p.size(),hash(p),2,2,QByteArrayView(p).last(1),Key,&b));
    QVERIFY(PackageRecoveryChunkCipher::decrypt(g,a,Key,&out));QCOMPARE(out,p.first(RecoveryChunkMaximumBytes));QVERIFY(PackageRecoveryChunkCipher::decrypt(g,b,Key,&out));QCOMPARE(out,p.last(1));
    auto broken=b;broken.chunkIndex=1;QVERIFY(!validatePackageRecoveryEncryptedChunk(broken));broken=b;broken.recordBytes=RecoveryRecordMaximumBytes+1;QVERIFY(!validatePackageRecoveryEncryptedChunk(broken));
    // Exercise all 192 MiB through real AEAD while retaining only one 1 MiB
    // plaintext packet. This also covers the former 16 -> 17 packet boundary.
    QCOMPARE(RecoveryRecordMaximumBytes,quint64(PackageCaptureLimits{}.maximumRecordBytes));
    const QByteArray piece(RecoveryChunkMaximumBytes,'m');QCryptographicHash original(QCryptographicHash::Sha256);
    for(quint32 index=0;index<RecoveryRecordMaximumChunks;++index)original.addData(piece);
    const auto recordHash=original.result().toHex();original.addData(QByteArrayView("\n",1));
    const auto large=generationForRecord(RecoveryRecordMaximumBytes,original.result().toHex());
    QCryptographicHash restored(QCryptographicHash::Sha256);quint64 restoredBytes=0;
    for(quint32 index=1;index<=RecoveryRecordMaximumChunks;++index){
        PackageRecoveryEncryptedChunk packet;QVERIFY(PackageRecoveryChunkCipher::encrypt(large,1,u"project.metadata",RecoveryRecordMaximumBytes,recordHash,index,RecoveryRecordMaximumChunks,piece,Key,&packet));
        const auto encoded=PackageRecoveryGenerationPackageCodec::encodeChunk(packet);PackageRecoveryEncryptedChunk decoded;
        QVERIFY(!encoded.isEmpty());QVERIFY(PackageRecoveryGenerationPackageCodec::decodeChunk(encoded,&decoded));
        QByteArray part;QVERIFY(PackageRecoveryChunkCipher::decrypt(large,decoded,Key,&part));QCOMPARE(part,piece);restored.addData(part);restoredBytes+=part.size();
        if(index==RecoveryRecordMaximumChunks){auto changed=decoded;changed.chunkIndex--;QVERIFY(!PackageRecoveryChunkCipher::decrypt(large,changed,Key,&part));QVERIFY(part.isEmpty());}
    }
    QCOMPARE(restored.result().toHex(),recordHash);QCOMPARE(restoredBytes,RecoveryRecordMaximumBytes);
    PackageRecoveryEncryptedChunk excess;QVERIFY(!PackageRecoveryChunkCipher::encrypt(large,1,u"project.metadata",RecoveryRecordMaximumBytes+1,recordHash,RecoveryRecordMaximumChunks+1,RecoveryRecordMaximumChunks+1,QByteArrayView("x",1),Key,&excess));
    auto complete=large;complete.writtenRecords=1;complete.writtenPayloadBytes=RecoveryRecordMaximumBytes;complete.writtenChunks=RecoveryRecordMaximumChunks;complete.storedCiphertextBytes=RecoveryRecordMaximumBytes+28ULL*RecoveryRecordMaximumChunks;
    QVERIFY(validatePackageRecoveryGeneration(complete));++complete.writtenChunks;complete.storedCiphertextBytes+=28;QVERIFY(!validatePackageRecoveryGeneration(complete));
    PackageRecoveryIsolationLimits l;QVERIFY(validatePackageRecoveryIsolationLimits(l));l.maximumChunks=0;QVERIFY(!validatePackageRecoveryIsolationLimits(l));l={};l.maximumStoredCiphertextBytes=20ULL*1024*1024*1024+1;QVERIFY(!validatePackageRecoveryIsolationLimits(l));
    auto progress=g;progress.writtenChunks=1;progress.writtenPayloadBytes=100;progress.storedCiphertextBytes=128;QVERIFY(validatePackageRecoveryGeneration(progress));progress.storedCiphertextBytes++;QVERIFY(!validatePackageRecoveryGeneration(progress));
}
void TestPackageRecoveryIsolationCrypto::keyAndPacketViewsCanAliasClearedOutputs(){
    const auto g=generation(Key);PackageRecoveryEncryptedChunk c;c.ciphertext=Key;c.ciphertext.detach();
    QVERIFY(PackageRecoveryChunkCipher::encrypt(g,1,u"project.metadata",Key.size(),hash(Key),1,1,QByteArrayView(c.ciphertext),QByteArrayView(c.ciphertext),&c));
    QByteArray out=Key;out.detach();QVERIFY(PackageRecoveryChunkCipher::decrypt(g,c,QByteArrayView(out),&out));QCOMPARE(out,Key);
    QVERIFY(PackageRecoveryChunkCipher::decrypt(g,c,Key,&c.ciphertext));QCOMPARE(c.ciphertext,Key);
}
void TestPackageRecoveryIsolationCrypto::authenticatedSource32AndOld31VisitOriginalRecordsWithoutEffects(){
    QTemporaryDir dir;QVERIFY(dir.isValid());const auto p=payload();auto g=generation(p);PackageRecoveryEncryptedChunk c;QVERIFY(PackageRecoveryChunkCipher::encrypt(g,1,u"project.metadata",p.size(),hash(p),1,1,p,Key,&c));g=sealed(g,c);
    auto bytes=capture(dir.filePath("source32"),32,&g,&c);QVERIFY(!bytes.isEmpty());QString error;auto store=PackageImportStaging::open(dir.filePath("owned"),registry(36),{},&error);QVERIFY2(store,qPrintable(error));QBuffer source(&bytes);source.open(QIODevice::ReadOnly);OwnedPackageArtifactRef ref;QVERIFY2(store->upload(u"human-a",source,allowed(),&ref,&error),qPrintable(error));
    int records=0;QVERIFY2(store->visitRecoveryRecords(ref,Key,allowed(),[&](QStringView id,QByteArrayView raw,QString*){++records;if(id==u"project.metadata")return raw==QByteArrayView(p);return validateProductionPackagePayload(id,raw);},&error),qPrintable(error));QCOMPARE(records,3);
    PackageRecoverySourceAnalysis analysis;QVERIFY2(store->analyseRecoverySource(ref,Key,allowed(),{},&analysis,&error),qPrintable(error));QCOMPARE(analysis.catalog.participants.size(),qsizetype(33));QVERIFY(analysis.catalog.externalSecretRefs.contains(g.targetKeyReference));QVERIFY(analysis.catalog.unresolvedChecks.contains("OPAQUE_ISOLATION_ARCHIVE_KEY_AND_TYPED_REVIEW_REQUIRED"));QCOMPARE(analysis.catalog.identities.size(),qsizetype(0));
    records=0;QVERIFY(!store->visitRecoveryRecords(ref,QByteArray(32,'w'),allowed(),[&](QStringView,QByteArrayView,QString*){++records;return true;},&error));QCOMPARE(records,0);
    for(quint32 version:{quint32(30),quint32(31),quint32(33),quint32(34),quint32(35),quint32(36)}){
        const auto original=capture(dir.filePath(QStringLiteral("source%1").arg(version)),version);QVERIFY(!original.isEmpty());QBuffer source;source.setData(original);source.open(QIODevice::ReadOnly);OwnedPackageArtifactRef ref;
        QVERIFY2(store->upload(u"human-a",source,allowed(),&ref,&error),qPrintable(error));records=0;
        QVERIFY2(store->visitRecoveryRecords(ref,Key,allowed(),[&](QStringView,QByteArrayView,QString*){++records;return true;},&error),qPrintable(QStringLiteral("source%1: %2").arg(version).arg(error)));QCOMPARE(records,1);
        if(version>=33){PackageRecoverySourceAnalysis complete;QVERIFY2(store->analyseRecoverySource(ref,Key,allowed(),{},&complete,&error),qPrintable(error));QCOMPARE(complete.catalog.sourceSchemaVersion,version);QCOMPARE(complete.catalog.participants.size(),qsizetype(version>=36?36:35));}
    }
    const auto missing=capture(dir.filePath("missing-key-ref"),32,&g,&c,false);QVERIFY(!missing.isEmpty());QBuffer missingSource;missingSource.setData(missing);missingSource.open(QIODevice::ReadOnly);OwnedPackageArtifactRef missingRef;QVERIFY2(store->upload(u"human-a",missingSource,allowed(),&missingRef,&error),qPrintable(error));
    QVERIFY(!store->analyseRecoverySource(missingRef,Key,allowed(),{},&analysis,&error));QCOMPARE(error,QStringLiteral("STAGING_SECRET_REFERENCE_UNDECLARED"));QVERIFY(analysis.catalog.entities.isEmpty());
}
QTEST_MAIN(TestPackageRecoveryIsolationCrypto)
#include "test_package_recovery_isolation_crypto.moc"
