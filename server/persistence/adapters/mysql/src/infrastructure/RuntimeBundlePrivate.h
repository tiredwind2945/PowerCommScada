#pragma once
#include "powercommscada/project/RuntimeBundleArtifact.h"
#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include "powercommscada/persistence/DbContracts.h"
#include <QSqlQuery>
#include <QCryptographicHash>
namespace powercommscada::persistence::mysql {
// Call within a repeatable-read transaction. The data block queries stay bounded
// and every byte is validated before the artifact is admitted for dispatch.
inline DbResult<std::optional<project::RuntimeBundleArtifact>> readRuntimeBundle(
    QSqlDatabase &database, QStringView revision, QStringView node)
{
    using Result = DbResult<std::optional<project::RuntimeBundleArtifact>>;
    using namespace PowerComm::ForwardWire;
    const auto invalid=[](QString code){return Result::failure(DbError{DbErrorCode::InvalidData,QStringLiteral("分块发布工件无效"),std::move(code),false});};
    QSqlQuery q(database);
    q.prepare(QStringLiteral("SELECT project_id,source_row_version,row_version,CASE WHEN OCTET_LENGTH(plan_bytes)<=33554432 THEN plan_bytes END,plan_sha256,CASE WHEN OCTET_LENGTH(manifest_bytes)<=1048576 THEN manifest_bytes END,manifest_sha256 FROM project_runtime_bundles WHERE revision_id=? AND node_id=?"));
    q.addBindValue(revision.toString());q.addBindValue(node.toString());
    if(!q.exec())return Result::failure(DbError{DbErrorCode::Unavailable,QStringLiteral("无法读取分块工件"),QStringLiteral("PUBLICATION_BUNDLE_READ"),true});
    if(!q.next())return Result::success(std::nullopt);
    const auto planBytes=q.value(3).toByteArray(),manifestBytes=q.value(5).toByteArray();
    const auto plan=decodeRuntimePartitionPlan(planBytes);const auto manifest=decodeRuntimeBundleManifest(manifestBytes);
    // decodeRuntimePartitionPlan accepts only the canonical encoding, so its
    // digest is the digest of these exact already-read bytes.
    if(!plan||!manifest||QCryptographicHash::hash(planBytes,QCryptographicHash::Sha256).toHex()!=q.value(4).toByteArray()
        ||QCryptographicHash::hash(manifestBytes,QCryptographicHash::Sha256).toHex()!=q.value(6).toByteArray()
        ||manifest->projectId!=q.value(0).toString()||manifest->sourceRowVersion!=q.value(1).toULongLong()
        ||manifest->revisionId!=revision||manifest->nodeId!=node||!q.value(2).toULongLong())return invalid(QStringLiteral("PUBLICATION_BUNDLE_HEADER_INVALID"));
    project::RuntimeBundleArtifact result;result.plan=*plan;result.bundle.manifest=*manifest;result.rowVersion=q.value(2).toULongLong();q.finish();
    for(qsizetype i=0;i<manifest->blocks.size();++i){
        QSqlQuery block(database);block.prepare(QStringLiteral("SELECT CASE WHEN OCTET_LENGTH(block_bytes)<=716800 THEN block_bytes END,block_sha256 FROM project_runtime_bundle_blocks WHERE revision_id=? AND node_id=? AND block_index=?"));
        block.addBindValue(revision.toString());block.addBindValue(node.toString());block.addBindValue(i);
        if(!block.exec())return Result::failure(DbError{DbErrorCode::Unavailable,QStringLiteral("无法读取工件数据块"),QStringLiteral("PUBLICATION_BUNDLE_BLOCK_READ"),true});
        if(!block.next()||block.value(1).toByteArray()!=manifest->blocks[i].sha256)return invalid(QStringLiteral("PUBLICATION_BUNDLE_BLOCK_MISSING"));
        result.bundle.blocks.append(block.value(0).toByteArray());
    }
    QSqlQuery count(database);count.prepare(QStringLiteral("SELECT COUNT(*) FROM project_runtime_bundle_blocks WHERE revision_id=? AND node_id=?"));
    count.addBindValue(revision.toString());count.addBindValue(node.toString());
    if(!count.exec()||!count.next()||count.value(0).toLongLong()!=manifest->blocks.size())return invalid(QStringLiteral("PUBLICATION_BUNDLE_BLOCK_COUNT"));count.finish();
    integration::forward_::FrameworkAppRuntimeModelBuilder builder;
    const auto validated=builder.validatedBundlePlan(result.bundle);
    if(!validated||encodeRuntimePartitionPlan(*validated)!=planBytes)return invalid(QStringLiteral("PUBLICATION_BUNDLE_CONTENT_INVALID"));
    return Result::success(std::move(result));
}

}
