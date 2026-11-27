#pragma once

#include "powercommscada/integration/forward/RuntimeModelBuilder.h"
#include "powercommscada/project/IProjectRevisionRepository.h"

namespace powercommscada::project {

struct NodeDraftRuntimeModel
{
    QString projectId;
    QString revisionId;
    QString nodeId;
    quint64 sourceRowVersion = 0;
    QByteArray modelJson;
    QByteArray modelSha256;
};

// Generates and stores a draft artifact only. It never changes the active
// revision or sends a publication message to a Forward node.
void applyMmsEngineeringSource(integration::forward_::RuntimeModelSource &source,
                               const QJsonObject &setup,const QJsonObject &storedOrigins);
class DraftRuntimeModelService final
{
public:
    DraftRuntimeModelService(
        IProjectRevisionRepository &revisions,
        const integration::forward_::FrameworkAppRuntimeModelBuilder &builder)
        : m_revisions(revisions), m_builder(builder) {}

    persistence::DbResult<ProjectRevision> generate(
        QStringView revisionId, quint64 expectedRevisionRowVersion);
    // Internal read-only preparation for a specific node. The current
    // revision-wide artifact column cannot store multiple node models.
    persistence::DbResult<NodeDraftRuntimeModel> buildForNode(
        QStringView revisionId, quint64 expectedRevisionRowVersion,
        QStringView nodeId);
    persistence::DbResult<PowerComm::ForwardWire::RuntimeBundle> buildRealtimeBundleForNode(
        QStringView revisionId, quint64 expectedRevisionRowVersion, QStringView nodeId,
        const PowerComm::ForwardWire::RuntimePartitionPlan *previous = nullptr,
        qsizetype pointsPerPartition = PowerComm::ForwardWire::RuntimePartitionLimits::ExtendedPointsPerPartition,
        PowerComm::ForwardWire::RuntimePartitionPlan *validatedPlan = nullptr);

private:
    IProjectRevisionRepository &m_revisions;
    const integration::forward_::FrameworkAppRuntimeModelBuilder &m_builder;
};

} // namespace powercommscada::project
