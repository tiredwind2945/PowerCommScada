#include "powercommscada/app/AuxiliaryPatrol.h"
#include "powercommscada/app/ScopeRuntime.h"
#include "powercommscada/app/SecretProvider.h"
#include "powercommscada/persistence/mysql/MySqlEquipmentRepository.h"

#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QThread>
#include <QUdpSocket>
#include <QUrlQuery>
#include <algorithm>

namespace powercommscada::app {
namespace {

using namespace session_http;
using namespace std::chrono_literals;
using auxiliary::PatrolNotice;
using identity::AuthorizationEvaluator;
using identity::CurrentSessionResult;
using identity::ScopeType;
using transport::HttpResponse;

constexpr int MaxWork = 16;
constexpr qsizetype MaxRuns = 512;
constexpr qsizetype MaxFiles = 2048;
constexpr qint64 MaxFileBytes = 1024 * 1024;
constexpr auto ReplyTimeout = 30s;

bool sameDirectory(const QString &path)
{
    const QFileInfo directory(path);
    return directory.isDir() && directory.isReadable() && directory.canonicalFilePath() == path;
}

QString isoUtc(const QDateTime &time)
{
    return time.toUTC().toString(Qt::ISODateWithMs);
}

quint32 wireAddress(quint16 station, quint16 monitor)
{
    return (quint32(station) << 16) | monitor;
}

} // namespace

AuxiliaryPatrol::AuxiliaryPatrol(AppConfig::AuxiliaryPatrolSettings settings,
    AppConfig::IdentitySettings database, identity::BoundedAuthenticationWorker &auth,
    AuthenticationHttpPolicy policy, std::shared_ptr<const ISecretProvider> secrets,
    std::shared_ptr<ScopeRuntime> scope, AlarmPermit permit, identity::audit::AuditEventRecorder auditRecorder)
    : m_settings(std::move(settings)), m_database(std::move(database)), m_auth(auth),
      m_policy(std::move(policy)), m_secrets(std::move(secrets)), m_scope(std::move(scope)),
      m_alarmPermit(std::move(permit)), m_audit(std::move(auditRecorder))
{
    m_pool.setMaxThreadCount(1);
    m_timer.setInterval(250);
    QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this] {
        {
            QMutexLocker lock(&m_queue);
            if (m_scanScheduled) return;
            m_scanScheduled = true;
        }
        if (submit([this] {
            auto clear = qScopeGuard([this] { QMutexLocker lock(&m_queue); m_scanScheduled = false; });
            scan();
        })) return;
        QMutexLocker lock(&m_queue);
        m_scanScheduled = false;
    });
}

AuxiliaryPatrol::~AuxiliaryPatrol()
{
    stop();
}

bool AuxiliaryPatrol::start()
{
    if (m_running) return true;
    if (!m_timeZone.isValid() || !sameDirectory(m_settings.reverseDirectory)) return false;
    if (!m_startedAt.isValid()) m_startedAt = QDateTime::currentDateTimeUtc();
    m_running = true;
    m_timer.start();
    return true;
}

void AuxiliaryPatrol::stop()
{
    { QMutexLocker lock(&m_queue); m_running = false; }
    m_timer.stop();
    m_pool.waitForDone();
    for (const auto &operation : m_pending) {
        auto &run = m_runs[operation];
        if (run.status != u"pending") continue;
        run.status = QStringLiteral("unknown");
        if (!audit(run, u"patrol.stopped", u"failed")) m_degraded = true;
    }
}

bool AuxiliaryPatrol::submit(std::function<void()> job)
{
    QMutexLocker lock(&m_queue);
    if (!m_running || m_inFlight >= MaxWork) return false;
    ++m_inFlight;
    m_pool.start([this, job = std::move(job)] {
        auto complete = qScopeGuard([this] { QMutexLocker lock(&m_queue); --m_inFlight; });
        try {
            job();
        } catch (...) {
            m_degraded = true;
        }
    });
    return true;
}

QString AuxiliaryPatrol::metrics() const
{
    return QStringLiteral("已发送=%1，已结清=%2，已拒绝=%3，忙=%4")
        .arg(m_sent.load()).arg(m_results.load()).arg(m_rejected.load()).arg(m_busy.load());
}

bool AuxiliaryPatrol::healthy() const
{
    return m_running && !m_degraded;
}

