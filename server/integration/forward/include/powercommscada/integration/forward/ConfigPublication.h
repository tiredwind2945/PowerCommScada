#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QSet>
#include <QString>

namespace powercommscada::integration::forward_ {

struct ForwardConfigContext
{
    QString projectId;
    QString nodeId;
    QString instanceId;
    quint64 sessionEpoch = 0;
    QString publicationId;
    QString configRevision;
    QByteArray modelSha256;
};

struct PrepareForwardConfig
{
    ForwardConfigContext context;
    QString expectedActualRevision;
    QString initiatedBy;
    QSet<QString> requiredCapabilities;
    QByteArray projectModelJson;
};

enum class ForwardConfigPhase { Prepared, Applied, Rejected, Failed, ActualUnknown };

struct ForwardConfigResult
{
    ForwardConfigContext context;
    ForwardConfigPhase phase = ForwardConfigPhase::Rejected;
    QString actualRevision;
    QString errorCode;
};

/// 仅处理线格式。调用方仍须核对认证会话、发布任务及项目归属；
/// 回执是节点报告，不能仅凭解码成功更新 SCADA 的发布版本。
class ForwardConfigCodec final
{
public:
    static constexpr qsizetype MaximumModelBytes = 256 * 1024 * 1024;
    static constexpr qsizetype MaximumPrepareBytes = 384 * 1024 * 1024;
    static constexpr qsizetype MaximumSmallMessageBytes = 4096;

    static bool encodePrepare(const PrepareForwardConfig &request,
                              QByteArray *payload, QString *error = nullptr);
    static bool encodeActivate(const ForwardConfigContext &context,
                               QByteArray *payload, QString *error = nullptr);
    static bool decodeResult(QByteArrayView payload, ForwardConfigResult *result,
                             QString *error = nullptr);
};

} // namespace powercommscada::integration::forward_
