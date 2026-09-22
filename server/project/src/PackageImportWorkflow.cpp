#include "powercommscada/project/PackageImportWorkflow.h"

#include <QRegularExpression>

namespace powercommscada::project {

PackageImportWorkflow::PackageImportWorkflow(QString importJobId, QString packageId)
    : m_importJobId(std::move(importJobId))
    , m_packageId(std::move(packageId))
{
}

bool PackageImportWorkflow::acceptValidation(
    const PackageValidationReport &report,
    const QSet<QString> &confirmedOptionalParticipants, QString *error)
{
    if (m_state != PackageImportState::Uploaded)
        return fail(QStringLiteral("只有已上传任务可以登记校验结果"), error);
    if (!report.isValid()) {
        m_state = PackageImportState::Rejected;
        return fail(QStringLiteral("工程包预检失败，任务已拒绝"), error);
    }
    for (const QString &participant :
         report.optionalParticipantsRequiringConfirmation) {
        if (!confirmedOptionalParticipants.contains(participant)) {
            return fail(QStringLiteral("可选模块跳过尚未明确确认：%1").arg(participant),
                        error);
        }
    }
    m_state = PackageImportState::Validated;
    return true;
}

bool PackageImportWorkflow::markStaged(QByteArrayView stagedContentSha256,
                                       QString *error)
{
    if (m_state != PackageImportState::Validated)
        return fail(QStringLiteral("只有已通过预检的任务可以进入隔离暂存"), error);
    const QByteArray digest = stagedContentSha256.toByteArray();
    if (digest.size() != 64
        || !QRegularExpression(QStringLiteral("^[0-9a-f]{64}$"))
                .match(QString::fromLatin1(digest))
                .hasMatch()) {
        return fail(QStringLiteral("暂存内容摘要无效"), error);
    }
    m_stagedContentSha256 = digest;
    m_state = PackageImportState::Staged;
    return true;
}

bool PackageImportWorkflow::beginCommit(QString *error)
{
    if (m_state != PackageImportState::Staged)
        return fail(QStringLiteral("只有完整暂存的任务可以开始提交"), error);
    m_state = PackageImportState::Committing;
    return true;
}

bool PackageImportWorkflow::finishCommit(QString *error)
{
    if (m_state != PackageImportState::Committing)
        return fail(QStringLiteral("任务不在不可取消的提交阶段"), error);
    m_state = PackageImportState::DataImportedPendingActivation;
    return true;
}

bool PackageImportWorkflow::cancel(QString *error)
{
    if (m_state == PackageImportState::Committing
        || m_state == PackageImportState::DataImportedPendingActivation) {
        return fail(QStringLiteral("提交开始后不能把已登记数据伪装成已撤销"), error);
    }
    if (m_state == PackageImportState::Rejected
        || m_state == PackageImportState::Cancelled) {
        return fail(QStringLiteral("任务已经结束"), error);
    }
    m_state = PackageImportState::Cancelled;
    return true;
}

bool PackageImportWorkflow::fail(QString message, QString *error)
{
    if (error)
        *error = std::move(message);
    return false;
}

}  // namespace powercommscada::project