QFuture<transport::HttpResponse> AuxiliaryPatrol::handle(const transport::HttpRequest &incoming)
{
    const auto context = responseContext(incoming);
    const bool write = incoming.method == "POST";
    CookieResult session;
    if (write) {
        if (auto error = readMutationSession(incoming, m_policy, session)) return ready(*error);
    } else {
        session = cookie(incoming, kSessionCookieName);
        if (session.state != CookieState::Found || !canonicalToken(session.value)) {
            wipe(session.value);
            return ready(publicError(context, 401, "AUTH_SESSION_INVALID", QStringLiteral("登录会话无效")));
        }
    }
    QString token = QString::fromLatin1(session.value);
    wipe(session.value);
    auto clearToken = qScopeGuard([&] { wipe(token); });
    QJsonObject input;
    bool parsed = false;
    if (write) {
        if (incoming.query.isEmpty() && contentTypeIsJson(incoming) && incoming.body.size() <= 4096) {
            const auto document = QJsonDocument::fromJson(incoming.body);
            input = document.object();
            parsed = document.isObject() && input.size() == 5 && input["schemaVersion"] == 1
                && equipment::isEquipmentIdentifier(input["operationId"].toString());
        }
    } else if (incoming.body.isEmpty() && incoming.query.size() <= 4096) {
        const auto parameters = QUrlQuery(incoming.query).queryItems(QUrl::FullyDecoded);
        for (const auto &parameter : parameters) input.insert(parameter.first, parameter.second);
        parsed = parameters.size() == 3 && input.size() == 3;
    }
    if (!parsed || !equipment::isEquipmentIdentifier(input["projectId"].toString())
        || !equipment::isEquipmentIdentifier(input["revisionId"].toString())
        || !equipment::isEquipmentIdentifier(input["equipmentId"].toString()))
        return ready(publicError(context, 400, "PATROL_INVALID", QStringLiteral("巡视请求字段无效")));

    auto promise = std::make_shared<QPromise<HttpResponse>>();
    promise->start();
    auto future = promise->future();
    // Also wipe the queued copy if the work is rejected before it reaches the worker.
    auto queuedToken = std::shared_ptr<QString>(new QString(token), [](QString *value) { wipe(*value); delete value; });
    if (!submit([this, context, input, queuedToken, write, promise] {
        auto response = unavailableResponse(context, false);
        try {
            if (m_running) response = request(context, input, *queuedToken, write);
        } catch (...) {
            m_degraded = true;
        }
        disableCaching(&response);
        promise->addResult(std::move(response));
        promise->finish();
    })) {
        ++m_busy;
        return ready(unavailableResponse(context, true));
    }
    return future;
}

