#include "PackageSnapshotPrivate.h"
#include "PackageIsolationPersistencePrivate.h"
#include "powercommscada/project/PackageRecoveryIsolation.h"
#include <optional>

namespace powercommscada::persistence::mysql::package_snapshot {
void captureRecoveryIsolation(Context &c) {
    struct Progress {
        struct Entry {quint64 records=0,bytes=0,observedRecords=0,observedBytes=0;};
        quint64 originalRecords=0,expectedRecords=0,expectedBytes=0,records=0,bytes=0,chunks=0,cipherBytes=0;
        QMap<QString,Entry> entries;
        QByteArray finalDigest;
        QCryptographicHash hash{QCryptographicHash::Sha256};
        std::optional<project::PackageRecoveryEncryptedChunk> last;
    };
    std::map<QString,std::unique_ptr<Progress>> progress;
    quint64 entryMetadata=0;
    const auto participant=project::PackageRecoveryGenerationPackageCodec::descriptor().participantId;
    c.scan(QStringLiteral("SELECT recovery_generations_g.")+QString(package_isolation::generationColumns()).replace(QStringLiteral(","),QStringLiteral(",recovery_generations_g."))+QStringLiteral(",package_jobs_j.actor_id,package_jobs_j.artifact_sha256,package_jobs_j.source_identity_domain_id,package_jobs_j.manifest_sha256,package_jobs_j.validation_report_sha256,package_jobs_j.staging_report_sha256,package_jobs_j.job_state FROM recovery_generations recovery_generations_g LEFT JOIN package_jobs package_jobs_j ON package_jobs_j.job_id=recovery_generations_g.job_id ORDER BY recovery_generations_g.generation_id"),[&](QSqlQuery&q){
        project::PackageRecoveryGeneration generation;
        require(package_isolation::generationRow(q,&generation),QStringLiteral("PACKAGE_SNAPSHOT_GENERATION_INVALID"));
        require(generation.ownerActorId==q.value(14).toString()&&generation.source.encryptedSha256==q.value(15).toByteArray()
            &&generation.source.identityDomainId==q.value(16).toString()&&generation.source.manifestSha256==q.value(17).toByteArray()
            &&generation.source.validationReportSha256==q.value(18).toByteArray()&&generation.source.stagingReportSha256==q.value(19).toByteArray(),QStringLiteral("PACKAGE_SNAPSHOT_GENERATION_JOB_EVIDENCE_MISMATCH"));
        const auto jobState=q.value(20).toString();
        require((generation.state==project::PackageRecoveryGenerationState::Writing&&jobState==QStringLiteral("isolating"))
            ||(generation.state==project::PackageRecoveryGenerationState::Sealed&&jobState==QStringLiteral("isolated"))
            ||(generation.state==project::PackageRecoveryGenerationState::Cancelled&&jobState==QStringLiteral("cancelled"))
            ||(generation.state==project::PackageRecoveryGenerationState::Interrupted&&jobState==QStringLiteral("interrupted")),QStringLiteral("PACKAGE_SNAPSHOT_GENERATION_JOB_STATE_MISMATCH"));
        if(progress.size()>=10000)fail(QStringLiteral("PACKAGE_SNAPSHOT_GENERATION_LIMIT"),DbErrorCode::CapacityExceeded);
        auto p=std::make_unique<Progress>();p->originalRecords=generation.expectedRecords;
        project::PackageManifest manifest;project::PackageLimits manifestLimits;manifestLimits.maximumManifestBytes=project::RecoveryManifestMaximumBytes;
        require(project::PackageManifestCodec::decode(generation.sourceManifest,manifestLimits,&manifest),QStringLiteral("PACKAGE_SNAPSHOT_GENERATION_MANIFEST_INVALID"));
        for(const auto&e:manifest.entries){
            if(++entryMetadata>100000)fail(QStringLiteral("PACKAGE_SNAPSHOT_GENERATION_METADATA_LIMIT"),DbErrorCode::CapacityExceeded);
            require(e.uncompressedBytes>=e.recordCount&&!p->entries.contains(e.participantId),QStringLiteral("PACKAGE_SNAPSHOT_GENERATION_MANIFEST_INVALID"));
            p->entries.insert(e.participantId,{e.recordCount,e.uncompressedBytes-e.recordCount,0,0});
        }
        p->expectedRecords=generation.writtenRecords;p->expectedBytes=generation.writtenPayloadBytes;
        p->chunks=generation.writtenChunks;p->cipherBytes=generation.storedCiphertextBytes;p->finalDigest=generation.encryptedChunksSha256;
        require(progress.emplace(generation.generationId,std::move(p)).second,QStringLiteral("PACKAGE_SNAPSHOT_GENERATION_DUPLICATE"));
        if(!c.result.externalSecretRefs.contains(generation.targetKeyReference))c.result.externalSecretRefs.append(generation.targetKeyReference);
        c.write(participant,project::PackageRecoveryGenerationPackageCodec::encodeGeneration(generation));
        ++c.observedTableRows[QStringLiteral("recovery_generations")];
    });
    c.scan(QStringLiteral("SELECT ")+package_isolation::chunkColumns()+QStringLiteral(" FROM recovery_chunks ORDER BY generation_id,record_ordinal,chunk_index"),[&](QSqlQuery&q){
        project::PackageRecoveryEncryptedChunk chunk;require(package_isolation::chunkRow(q,&chunk),QStringLiteral("PACKAGE_SNAPSHOT_RECOVERY_CHUNK_INVALID"));
        const auto it=progress.find(chunk.generationId);require(it!=progress.end(),QStringLiteral("PACKAGE_SNAPSHOT_RECOVERY_CHUNK_ORPHAN"));auto&p=*it->second;
        require(chunk.recordOrdinal<=p.originalRecords&&p.entries.contains(chunk.participantId),QStringLiteral("PACKAGE_SNAPSHOT_RECOVERY_SOURCE_RECORD_UNDECLARED"));
        auto&entry=p.entries[chunk.participantId];
        if(chunk.chunkIndex==1)require(entry.observedRecords<entry.records&&chunk.recordBytes<=entry.bytes-entry.observedBytes,QStringLiteral("PACKAGE_SNAPSHOT_RECOVERY_SOURCE_ENTRY_LIMIT"));
        require(quint64(chunk.ciphertext.size())<=entry.bytes-entry.observedBytes,QStringLiteral("PACKAGE_SNAPSHOT_RECOVERY_SOURCE_ENTRY_LIMIT"));
        entry.observedBytes+=quint64(chunk.ciphertext.size());if(chunk.chunkIndex==chunk.chunkCount)++entry.observedRecords;
        const auto count=quint32((chunk.recordBytes+project::RecoveryChunkMaximumBytes-1)/project::RecoveryChunkMaximumBytes);
        const auto bytes=std::min<quint64>(project::RecoveryChunkMaximumBytes,chunk.recordBytes-quint64(chunk.chunkIndex-1)*project::RecoveryChunkMaximumBytes);
        require(chunk.chunkCount==count&&quint64(chunk.ciphertext.size())==bytes,QStringLiteral("PACKAGE_SNAPSHOT_RECOVERY_CHUNK_LENGTH"));
        if(!p.last)require(chunk.recordOrdinal==1&&chunk.chunkIndex==1,QStringLiteral("PACKAGE_SNAPSHOT_RECOVERY_CHUNK_ORDER"));
        else if(p.last->chunkIndex==p.last->chunkCount)require(chunk.recordOrdinal==p.last->recordOrdinal+1&&chunk.chunkIndex==1,QStringLiteral("PACKAGE_SNAPSHOT_RECOVERY_CHUNK_ORDER"));
        else require(chunk.recordOrdinal==p.last->recordOrdinal&&chunk.chunkIndex==p.last->chunkIndex+1&&chunk.participantId==p.last->participantId&&chunk.recordBytes==p.last->recordBytes&&chunk.recordSha256==p.last->recordSha256&&chunk.chunkCount==p.last->chunkCount,QStringLiteral("PACKAGE_SNAPSHOT_RECOVERY_CHUNK_ORDER"));
        const auto encoded=project::PackageRecoveryGenerationPackageCodec::encodeChunk(chunk);p.hash.addData(encoded);p.hash.addData(QByteArrayView("\n",1));
        ++p.records; // packet count is tracked separately from complete records below.
        p.bytes+=quint64(chunk.ciphertext.size());
        // Keep only packet metadata; the encrypted payload is written directly to
        // the sink and must not multiply memory by the number of generations.
        chunk.ciphertext.clear();chunk.nonce.clear();chunk.tag.clear();p.last=std::move(chunk);
        c.write(participant,encoded);++c.observedTableRows[QStringLiteral("recovery_chunks")];
    });
    for(auto&[id,value]:progress){
        quint64 completed=value->last ? value->last->recordOrdinal-(value->last->chunkIndex==value->last->chunkCount?0:1):0;
        require(value->records==value->chunks&&completed==value->expectedRecords&&value->bytes==value->expectedBytes&&value->cipherBytes==value->bytes+28*value->records,QStringLiteral("PACKAGE_SNAPSHOT_RECOVERY_PROGRESS_MISMATCH"));
        if(!value->finalDigest.isEmpty()){
            require(value->hash.result().toHex()==value->finalDigest,QStringLiteral("PACKAGE_SNAPSHOT_RECOVERY_FINAL_DIGEST_MISMATCH"));
            for(const auto&e:value->entries)require(e.records==e.observedRecords&&e.bytes==e.observedBytes,QStringLiteral("PACKAGE_SNAPSHOT_RECOVERY_SOURCE_ENTRY_MISMATCH"));
        }
    }
}
}
