#pragma once

#include "powercommscada/integration/forward/ForwardSessionGuard.h"

#include <QByteArrayView>

namespace powercommscada::integration::forward_ {

struct ResumeFrom
{
    PointStreamIdentity identity;
    quint64 sessionEpoch = 0;
    quint64 nextSequence = 0;
};

/// 保留的点值流必须在 [retainedFrom, headNextSequence) 内逐序号连续。
/// 由真正拥有发送缓冲的节点从受保护状态生成，不可采用估算水位。
struct RetainedPointWindow
{
    PointStreamIdentity identity;
    quint64 retainedFrom = 0;
    quint64 headNextSequence = 0;
    bool contiguous = false;
};

enum class PointResumeOutcome
{
    Replay,
    DataGap,
    Unauthorized,
    InvalidWindow,
};

enum class PointDataGapReason
{
    ContextChanged,
    RetentionExpired,
    FutureCursor,
    RetentionNotContiguous,
};

struct PointResumeDecision
{
    PointResumeOutcome outcome = PointResumeOutcome::Unauthorized;
    ResumeFrom request;
    quint64 replayThroughExclusive = 0;
    PointDataGapReason gapReason = PointDataGapReason::ContextChanged;
};

class ResumeFromCodec
{
public:
    static constexpr qsizetype MaximumPayloadBytes = 2048;

    static bool decode(QByteArrayView payload, ResumeFrom *request,
                       QString *error = nullptr);
};

/// 仅作会话、上下文及保留水位的纯判定；不提供真实缓冲、补发任务或切换原子性。
class PointResumeDecider
{
public:
    static PointResumeDecision decide(const ResumeFrom &request,
                                      const ForwardWelcome &welcome,
                                      const RetainedPointWindow &window);
};

class PointResumeResultCodec
{
public:
    static constexpr qsizetype MaximumPayloadBytes = 2048;

    /// Unauthorized / InvalidWindow 不产生 Forward 数据消息。
    static bool encode(const PointResumeDecision &decision,
                       QByteArray *payload, QString *error = nullptr);
};

}  // namespace powercommscada::integration::forward_
