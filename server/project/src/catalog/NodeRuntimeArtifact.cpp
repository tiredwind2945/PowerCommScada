#include "powercommscada/project/NodeRuntimeArtifact.h"
#include "powercommscada/project/ProjectRevision.h"

#include <QRegularExpression>
#include <QJsonObject>

namespace powercommscada::project {

bool NodeRuntimeArtifact::operator==(const NodeRuntimeArtifact &other) const
{
    return projectId == other.projectId && revisionId == other.revisionId
        && nodeId == other.nodeId && sourceRowVersion == other.sourceRowVersion
        && modelJson == other.modelJson && modelSha256 == other.modelSha256
        && rowVersion == other.rowVersion && createdAtUtc == other.createdAtUtc
        && updatedAtUtc == other.updatedAtUtc;
}

bool NodeRuntimeArtifact::currentFor(quint64 revisionRowVersion) const
{
    return sourceRowVersion == revisionRowVersion
        && validateNodeRuntimeArtifact(*this);
}

bool validateNodeRuntimeArtifact(const NodeRuntimeArtifact &artifact,
                                 QString *error, QJsonObject *validatedModel)
{
    if (validatedModel) *validatedModel = {};
    static const QRegularExpression idPattern(
        QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    if (!idPattern.match(artifact.projectId).hasMatch()
        || !idPattern.match(artifact.revisionId).hasMatch()
        || !idPattern.match(artifact.nodeId).hasMatch()
        || artifact.nodeId == QStringLiteral("unassigned")
        || artifact.sourceRowVersion == 0 || artifact.rowVersion == 0
        || !artifact.createdAtUtc.isValid()
        || !artifact.updatedAtUtc.isValid()
        || artifact.createdAtUtc.timeSpec() != Qt::UTC
        || artifact.updatedAtUtc.timeSpec() != Qt::UTC
        || artifact.updatedAtUtc < artifact.createdAtUtc
        || !validateForwardRuntimeModelArtifact(
            artifact.modelJson, artifact.modelSha256, validatedModel)) {
        if (error) *error = QStringLiteral("节点模型工件身份、版本、时间或摘要无效");
        return false;
    }
    return true;
}

} // namespace powercommscada::project
