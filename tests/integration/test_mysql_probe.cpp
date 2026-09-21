#include "powercommscada/persistence/mysql/MySqlConnectionProbe.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"
#include "powercommscada/project/Project.h"

#include <QCoreApplication>
#include <QDebug>
#include <QUuid>

using powercommscada::persistence::mysql::MySqlConnectionProbe;
using powercommscada::persistence::mysql::MySqlMigrationOptions;
using powercommscada::persistence::mysql::MySqlMigrationRunner;
using powercommscada::persistence::mysql::MySqlProbeConfig;
using powercommscada::persistence::mysql::MySqlProjectRepository;
using powercommscada::persistence::mysql::loadMySqlMigrations;
using powercommscada::project::Project;
using powercommscada::project::ProjectStatus;

namespace {

constexpr int kSkipped = 77;

bool requiredEnvironmentIsSet()
{
    return qEnvironmentVariableIsSet("POWERCOMMSCADA_TEST_MYSQL_DATABASE")
        && qEnvironmentVariableIsSet("POWERCOMMSCADA_TEST_MYSQL_USERNAME")
        && qEnvironmentVariableIsSet("POWERCOMMSCADA_TEST_MYSQL_PASSWORD");
}

}  // namespace

int main(int argc, char *argv[])
{
    QCoreApplication application(argc, argv);

    const bool driverRequired =
        qEnvironmentVariableIntValue("POWERCOMMSCADA_REQUIRE_QMYSQL") == 1;
    if (!MySqlConnectionProbe::isDriverAvailable()) {
        if (driverRequired) {
            qCritical() << "QMYSQL 驱动被配置为必需，但 Qt 未能加载该插件";
            return 1;
        }
        qInfo() << "跳过 MySQL 探针：QMYSQL 驱动未配置";
        return kSkipped;
    }

    if (!requiredEnvironmentIsSet()) {
        qInfo() << "QMYSQL 已加载；未设置测试数据库账号环境变量，跳过实库连接";
        return kSkipped;
    }

    MySqlProbeConfig config;
    config.host = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_HOST",
                                       QStringLiteral("127.0.0.1"));
    config.port = static_cast<quint16>(
        qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT") > 0
            ? qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT")
            : 3306);
    config.databaseName = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
    config.username = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_USERNAME");

    const auto result = MySqlConnectionProbe::run(
        config, qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"));
    if (!result) {
        qCritical().noquote() << result.error().userMessage
                              << "(" << result.error().diagnosticCode << ")";
        return 1;
    }

    const auto &report = result.value();
    if (report.runtime.serverVersion.isEmpty() || report.runtime.charset.isEmpty()
        || !report.capabilities.preparedStatements || !report.capabilities.transactions) {
        qCritical() << "MySQL 探针未得到首版所需的版本、字符集、预处理或事务能力";
        return 1;
    }

    qInfo().noquote() << QStringLiteral("MySQL probe ok: server=%1 charset=%2 isolation=%3")
                             .arg(report.runtime.serverVersion, report.runtime.charset,
                                  report.transactionIsolation);

    if (qEnvironmentVariableIntValue(
            "POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") == 1) {
        const auto catalog = loadMySqlMigrations();
        if (!catalog) {
            qCritical().noquote() << catalog.error().userMessage
                                  << "(" << catalog.error().diagnosticCode << ")";
            return 1;
        }
        MySqlMigrationOptions options;
        options.connection = config;
        options.actor = QStringLiteral("integration-test");
        options.backupConfirmed = true;
        const auto migration = MySqlMigrationRunner::apply(
            options, qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"),
            catalog.value());
        if (!migration) {
            qCritical().noquote()
                << migration.error().userMessage
                << "(" << migration.error().diagnosticCode << ")";
            return 1;
        }
        if (migration.value().versionAfter != 1) {
            qCritical() << "MySQL schema 未到达工程元数据逻辑版本 1";
            return 1;
        }

        auto repositoryResult = MySqlProjectRepository::connect(
            config, qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_PASSWORD"));
        if (!repositoryResult) {
            qCritical().noquote() << repositoryResult.error().userMessage
                                  << "(" << repositoryResult.error().diagnosticCode << ")";
            return 1;
        }
        std::unique_ptr<MySqlProjectRepository> repository =
            repositoryResult.takeValue();
        const QString projectId =
            QStringLiteral("repo-it-%1")
                .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
        Project candidate;
        candidate.projectId = projectId;
        candidate.name = QStringLiteral("集成测试工程");
        candidate.status = ProjectStatus::PendingActivation;

        const auto created = repository->create(candidate);
        if (!created || created.value().rowVersion != 1
            || !created.value().createdAtUtc.isValid()) {
            qCritical() << "MySQL Project Repository 创建/时间语义验证失败";
            return 1;
        }
        const auto duplicate = repository->create(candidate);
        if (duplicate
            || duplicate.error().code != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL Project Repository 未拒绝重复稳定 ID";
            return 1;
        }

        const auto renamed = repository->rename(projectId, 1,
                                                 QStringLiteral("重命名后的工程"));
        if (!renamed || renamed.value().rowVersion != 2
            || renamed.value().name != QStringLiteral("重命名后的工程")) {
            qCritical() << "MySQL Project Repository 乐观更新验证失败";
            return 1;
        }
        const auto stale = repository->rename(projectId, 1,
                                               QStringLiteral("过期写入"));
        if (stale
            || stale.error().code != powercommscada::persistence::DbErrorCode::Conflict) {
            qCritical() << "MySQL Project Repository 未拒绝过期 rowVersion";
            return 1;
        }
        const auto missing = repository->findById(QStringLiteral("missing-project"));
        if (!missing || missing.value().has_value()) {
            qCritical() << "MySQL Project Repository 未正确返回不存在记录";
            return 1;
        }

        qInfo() << "MySQL migration and Project Repository semantics ok";
    } else {
        qInfo() << "未授权写入专用测试库，跳过 MySQL 迁移表与命名锁验证";
    }
    return 0;
}
