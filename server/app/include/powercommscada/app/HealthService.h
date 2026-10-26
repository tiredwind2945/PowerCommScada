#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <utility>
#include <vector>

namespace powercommscada::app {

/// 单个健康检查项的结果。
///
/// status 固定取 ok / degraded / failed，与
/// contracts/http/v1/health.schema.json 保持一致。
struct HealthCheckResult
{
    QString status = QStringLiteral("ok");
    QString detail;
};

/// 服务自身健康状态汇总。
///
/// 这是 REQ-DIAG-01"统一显示各组件健康、版本、点数、队列"的最小实现：
/// 只汇总已注册的检查项。它只反映本进程能自证的状态，不代替对 Forward、
/// 数据库、资源存储等外部组件的真实探活；接入这些组件后应各自注册检查项，
/// 并在未接入前如实呈现，而不是默认当作健康。
class HealthService
{
public:
    using CheckFunction = std::function<HealthCheckResult()>;

    HealthService(QString serviceName, QString serviceVersion);

    void addCheck(const QString &name, CheckFunction check);

    /// 汇总同份报告里已采样的阶段，不重复调用检查函数。
    /// 缺失阶段报告 failed；摘要不进行外部探活或跨流水位推断。
    void addSummary(const QString &name, QStringList stages);

    /// 生成 health 响应载荷。检查项抛出的异常不在本层捕获，
    /// 检查实现必须自行保证不抛出。
    QJsonObject buildReport() const;

private:
    QString m_serviceName;
    QString m_serviceVersion;
    QDateTime m_startedAt;
    std::vector<std::pair<QString, CheckFunction>> m_checks;
    std::vector<std::pair<QString, QStringList>> m_summaries;
};

}  // namespace powercommscada::app
