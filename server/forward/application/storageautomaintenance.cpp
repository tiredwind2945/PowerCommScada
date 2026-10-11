#include "storageautomaintenance.h"

#include <QUuid>
#include <utility>

namespace PowerCommForwarder {
namespace {
QString timestamp(const QDateTime &at) { return at.toUTC().toString(Qt::ISODateWithMs); }
QJsonValue nullable(const QString &value) { return value.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(value); }
}
StorageAutoMaintenance::StorageAutoMaintenance(Hooks hooks, QObject *parent)
    : QObject(parent), m_hooks(std::move(hooks)), m_timer(this) {
    m_clock.start();
    if (!m_hooks.utcNow) m_hooks.utcNow = [] { return QDateTime::currentDateTimeUtc(); };
    if (!m_hooks.monotonicMs) m_hooks.monotonicMs = [this] { return m_clock.elapsed(); };
    m_timer.setInterval(60000);
    QObject::connect(&m_timer, &QTimer::timeout, this, [this] { tick(); });
    m_status = {{"enabled", false}, {"state", "stopped"}, {"policyRevision", QJsonValue(QJsonValue::Null)},
        {"nextRunAt", QJsonValue(QJsonValue::Null)}, {"lastAttemptAt", QJsonValue(QJsonValue::Null)},
        {"skippedBusy", "0"}, {"lastResult", QJsonValue(QJsonValue::Null)}};
}
void StorageAutoMaintenance::start() { m_due = -1; m_policyRevision.clear(); m_timer.start(); tick(); }
void StorageAutoMaintenance::stop() { m_timer.stop(); m_due = -1; m_status.insert("state", "stopped"); m_status.insert("nextRunAt", QJsonValue(QJsonValue::Null)); }
QJsonObject StorageAutoMaintenance::status() const { return m_status; }
void StorageAutoMaintenance::tick() {
    if (!m_timer.isActive()) return;
    const auto at = m_hooks.utcNow(); const auto monotonic = m_hooks.monotonicMs();
    const auto config = m_hooks.configuration ? m_hooks.configuration() : StoragePolicy::Result{503, "STORAGE_UNAVAILABLE", "存储调度配置不可用。", {}};
    if (!config.ok()) {
        m_status.insert("state", "failed"); m_status.insert("nextRunAt", QJsonValue(QJsonValue::Null));
        m_status.insert("lastResult", QJsonObject{{"status", config.status}, {"code", nullable(config.code)},
            {"message", nullable(config.message)}, {"traceId", "storage-auto-configuration"}, {"time", timestamp(at)}, {"removed", QJsonValue(QJsonValue::Null)}});
        return;
    }
    const auto policy = config.data.value("policy").toObject();
    const QString revision = config.data.value("policyRevision").toString();
    const bool enabled = policy.value("autoMaintenanceEnabled").toBool();
    m_status.insert("enabled", enabled); m_status.insert("policyRevision", revision);
    if (!enabled) { m_due = -1; m_policyRevision = revision; m_status.insert("state", "disabled"); m_status.insert("nextRunAt", QJsonValue(QJsonValue::Null)); return; }
    const qint64 interval = qint64(policy.value("autoMaintenanceIntervalMinutes").toInt()) * 60000;
    if (m_due < 0 || revision != m_policyRevision) { m_policyRevision = revision; m_due = monotonic + interval; }
    if (monotonic < m_due) {
        m_status.insert("state", "waiting"); m_status.insert("nextRunAt", timestamp(at.addMSecs(m_due - monotonic))); return;
    }
    if (m_hooks.busy && m_hooks.busy()) {
        m_status.insert("state", "busy"); m_status.insert("nextRunAt", timestamp(at.addMSecs(60000)));
        m_status.insert("skippedBusy", QString::number(m_status.value("skippedBusy").toString().toULongLong() + 1)); return;
    }
    const QString trace = "storage-auto-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_status.insert("state", "running"); m_status.insert("lastAttemptAt", timestamp(at));
    const auto result = m_hooks.execute ? m_hooks.execute(config.data.value("draftRevision").toString(), revision, trace, at)
        : StoragePolicy::Result{503, "STORAGE_UNAVAILABLE", "存储调度执行不可用。", {}};
    m_due = monotonic + interval;
    m_status.insert("state", result.ok() ? "waiting" : "failed");
    m_status.insert("nextRunAt", timestamp(at.addMSecs(interval)));
    m_status.insert("lastResult", QJsonObject{{"status", result.status}, {"code", nullable(result.code)},
        {"message", nullable(result.message)}, {"traceId", trace}, {"time", timestamp(at)},
        {"removed", result.ok() ? QJsonValue(result.data.value("lastMaintenance").toObject().value("removed")) : QJsonValue(QJsonValue::Null)}});
    if (m_hooks.completed) m_hooks.completed(result);
}
} // namespace PowerCommForwarder