transport::HttpResponse AuxiliaryPatrol::request(const transport::HttpRequest &context,
    const QJsonObject &input, const QString &token, bool write)
{
    auto sessionRequest = m_auth.submit(identity::CurrentSessionRequest{token, {}, false});
    if (!sessionRequest.accepted()) return unavailableResponse(context, true);
    QDeadlineTimer deadline(5000);
    while (!sessionRequest.result.isFinished() && !deadline.hasExpired()) QThread::msleep(2);
    if (!sessionRequest.result.isFinished()) return unavailableResponse(context, false);
    const auto session = sessionRequest.result.result();
    if (!session.succeeded() || !session.success->authorization.authzVersion
        || session.success->authorization.authzVersion != session.success->user.authzVersion)
        return publicError(context, 401, "AUTH_SESSION_INVALID", QStringLiteral("登录会话无效"));

    const auto project = input["projectId"].toString();
    const auto revision = input["revisionId"].toString();
    const auto equipmentId = input["equipmentId"].toString();
    const auto deny = [&] {
        return publicError(context, 403, "PATROL_ACCESS_DENIED", QStringLiteral("无权访问该巡视设备"));
    };
    if (project != m_settings.projectId) return deny();
    const auto stamp = m_scope->currentStamp(project);
    if (!stamp || stamp->revisionId != revision)
        return publicError(context, 409, "PATROL_REVISION_CHANGED", QStringLiteral("巡视所用发布版本已变化"));
    const auto resource = m_scope->resolve(project, ScopeType::Equipment, equipmentId);
    if (!resource) return deny();
    const auto now = QDateTime::currentDateTimeUtc();
    const auto &actor = session.success->user.userId;
    const AuthorizationEvaluator evaluator;
    bool readAllowed = false, canRequest = false;
    for (const auto &binding : session.success->authorization.bindings) {
        const QVector<identity::RoleBinding> one{binding};
        if (!evaluator.allowsRead(actor, one, u"workspace.ops.enter", *resource, now)
            || !evaluator.allowsRead(actor, one, u"equipment.read", *resource, now)) continue;
        readAllowed = true;
        if (evaluator.allows(actor, one, u"patrol.request", *resource, now)) canRequest = true;
    }
    if (!readAllowed || (write && !canRequest)) return deny();
    const auto mapping = std::find_if(m_settings.mappings.cbegin(), m_settings.mappings.cend(),
        [&](const auto &entry) { return entry.equipmentId == equipmentId; });
    if (mapping == m_settings.mappings.cend())
        return publicError(context, 404, "PATROL_NOT_CONFIGURED", QStringLiteral("设备未配置巡视映射"));
    if (!validTarget(revision, equipmentId)) return unavailableResponse(context, false);

    auto response = HttpResponse::json({});
    const auto access = m_scope->readAccess();
    if (!access.protect(response, session, {*stamp})) return unavailableResponse(context, false);
    const auto guarded = [&](QJsonObject body) {
        auto success = HttpResponse::json(std::move(body));
        success.outboundGuard = response.outboundGuard;
        return success;
    };
    if (!write) {
        QJsonArray runs;
        for (auto it = m_order.crbegin(); it != m_order.crend() && runs.size() < 20; ++it) {
            const auto &run = m_runs[*it];
            if (run.revisionId == revision && run.equipmentId == equipmentId) runs.append(encode(run));
        }
        return guarded({{"schemaVersion", 1}, {"canRequest", canRequest && !m_degraded}, {"runs", runs}});
    }

    const auto operationId = input["operationId"].toString();
    const auto previous = m_runs.constFind(operationId);
    if (previous != m_runs.cend()) {
        if (previous->actor != actor || previous->revisionId != revision || previous->equipmentId != equipmentId
            || previous->source != u"manual")
            return publicError(context, 409, "PATROL_OPERATION_CONFLICT", QStringLiteral("操作编号与原巡视申请冲突"));
        return guarded({{"schemaVersion", 1}, {"run", encode(*previous)}});
    }
    Run run;
    run.operationId = operationId;
    run.revisionId = revision;
    run.equipmentId = equipmentId;
    run.actor = actor;
    run.source = QStringLiteral("manual");
    const int status = dispatch(*mapping, std::move(run),
        mapping->analog ? PatrolNotice::ManualAnalog : PatrolNotice::ManualStatus, response.outboundGuard);
    if (status == 409)
        return publicError(context, 409, "PATROL_BUSY", QStringLiteral("该点的巡视结果仍待核对"));
    if (status != 200) return unavailableResponse(context, false);
    return guarded({{"schemaVersion", 1}, {"run", encode(m_runs[operationId])}});
}

bool AuxiliaryPatrol::validTarget(QStringView revision, QStringView target) const
{
    QString password;
    if (!m_database.mysql.allowEmptyPassword) {
        auto secret = m_secrets->resolve(m_database.mysql.passwordSecretRef);
        if (!secret.succeeded()) return false;
        const auto bytes = secret.value->bytes();
        password = QString::fromUtf8(bytes.data(), bytes.size());
    }
    persistence::mysql::MySqlProbeConfig config;
    config.host = m_database.mysql.host;
    config.port = m_database.mysql.port;
    config.databaseName = m_database.mysql.databaseName;
    config.username = m_database.mysql.username;
    config.connectOptions = m_database.mysql.connectOptions;
    const auto repository = persistence::mysql::MySqlEquipmentRepository::connect(config, password);
    wipe(password);
    if (!repository) return false;
    const auto published = repository.value()->findPublished(m_settings.projectId);
    if (!published || !published.value() || published.value()->revisionId != revision) return false;
    equipment::EquipmentDirectory directory;
    if (!equipment::decodeEquipmentDirectory(published.value()->directoryJson, &directory)) return false;
    return std::any_of(directory.equipment.cbegin(), directory.equipment.cend(), [&](const auto &device) {
        return device.equipmentId == target && device.auxiliaryMonitoring
            && device.auxiliaryMonitoring->profileId == u"patrol";
    });
}

