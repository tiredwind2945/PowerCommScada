#pragma once
#include "powercommscada/project/ProjectPackageCodec.h"
#include "powercommscada/project/RuntimeBundleArtifact.h"
namespace powercommscada::project {
struct RuntimeBundleBlockRecord {
    QString projectId,revisionId,nodeId;
    qsizetype index = -1;
    QByteArray bytes;
};
struct PublicationBundleBindingRecord {
    QString publicationId, projectId, revisionId, nodeId;
    QByteArray manifestSha256, planSha256;
};
class RuntimeBundlePackageCodec final {
public:
    static PackageParticipantDescriptor descriptor();
    static PackageParticipantDescriptor blockDescriptor();
    static PackageParticipantDescriptor bindingDescriptor();
    static QByteArray encode(const RuntimeBundleArtifact &);
    static bool decode(QByteArrayView, RuntimeBundleArtifact *);
    static QByteArray encodeBlock(const RuntimeBundleBlockRecord &);
    static bool decodeBlock(QByteArrayView, RuntimeBundleBlockRecord *);
    static QByteArray encodeBinding(const PublicationBundleBindingRecord &);
    static bool decodeBinding(QByteArrayView, std::optional<PublicationBundleBindingRecord> *, ProjectPackageImportMode);
};
}
