#include "powercommscada/app/HealthService.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QTest>

using powercommscada::app::HealthCheckResult;
using powercommscada::app::HealthService;

namespace {

/// contracts/http/v1/health.schema.json 中声明的必填字段。
const QStringList kRequiredFields = {
    QStringLiteral("status"),
    QStringLiteral("service"),
    QStringLiteral("version"),
    QStringLiteral("startedAt"),
    QStringLiteral("uptimeSeconds"),
    QStringLiteral("checks"),
};

}  // namespace

/// 健康报告是对外契约，字段集合的变化必须先改 contracts 再改实现。
class TestHealthService : public QObject
{
    Q_OBJECT

private slots:
    void reportContainsAllContractFields();
    void reportIsOkWhenNoCheckIsRegistered();
    void failingCheckDegradesOverallStatus();
    void degradedCheckIsReportedWithDetail();
    void missingCheckImplementationIsNotTreatedAsHealthy();
    void startedAtIsIsoUtcTimestamp();
    void uptimeIsNotNegative();
};

void TestHealthService::reportContainsAllContractFields()
{
    const HealthService service(QStringLiteral("powercommscada-server"), QStringLiteral("0.1.0"));
    const QJsonObject report = service.buildReport();

    for (const QString &field : kRequiredFields)
        QVERIFY2(report.contains(field), qPrintable(QStringLiteral("缺少字段：") + field));

    QCOMPARE(report.value(QStringLiteral("service")).toString(),
             QStringLiteral("powercommscada-server"));
    QCOMPARE(report.value(QStringLiteral("version")).toString(), QStringLiteral("0.1.0"));
    QVERIFY(report.value(QStringLiteral("checks")).isArray());
}

void TestHealthService::reportIsOkWhenNoCheckIsRegistered()
{
    const HealthService service(QStringLiteral("svc"), QStringLiteral("1"));
    const QJsonObject report = service.buildReport();

    QCOMPARE(report.value(QStringLiteral("status")).toString(), QStringLiteral("ok"));
    QVERIFY(report.value(QStringLiteral("checks")).toArray().isEmpty());
}

void TestHealthService::failingCheckDegradesOverallStatus()
{
    HealthService service(QStringLiteral("svc"), QStringLiteral("1"));
    service.addCheck(QStringLiteral("database"),
                     []() { return HealthCheckResult{}; });
    service.addCheck(QStringLiteral("transport"), []() {
        return HealthCheckResult{QStringLiteral("failed"), QStringLiteral("未监听")};
    });

    const QJsonObject report = service.buildReport();

    QCOMPARE(report.value(QStringLiteral("status")).toString(), QStringLiteral("failed"));
    QCOMPARE(report.value(QStringLiteral("checks")).toArray().size(), 2);
}

void TestHealthService::degradedCheckIsReportedWithDetail()
{
    HealthService service(QStringLiteral("svc"), QStringLiteral("1"));
    service.addCheck(QStringLiteral("forward"), []() {
        return HealthCheckResult{QStringLiteral("degraded"), QStringLiteral("尚未接入")};
    });

    const QJsonObject report = service.buildReport();
    const QJsonArray checks = report.value(QStringLiteral("checks")).toArray();

    QCOMPARE(checks.size(), 1);
    const QJsonObject item = checks.at(0).toObject();
    QCOMPARE(item.value(QStringLiteral("name")).toString(), QStringLiteral("forward"));
    QCOMPARE(item.value(QStringLiteral("status")).toString(), QStringLiteral("degraded"));
    QCOMPARE(item.value(QStringLiteral("detail")).toString(), QStringLiteral("尚未接入"));
}

void TestHealthService::missingCheckImplementationIsNotTreatedAsHealthy()
{
    HealthService service(QStringLiteral("svc"), QStringLiteral("1"));
    service.addCheck(QStringLiteral("placeholder"), HealthService::CheckFunction{});

    const QJsonObject report = service.buildReport();

    // 未实现不得默认当作健康，否则会掩盖"能力尚未接入"的真实状态。
    QCOMPARE(report.value(QStringLiteral("status")).toString(), QStringLiteral("degraded"));
    QCOMPARE(report.value(QStringLiteral("checks"))
                 .toArray()
                 .at(0)
                 .toObject()
                 .value(QStringLiteral("status"))
                 .toString(),
             QStringLiteral("degraded"));
}

void TestHealthService::startedAtIsIsoUtcTimestamp()
{
    const HealthService service(QStringLiteral("svc"), QStringLiteral("1"));
    const QJsonObject report = service.buildReport();

    // 不带时区的时间在跨机器诊断时会产生歧义，因此必须显式以 UTC 呈现。
    QVERIFY(report.value(QStringLiteral("startedAt")).toString().endsWith(QLatin1Char('Z')));
}

void TestHealthService::uptimeIsNotNegative()
{
    const HealthService service(QStringLiteral("svc"), QStringLiteral("1"));
    const QJsonObject report = service.buildReport();

    QVERIFY(report.value(QStringLiteral("uptimeSeconds")).toDouble() >= 0.0);
}

QTEST_APPLESS_MAIN(TestHealthService)

#include "test_healthservice.moc"
