#include "powercommscada/app/AlarmEventComposition.h"
#include "powercommscada/alarm/AlarmEventRecovery.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRecoveryRepository.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRuleRepository.h"
#include "powercommscada/persistence/mysql/MySqlAlarmRecoveryAnchorRepository.h"
#include "powercommscada/persistence/mysql/MySqlEventConsumerRepository.h"
#include "powercommscada/persistence/mysql/MySqlProjectRevisionRepository.h"

#include <QDateTime>
#include <QDeadlineTimer>
#include <QDebug>
#include <QThread>

namespace powercommscada::app {
namespace {
struct Connection {
    persistence::mysql::MySqlProbeConfig config;
    QString password;
    ~Connection() { password.detach(); password.fill(QChar{}); password.clear(); }
};
bool connection(const AppConfig::IdentitySettings &settings,
                const std::shared_ptr<const ISecretProvider> &secrets, Connection *out)
{
    if (!settings.enabled || !secrets) return false;
    if (!settings.mysql.allowEmptyPassword) {
        const auto secret = secrets->resolve(settings.mysql.passwordSecretRef);
        if (!secret.succeeded()) return false;
        out->password = QString::fromUtf8(secret.value->bytes());
    }
    out->config.host = settings.mysql.host;
    out->config.port = settings.mysql.port;
    out->config.databaseName = settings.mysql.databaseName;
    out->config.username = settings.mysql.username;
    out->config.connectOptions = settings.mysql.connectOptions;
    for (const auto &option : {QStringLiteral("MYSQL_OPT_CONNECT_TIMEOUT=3"),
                              QStringLiteral("MYSQL_OPT_READ_TIMEOUT=5"),
                              QStringLiteral("MYSQL_OPT_WRITE_TIMEOUT=5")}) {
        if (!out->config.connectOptions.contains(option.section('=', 0, 0))) {
            if (!out->config.connectOptions.isEmpty()) out->config.connectOptions += QLatin1Char(';');
            out->config.connectOptions += option;
        }
    }
    return true;
}
realtime::UtcInstant now()
{
    const qint64 millis = QDateTime::currentMSecsSinceEpoch();
    const qint64 seconds = millis / 1000 - (millis < 0 && millis % 1000 ? 1 : 0);
    return {seconds, quint32((millis - seconds * 1000) * 1000000)};
}
}

std::unique_ptr<EventHistoryRecoveryService> createMySqlAlarmEventRecovery(
    const AppConfig::IdentitySettings &settings, std::shared_ptr<const ISecretProvider> secrets)
{
    return std::make_unique<EventHistoryRecoveryService>(
        [settings, secrets = std::move(secrets)](std::optional<event::EventStreamId> after) {
            EventHistoryRecoveryPoll result{0, 0, 0, after};
            QDeadlineTimer budget(10000);
            Connection conn;
            if (!connection(settings, secrets, &conn)) { ++result.failures; return result; }
            auto inputs = persistence::mysql::MySqlEventConsumerRepository::connect(conn.config, conn.password);
            auto output = persistence::mysql::MySqlAlarmRecoveryRepository::connect(conn.config, conn.password);
            auto revisions = persistence::mysql::MySqlProjectRevisionRepository::connect(conn.config, conn.password);
            auto rules = persistence::mysql::MySqlAlarmRuleRepository::connect(conn.config, conn.password);
            if (!inputs || !output || !revisions || !rules) { ++result.failures; return result; }
            auto streams = inputs.value()->pendingStreams(alarm::AlarmEventRecovery::consumerId(), after, 1);
            if (!streams) { ++result.failures; return result; }
            const auto loader = [&revisions, &rules, &budget](QStringView projectId, QStringView revisionId, QStringView nodeId)
                -> persistence::DbResult<std::optional<QVector<alarm::AlarmRule>>> {
                using Result = persistence::DbResult<std::optional<QVector<alarm::AlarmRule>>>;
                if (budget.hasExpired()) return Result::failure({persistence::DbErrorCode::Timeout,
                    QStringLiteral("告警历史规则读取超时"), QStringLiteral("ALARM_RECOVERY_TIMEOUT"), true});
                const auto original = revisions.value()->findById(revisionId);
                if (!original) return Result::failure(original.error());
                if (!original.value() || original.value()->projectId != projectId
                    || original.value()->status != project::ProjectRevisionStatus::Published)
                    return Result::success(std::nullopt);
                const auto definitions = rules.value()->list(projectId, revisionId);
                if (!definitions) return Result::failure(definitions.error());
                QVector<alarm::AlarmRule> selected;
                for (const auto &record : definitions.value())
                    if (record.enabled && record.rule.nodeId == nodeId) selected.push_back(record.rule);
                return Result::success(std::move(selected));
            };
            for (const auto &stream : streams.value()) {
                // Every page reloads its durable checkpoint. Unknown commit
                // results therefore retry from stored evidence, not memory.
                const auto page = inputs.value()->loadPage(alarm::AlarmEventRecovery::consumerId(), stream, 100);
                if (!page) { ++result.failures; result.after = stream; continue; }
                if (!page.value().events.isEmpty()) {
                    const auto prepared = alarm::AlarmEventRecovery::prepare(page.value(), loader, now());
                    if (!prepared) ++result.failures;
                    else {
                        const auto committed = output.value()->commit(prepared.value());
                        if (!committed) ++result.failures;
                        else {
                            result.processed += prepared.value().processed;
                            result.recorded += prepared.value().records.size();
                        }
                    }
                }
                result.after = stream;
            }
            if (streams.value().isEmpty()) result.after.reset();
            return result;
        });
}
ForwardIngress::AlarmAnchorPersister createMySqlAlarmAnchorPersister(
    const AppConfig::IdentitySettings &settings, std::shared_ptr<const ISecretProvider> secrets,
    std::function<QFuture<persistence::DbResult<AlarmBoundaryCapture>>(
        std::shared_ptr<const realtime::PointPartitionSnapshot>)> capture)
{
    return [settings,secrets = std::move(secrets),capture = std::move(capture)](const integration::forward_::AlarmRecoveryAnchor &anchor,
        const realtime::PointPartitionSnapshot &snapshot) {
        if (!capture) return false;
        auto frozen = capture(std::make_shared<const realtime::PointPartitionSnapshot>(snapshot));
        if (!frozen.isValid()) return false;
        QDeadlineTimer captureBudget(10000);
        while (!frozen.isFinished() && !captureBudget.hasExpired()) QThread::msleep(2);
        if (!frozen.isFinished()) return false;
        const auto checkpoint = frozen.result();
        if (!checkpoint) return false;
        Connection conn;
        if (!connection(settings,secrets,&conn)) return false;
        auto rules = persistence::mysql::MySqlAlarmRuleRepository::connect(conn.config,conn.password);
        if (!rules) return false;
        auto repository = persistence::mysql::MySqlAlarmRecoveryAnchorRepository::connect(conn.config,conn.password);
        if (!repository) return false;
        const auto definitions = rules.value()->list(anchor.identity.projectId,anchor.identity.configRevision);
        if (!definitions) return false;
        alarm::AlarmRecoveryAnchorRecord record;
        record.anchor = anchor; record.snapshot = snapshot;
        for (const auto &rule : definitions.value())
            if (rule.enabled && rule.rule.nodeId == anchor.identity.nodeId) record.rules.append(rule.rule);
        const auto result = repository.value()->appendWithCheckpoints(record,
            checkpoint.value().records,checkpoint.value().capturedTime);
        if (!result) qWarning().noquote() << QStringLiteral("告警恢复边界未持久确认：%1").arg(result.error().diagnosticCode);
        return result.hasValue();
    };
}
} // namespace powercommscada::app
