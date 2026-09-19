#include "powercommscada/app/HealthService.h"

#include <QJsonArray>

#include <utility>

namespace powercommscada::app {
namespace {

const QLatin1String kStatusOk("ok");
const QLatin1String kStatusDegraded("degraded");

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

QJsonObject HealthService::buildReport() const
{
    QJsonArray checks;
    QString overallStatus = kStatusOk;

    for (const auto &entry : m_checks) {
        const QString &name = entry.first;
        const CheckFunction &check = entry.second;

        const HealthCheckResult result =
            check ? check()
                  : HealthCheckResult{QString::fromLatin1(kStatusDegraded),
                                      QStringLiteral("检查项未注册实现")};

        if (result.status != kStatusOk && overallStatus == kStatusOk)
            overallStatus = result.status;

        QJsonObject item{
            {QStringLiteral("name"), name},
            {QStringLiteral("status"), result.status},
        };
        if (!result.detail.isEmpty())
            item.insert(QStringLiteral("detail"), result.detail);

        checks.append(item);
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
