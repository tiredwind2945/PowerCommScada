#include "powercommscada/app/HealthService.h"

#include <QJsonArray>
#include <QHash>

#include <utility>

namespace powercommscada::app {
namespace {

const QLatin1String kStatusOk("ok");
const QLatin1String kStatusDegraded("degraded");

QString worseStatus(const QString &current, const QString &candidate)
{
    if (current == QLatin1String("failed") || candidate == QLatin1String("failed"))
        return QStringLiteral("failed");
    return current != kStatusOk || candidate != kStatusOk
        ? QString::fromLatin1(kStatusDegraded) : QString::fromLatin1(kStatusOk);
}

QJsonObject reportItem(const QString &name, const HealthCheckResult &result)
{
    QJsonObject item{{QStringLiteral("name"), name},
                     {QStringLiteral("status"), result.status}};
    if (!result.detail.isEmpty())
        item.insert(QStringLiteral("detail"), result.detail);
    return item;
}

}  // namespace

HealthService::HealthService(QString serviceName, QString serviceVersion)
    : m_serviceName(std::move(serviceName))
    , m_serviceVersion(std::move(serviceVersion))
    , m_startedAt(QDateTime::currentDateTimeUtc())
{
}

void HealthService::addCheck(const QString &name, CheckFunction check)
{
    m_checks.emplace_back(name, std::move(check));
}

void HealthService::addSummary(const QString &name, QStringList stages)
{
    m_summaries.emplace_back(name, std::move(stages));
}

QJsonObject HealthService::buildReport() const
{
    QJsonArray checks;
    QHash<QString, HealthCheckResult> sampled;
    QString overallStatus = kStatusOk;

    for (const auto &entry : m_checks) {
        const QString &name = entry.first;
        const CheckFunction &check = entry.second;

        const HealthCheckResult result =
            check ? check()
                  : HealthCheckResult{QString::fromLatin1(kStatusDegraded),
                                      QStringLiteral("检查项未注册实现")};

        overallStatus = worseStatus(overallStatus, result.status);
        sampled.insert(name, result);
        checks.append(reportItem(name, result));
    }

    for (const auto &[name, stages] : m_summaries) {
        HealthCheckResult summary;
        QStringList attention;
        QStringList details;
        for (const auto &stage : stages) {
            const auto found = sampled.constFind(stage);
            const auto result = found != sampled.cend() ? found.value()
                : HealthCheckResult{QStringLiteral("failed"), QStringLiteral("阶段未注册")};
            summary.status = worseStatus(summary.status, result.status);
            if (result.status != kStatusOk) attention.append(stage);
            details.append(QStringLiteral("%1=%2{%3}")
                               .arg(stage, result.status, result.detail));
        }
        if (stages.isEmpty()) {
            summary.status = kStatusDegraded;
            details.append(QStringLiteral("未注册链路阶段"));
        }
        summary.detail = QStringLiteral("attentionStages=%1; %2")
            .arg(attention.isEmpty() ? QStringLiteral("none") : attention.join(QLatin1Char(',')),
                 details.join(QStringLiteral(" | ")));
        overallStatus = worseStatus(overallStatus, summary.status);
        checks.append(reportItem(name, summary));
    }

    const qint64 uptimeSeconds = m_startedAt.secsTo(QDateTime::currentDateTimeUtc());

    return QJsonObject{
        {QStringLiteral("status"), overallStatus},
        {QStringLiteral("service"), m_serviceName},
        {QStringLiteral("version"), m_serviceVersion},
        {QStringLiteral("startedAt"), m_startedAt.toString(Qt::ISODateWithMs)},
        {QStringLiteral("uptimeSeconds"), static_cast<double>(qMax<qint64>(0, uptimeSeconds))},
        {QStringLiteral("checks"), checks},
    };
}

}  // namespace powercommscada::app
