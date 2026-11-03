#include "PackageSnapshotPrivate.h"
#include "powercommscada/project/RuntimeBundlePackageCodec.h"

namespace powercommscada::persistence::mysql::package_snapshot {
void captureRuntimeBundles(Context &c) {
    using namespace PowerComm::ForwardWire;
    QString revision=QStringLiteral(""),node=QStringLiteral("");
    for(;;) {
        bool found=false;project::RuntimeBundleArtifact a;
        c.scanPrepared(QStringLiteral("SELECT revision_id,node_id,project_id,source_row_version,row_version,plan_bytes,plan_sha256,manifest_bytes,manifest_sha256 FROM project_runtime_bundles WHERE (revision_id,node_id)>(?,?) ORDER BY revision_id,node_id LIMIT 1"),{revision,node},[&](QSqlQuery &q){
            found=true;revision=q.value(0).toString();node=q.value(1).toString();
            const auto plan=decodeRuntimePartitionPlan(q.value(5).toByteArray());
            const auto manifest=decodeRuntimeBundleManifest(q.value(7).toByteArray());
            require(plan&&manifest,QStringLiteral("PACKAGE_BUNDLE_HEADER_INVALID"));
            a.plan=*plan;a.bundle.manifest=*manifest;a.rowVersion=number(q.value(4));
            require(manifest->projectId==q.value(2).toString()&&manifest->revisionId==revision&&manifest->nodeId==node
                &&manifest->sourceRowVersion==number(q.value(3))&&runtimePartitionPlanDigest(*plan)==q.value(6).toByteArray()
                &&digest(q.value(7).toByteArray())==q.value(8).toByteArray(),QStringLiteral("PACKAGE_BUNDLE_IDENTITY_INVALID"));
        });
        if(!found)break;
        c.write(project::RuntimeBundlePackageCodec::descriptor().participantId,project::RuntimeBundlePackageCodec::encode(a),a.plan.projectId,true);
        const auto &m=a.bundle.manifest;
        qsizetype count=0;
        c.scanPrepared(QStringLiteral("SELECT COUNT(*) FROM project_runtime_bundle_blocks WHERE revision_id=? AND node_id=?"),{revision,node},[&](QSqlQuery &q){count=number(q.value(0));});
        require(count==m.blocks.size(),QStringLiteral("PACKAGE_BUNDLE_BLOCK_COUNT"));
        for(qsizetype i=0;i<count;++i) {
            bool present=false;
            c.scanPrepared(QStringLiteral("SELECT block_bytes,block_sha256 FROM project_runtime_bundle_blocks WHERE revision_id=? AND node_id=? AND block_index=?"),{revision,node,i},[&](QSqlQuery &q){
                present=true;const auto bytes=q.value(0).toByteArray();const auto &b=m.blocks[i];
                require(bytes.size()==b.byteCount&&digest(bytes)==b.sha256&&q.value(1).toByteArray()==b.sha256,QStringLiteral("PACKAGE_BUNDLE_BLOCK_CORRUPT"));
                c.write(project::RuntimeBundlePackageCodec::blockDescriptor().participantId,
                    project::RuntimeBundlePackageCodec::encodeBlock({m.projectId,revision,node,i,bytes}),m.projectId,true);
            });
            require(present,QStringLiteral("PACKAGE_BUNDLE_BLOCK_MISSING"));
        }
    }
}
}