int AuxiliaryPatrol::dispatch(const Mapping &mapping, Run run, PatrolNotice notice, const transport::OutboundGuard &guard)
{
    if (!m_running || m_degraded || !guard) return 503;
    if (m_runs.size() >= MaxRuns) {
        m_degraded = true;
        return 503;
    }
    if (m_pending.contains(mapping.equipmentId)) {
        ++m_busy;
        return 409;
    }
    run.createdAt = QDateTime::currentDateTimeUtc();
    const auto lastObservation = m_lastObservation.value(mapping.equipmentId);
    if (lastObservation.isValid() && lastObservation.toSecsSinceEpoch() >= run.createdAt.toSecsSinceEpoch()) {
        ++m_busy;
        return 409;
    }
    const auto bytes = auxiliary::encodePatrolNotice(mapping.station, mapping.monitor, notice, run.createdAt.toTimeZone(m_timeZone));
    if (bytes.isEmpty() || !audit(run, u"patrol.request", u"success")) {
        m_degraded = true;
        return 503;
    }
    bool sent = false;
    bool attempted = false;
    guard([&] {
        if (!m_running) return;
        QUdpSocket socket;
        attempted = true;
        sent = socket.writeDatagram(bytes, QHostAddress::LocalHost, m_settings.udpPort) == bytes.size();
    });
    if (!attempted) {
        if (!audit(run, u"patrol.dispatch", u"denied")) m_degraded = true;
        return 503;
    }
    run.deadline = std::chrono::steady_clock::now() + ReplyTimeout;
    if (sent) {
        m_pending.insert(mapping.equipmentId, run.operationId);
        ++m_sent;
    } else {
        run.status = QStringLiteral("failed");
        ++m_rejected;
    }
    m_order.append(run.operationId);
    m_runs.insert(run.operationId, run);
    if (!audit(run, u"patrol.dispatch", sent ? u"success" : u"failed")) m_degraded = true;
    return 200;
}

void AuxiliaryPatrol::alarmActivated(const alarm::AlarmTransition &transition)
{
    if (!m_running || transition.kind != alarm::AlarmTransitionKind::Activated
        || transition.projectId != m_settings.projectId) return;
    const auto entry = std::find_if(m_settings.mappings.cbegin(), m_settings.mappings.cend(),
        [&](const auto &mapping) {
            return !mapping.ruleId.isEmpty() && mapping.ruleId == transition.ruleId
                && mapping.pointId == transition.pointId && mapping.bindingId == transition.point.bindingId;
        });
    if (entry == m_settings.mappings.cend()) return;
    const auto &quality = transition.point.quality;
    if (quality.validity != realtime::Validity::Good || quality.freshness != realtime::Freshness::Fresh
        || quality.test || quality.substituted) return;
    const auto bit = std::get_if<bool>(&transition.point.value);
    if (!entry->analog && !bit) return;
    if (entry->analog && !std::holds_alternative<double>(transition.point.value)
        && !std::holds_alternative<qint64>(transition.point.value)
        && !std::holds_alternative<quint64>(transition.point.value)) return;
    const auto notice = entry->analog
        ? (entry->limit == u"high" ? PatrolNotice::AnalogHigh : PatrolNotice::AnalogLow)
        : (*bit ? PatrolNotice::StatusClosed : PatrolNotice::StatusOpen);
    const auto permit = m_alarmPermit(transition);
    if (permit.isEmpty()) return;
    if (!submit([this, mapping = *entry, notice, transition, permit] {
        if (!m_running || m_alarmPermit(transition) != permit
            || !validTarget(transition.configRevision, mapping.equipmentId)) return;
        const auto identity = transition.configRevision + u'/' + transition.transitionId;
        Run run;
        run.operationId = QString::fromLatin1(QCryptographicHash::hash(identity.toUtf8(), QCryptographicHash::Sha256).toHex());
        if (m_runs.contains(run.operationId)) return;
        run.revisionId = transition.configRevision;
        run.equipmentId = mapping.equipmentId;
        run.actor = QStringLiteral("auxiliary-patrol");
        run.source = QStringLiteral("alarm");
        run.alarmOccurrenceId = transition.occurrenceId;
        const auto revision = m_scope->guardRevision(m_settings.projectId, run.revisionId);
        if (!revision || m_alarmPermit(transition) != permit) return;
        const auto guard = [this, &transition, &permit, &revision](const auto &send) {
            return revision([&] { if (m_alarmPermit(transition) == permit) send(); });
        };
        if (dispatch(mapping, std::move(run), notice, guard) != 200) ++m_rejected;
    })) ++m_rejected;
}

