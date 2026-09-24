#pragma once

#include <QByteArrayView>
#include <QSet>
#include <QString>
#include <QStringView>

#include <optional>

namespace powercommscada::integration::forward_ {

enum class ForwardMode { Independent, Managed };

/// 只代表线格式中的声明。machineIdentityId 与 mode 不能自行证明身份或接管。
struct ForwardHello
{
    QString nodeId;
    QString instanceId;
    QString machineIdentityId;
    ForwardMode mode = ForwardMode::Independent;
    QString appliedConfigRevision;
    QSet<QString> capabilities;
    int maxBatchBytes = 0;
    QSet<QString> supportedValueKinds;
    QSet<QString> sourceProtocols;
};

class ForwardHelloCodec
{
public:
    static constexpr qsizetype MaximumPayloadBytes = 16 * 1024;
    static constexpr int MaximumBatchBytes = 1024 * 1024;

    static bool decode(QByteArrayView payload, ForwardHello *hello,
                       QString *error = nullptr);
};

/// 由可信登记仓储提供；绝不从 ForwardHello 推导工程范围。
struct RegisteredForwardNode
{
    QString nodeId;
    QString machineIdentityId;
    bool enabled = false;
    bool managed = false;
    QSet<QString> projectIds;
};

enum class ForwardHelloAdmissionOutcome
{
    EligibleForSession,
    InvalidHello,
    Unauthenticated,
    RegistrationRequired,
    DisabledOrUnmanaged,
    IdentityMismatch,
    CapabilityMismatch,
};

struct ForwardHelloAdmissionResult
{
    ForwardHelloAdmissionOutcome outcome = ForwardHelloAdmissionOutcome::Unauthenticated;
    QSet<QString> authorizedProjectIds;
    int negotiatedMaxBatchBytes = 0;
};

/// 前置纯判定：只确认该节点有资格进入后续纳管会话。项目配置、
/// 快照、数据流和控制仍需各自验证，不能凭此结果直接应用数据。
class ForwardHelloAdmission
{
public:
    static ForwardHelloAdmissionResult evaluate(
        const ForwardHello &hello, QStringView authenticatedMachineIdentityId,
        const std::optional<RegisteredForwardNode> &registration,
        const QSet<QString> &requiredCapabilities,
        const QSet<QString> &requiredValueKinds,
        const QSet<QString> &requiredSourceProtocols);
};

}  // namespace powercommscada::integration::forward_