void AuxiliaryPatrol::scan()
{
    if (!m_running) return;
    for (const auto &operation : m_pending) {
        auto &run = m_runs[operation];
        if (run.status == u"pending" && std::chrono::steady_clock::now() >= run.deadline) {
            run.status = QStringLiteral("unknown");
            if (!audit(run, u"patrol.timeout", u"failed")) m_degraded = true;
        }
    }
    if (!sameDirectory(m_settings.reverseDirectory)) {
        m_degraded = true;
        return;
    }
    QDirIterator files(m_settings.reverseDirectory, {"*.cime", "*.dat"}, QDir::Files | QDir::NoSymLinks);
    qsizetype scanned = 0;
    qsizetype fresh = 0;
    while (m_running && files.hasNext() && scanned++ < MaxFiles && fresh < 16) {
        const QFileInfo fileInfo(files.next());
        if (m_seenFiles.contains(fileInfo.fileName()) || fileInfo.lastModified().toUTC() <= m_startedAt) continue;
        if (m_seenFiles.size() >= MaxFiles) {
            m_degraded = true;
            return;
        }
        ++fresh;
        m_seenFiles.insert(fileInfo.fileName());
        QFile file(fileInfo.filePath());
        if (fileInfo.size() <= 0 || fileInfo.size() > MaxFileBytes || !file.open(QIODevice::ReadOnly)) {
            ++m_rejected;
            continue;
        }
        const auto data = file.read(MaxFileBytes + 1);
        if (data.size() != fileInfo.size() || !file.atEnd()) {
            ++m_rejected;
            continue;
        }
        receive(data);
    }
    if (scanned > MaxFiles || m_seenFiles.size() >= MaxFiles) m_degraded = true;
}

void AuxiliaryPatrol::receive(const QByteArray &data)
{
    const auto rows = auxiliary::decodePatrolReport(data, m_timeZone);
    if (!rows) {
        ++m_rejected;
        return;
    }
    QHash<quint32, auxiliary::PatrolReport> reports;
    for (const auto &row : *rows) {
        auto &report = reports[wireAddress(row.station, row.monitor)];
        if ((row.value && report.value) || (row.success && report.success)) {
            ++m_rejected;
            return;
        }
        if (row.value) {
            report.value = row.value;
            report.observedAt = row.observedAt;
        }
        if (row.success) report.success = row.success;
    }
    for (const auto &mapping : m_settings.mappings) {
        const auto report = reports.constFind(wireAddress(mapping.station, mapping.monitor));
        if (report == reports.cend()) continue;
        const auto operation = m_pending.value(mapping.equipmentId);
        auto run = m_runs.find(operation);
        const auto lastObservation = m_lastObservation.value(mapping.equipmentId);
        if (run == m_runs.end() || !report->value || !report->observedAt.isValid()
            || report->observedAt.toSecsSinceEpoch() < run->createdAt.toSecsSinceEpoch()
            || report->observedAt > QDateTime::currentDateTimeUtc().addSecs(1)
            || (lastObservation.isValid() && report->observedAt <= lastObservation)) {
            ++m_rejected;
            continue;
        }
        run->observedAt = report->observedAt;
        run->value = report->value;
        run->status = report->success.value_or(true) ? QStringLiteral("succeeded") : QStringLiteral("failed");
        m_lastObservation.insert(mapping.equipmentId, report->observedAt);
        m_pending.remove(mapping.equipmentId);
        ++m_results;
        if (!audit(*run, u"patrol.result", run->status == u"succeeded" ? u"success" : u"failed")) m_degraded = true;
    }
}

QJsonObject AuxiliaryPatrol::encode(const Run &run)
{
    QJsonObject result{{"operationId", run.operationId}, {"source", run.source}, {"status", run.status},
        {"createdAt", isoUtc(run.createdAt)}};
    if (run.observedAt.isValid()) result.insert("observedAt", isoUtc(run.observedAt));
    if (run.value) result.insert("value", *run.value);
    return result;
}

bool AuxiliaryPatrol::audit(const Run &run, QStringView action, QStringView outcome) const
{
    identity::audit::AuditContext context;
    context.configRevision = run.revisionId;
    context.taskId = run.operationId;
    context.sourceId = run.alarmOccurrenceId;
    return m_audit && m_audit({m_settings.projectId, run.actor, action.toString(), "equipment",
        run.equipmentId, outcome.toString(), QDateTime::currentDateTimeUtc(), {}, "auxiliary", context});
}

} // namespace powercommscada::app
