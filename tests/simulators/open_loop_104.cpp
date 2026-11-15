// Isolated loopback-only IEC104 open-loop load source. No production credentials.
#include <powercomm/iec104/iec104server.h>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTimer>
#include <memory>
#include <vector>
#include <csignal>
#include "measurement104.h"
#include "profile104.h"

using PowerComm::Iec104::DataUpdate;
using PowerComm::Iec104::Iec104Server;

namespace { volatile std::sig_atomic_t stopRequested=0; void requestStop(int) { stopRequested=1; } }

struct Channel {
    std::unique_ptr<Iec104Server> server;
    quint64 submitted = 0, submissionRejected = 0, accepted = 0, rejected = 0, missed = 0, pending = 0;
    bool active = false;
};

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName("powercomm-104-open-loop");
    QCommandLineParser p;
    p.setApplicationDescription("Loopback IEC104 open-loop source; reports source-side evidence only.");
    p.addHelpOption();
    auto add = [&](const QString &name, const QString &description, const QString &defaultValue) {
        p.addOption(QCommandLineOption(name, description, "value", defaultValue));
    };
    add("channels", "Number of IEC104 listeners (1..80)", "80");
    add("points", "Points distributed round robin across listeners (1..100000)", "100000");
    add("port-base", "First loopback port", "30000");
    add("period-ms", "Fixed update period per point (1000..60000 ms)", "10000");
    add("duration-ms", "Steady measurement duration (1000..259200000 ms)", "7200000");
    add("warmup-ms", "Separate warmup phase; 0 disables it", "0");
    add("burst-duration-ms", "Separate burst phase after steady; 0 disables it", "0");
    add("burst-period-ms", "Per-point burst period; required when burst is enabled", "0");
    add("max-late-ms", "Maximum scheduling lateness before explicitly missing a slot", "100");
    add("max-inflight", "Maximum submitted, unfinished updates over all channels", "8192");
    add("max-channel-inflight", "Maximum submitted, unfinished updates per channel", "256");
    add("startup-timeout-ms", "Maximum wait for seed and active client on every listener", "300000");
    add("drain-timeout-ms", "Maximum wait for pending source submissions after steady phase", "60000");
    p.addOption(QCommandLineOption("output", "New output JSON file; never overwritten.", "file"));
    p.addOption(QCommandLineOption("journal", "New bounded event evidence journal (Linux only)", "file"));
    p.addOption(QCommandLineOption("start-gate", "Wait for this new file before scheduled load", "file"));
    p.addOption(QCommandLineOption("hold-after-load", "Keep source connections alive after completed schedule until SIGTERM"));
    add("profile", "analog, analog-heavy or status-heavy", "analog");
    add("rate", "Exact scheduled updates per second; 0 uses period-ms", "0");
    add("burst-rate", "Exact burst updates per second; 0 uses burst-period-ms", "0");
    add("recovery-ms", "Scheduled normal-rate phase following burst", "0");
    p.addOption(QCommandLineOption("journal-zlib", "Use bounded lossless compressed evidence blocks"));
    p.process(app);
    auto number = [&](const char *name, qint64 low, qint64 high, qint64 *out) {
        bool ok = false; const auto n = p.value(name).toLongLong(&ok);
        if (!ok || n < low || n > high) return false;
        *out = n; return true;
    };
    qint64 rate,burstRate,recovery;
    const auto profile=p.value("profile");
    qint64 channels, points, port, period, duration, warmup, burstDuration, burstPeriod, maxLate, maxInflight, maxChannel, startupTimeout, drainTimeout;
    if (!valid104Profile(profile) || !number("rate",0,1000000,&rate) || !number("burst-rate",0,1000000,&burstRate)
        || !number("recovery-ms",0,300000,&recovery)
        || !number("channels",1,80,&channels) || !number("points",1,100000,&points)
        || !number("port-base",1024,65535,&port) || port + channels - 1 > 65535
        || !number("period-ms",1000,60000,&period) || !number("duration-ms",1000,259200000,&duration)
        || !number("warmup-ms",0,14400000,&warmup) || (warmup > 0 && warmup < 1000)
        || !number("burst-duration-ms",0,300000,&burstDuration) || (burstDuration > 0 && burstDuration < 1000)
        || !number("burst-period-ms",0,60000,&burstPeriod)
        || ((burstDuration == 0) != (burstPeriod == 0 && burstRate == 0))
        || (burstDuration && !burstRate && burstPeriod < 1000) || (burstRate && burstPeriod)
        || (recovery && (!burstDuration || recovery<1000))
        || !number("max-late-ms",1,10000,&maxLate) || !number("max-inflight",1,65536,&maxInflight)
        || !number("max-channel-inflight",1,4096,&maxChannel) || maxChannel > maxInflight
        || !number("startup-timeout-ms",1000,1800000,&startupTimeout)
        || !number("drain-timeout-ms",1000,300000,&drainTimeout)
        || points < channels || (points + channels - 1) / channels > Iec104Server::MaximumPointCount
        || !p.isSet("output") || QFileInfo::exists(p.value("output")) || QFileInfo(p.value("output")).isSymLink()) {
        qCritical("Invalid arguments, existing output, or insufficient points per channel."); return 2;
    }
    const QString output = p.value("output");
    // The parent must already exist and each test chooses a fresh evidence file.
    if (!QFileInfo(output).dir().exists()) { qCritical("Output directory does not exist."); return 2; }
    Measurement104::Journal journal;
    if (!journal.open(p.value("journal"), "source",p.isSet("journal-zlib"))) { qCritical("Cannot create measurement journal"); return 2; }
    std::vector<Channel> sources(static_cast<size_t>(channels));
    std::vector<quint64> pointObservations(static_cast<size_t>(points),0);
    QElapsedTimer lifetime, steady, drain;
    lifetime.start();
    enum class Phase { Seed, Waiting, Running, Drain, Finished } phase = Phase::Seed;
    struct Stage { QString name; qint64 duration; qint64 period; qint64 rate; };
    std::vector<Stage> stages;
    if (warmup) stages.push_back({"warmup", warmup, period,rate});
    stages.push_back({"steady", duration, period,rate});
    if (burstDuration) stages.push_back({"burst", burstDuration, burstPeriod,burstRate});
    if (recovery) stages.push_back({"recovery",recovery,period,rate});
    size_t stageIndex=0;
    QJsonArray completedStages;
    quint64 seedNext = 0, seedPending = 0, seedFailed = 0, next = 0, pending = 0;
    quint64 submitted = 0, submissionRejected = 0, accepted = 0, rejected = 0, missed = 0, maxPending = 0;
    qint64 maxObservedLatenessMs = 0;
    auto slotsFor = [&](const Stage &stage,qint64 elapsed) {
        return quint64(elapsed)*quint64(stage.rate?stage.rate:points)/quint64(stage.rate?1000:stage.period);
    };
    auto releaseNs = [&](const Stage &stage,quint64 event) {
        const auto denominator=quint64(stage.rate?stage.rate:points);
        const auto unit=quint64(stage.rate?1000000000:stage.period*1000000);
        // Preserve the exact rational schedule without overflowing a 72-hour
        // event count multiplied by nanoseconds at high configured rates.
        return qint64(((event+1)/denominator)*unit+((event+1)%denominator)*unit/denominator);
    };
    auto plannedFor = [&](const Stage &stage) { return slotsFor(stage,stage.duration); };
    QString reason;
    QString startedAt, stageStartedAt, stageFinishedAt, steadyFinishedAt, finishedAt;
    qint64 steadyElapsedMs = 0, stageElapsedMs = 0, stageStartNs = 0;
    int result = 0;
    auto save = [&](bool finished) {
        QJsonArray perChannel;
        for (qint64 i=0; i<channels; ++i) {
            const auto &c = sources[size_t(i)];
            perChannel.append(QJsonObject{{"channel", int(i)}, {"port", int(port+i)}, {"active", c.active},
                {"submitted", QString::number(c.submitted)}, {"protocolAccepted", QString::number(c.accepted)},
                {"submissionRejected", QString::number(c.submissionRejected)},
                {"protocolRejected", QString::number(c.rejected)}, {"missed", QString::number(c.missed)},
                {"pending", QString::number(c.pending)}});
        }
        QJsonObject doc{{"schemaVersion", 1}, {"kind", "iec104-open-loop-source"},
            {"startedAt", startedAt}, {"steadyFinishedAt", steadyFinishedAt}, {"finishedAt", finishedAt},
            {"steadyElapsedMs", QString::number(steadyElapsedMs)}, {"complete", finished}, {"failure", reason},
            {"configuration", QJsonObject{{"channels", int(channels)}, {"points", int(points)}, {"firstPort", int(port)},
                {"periodMs", int(period)}, {"rate",int(rate)}, {"burstRate",int(burstRate)}, {"recoveryMs",int(recovery)}, {"profile",profile}, {"durationMs", int(duration)}, {"maximumLatenessMs", int(maxLate)},
                {"warmupMs", int(warmup)}, {"burstDurationMs", int(burstDuration)}, {"burstPeriodMs", int(burstPeriod)},
                {"maximumInflight", int(maxInflight)}, {"maximumChannelInflight", int(maxChannel)}}},
            {"currentStage", stages[stageIndex].name}, {"stages", completedStages},
            {"planned", QString::number(plannedFor(stages[stageIndex]))}, {"offered", QString::number(next)},
            {"missed", QString::number(missed)}, {"submitted", QString::number(submitted)},
            {"submissionRejected", QString::number(submissionRejected)},
            {"protocolAccepted", QString::number(accepted)}, {"protocolRejected", QString::number(rejected)},
            {"pending", QString::number(pending)}, {"maximumPending", QString::number(maxPending)},
            {"maximumObservedLatenessMs", QString::number(maxObservedLatenessMs)},
            {"seedFailed", QString::number(seedFailed)},
            {"forwardAccepted", QJsonValue::Null}, {"centerApplied", QJsonValue::Null},
            {"finalStateVerified", QJsonValue::Null}, {"browserLatencyVerified", QJsonValue::Null},
            {"systemAcceptance", false}, {"journalEnabled", journal.active()}, {"journalHealthy", journal.healthy()}, {"channels", perChannel}};
        QSaveFile file(output); file.setDirectWriteFallback(false);
        const auto bytes=QJsonDocument(doc).toJson(QJsonDocument::Indented);
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
            qCritical("Cannot write evidence file."); return false;
        }
        return true;
    };
    auto fail = [&](const QString &message) { if (reason.isEmpty()) reason=message; result=1; };
    for (qint64 i=0; i<channels; ++i) {
        auto &c = sources[size_t(i)]; c.server = std::make_unique<Iec104Server>();
        QObject::connect(c.server.get(), &Iec104Server::startFailed, &app, [&,i](const PowerComm::Error &) {
            fail(QString("listener %1 failed to start").arg(i));
        });
        QObject::connect(c.server.get(), &Iec104Server::sessionActiveChanged, &app, [&,i](quint64, bool active) {
            sources[size_t(i)].active = active;
            if ((phase == Phase::Running || phase == Phase::Drain) && !active) fail(QString("channel %1 lost its active client").arg(i));
        });
        QObject::connect(c.server.get(), &Iec104Server::pointUpdateFinished, &app, [&,i](quint64 id, const PowerComm::Error &error) {
            auto &c = sources[size_t(i)];
            if (phase == Phase::Seed) { if (seedPending) --seedPending; if (error) ++seedFailed; return; }
            if (journal.active() && !journal.append({{"kind", "completion"}, {"channel", int(i)},
                {"requestId", QString::number(id)}, {"success", !error}})) fail("Measurement journal failed or exhausted");
            if (!c.pending || !pending) { fail("Unexpected completion outside submitted window"); return; }
            --c.pending; --pending;
            if (error) { ++c.rejected; ++rejected; } else { ++c.accepted; ++accepted; }
        });
        c.server->start("127.0.0.1", int(port+i), 1);
    }
    QTimer timer; timer.setTimerType(Qt::PreciseTimer);
    QObject::connect(&timer, &QTimer::timeout, &app, [&] {
        if (phase == Phase::Seed) {
            // Bound the worker queue while initializing GI snapshots.
            while (seedNext < quint64(points) && seedPending < quint64(maxInflight)) {
                const auto index=seedNext++; const auto channel=index%quint64(channels);
                DataUpdate u; u.ioa=quint32(index/quint64(channels)+1); u.typeId=profile104Type(profile,index,channels);
                u.value=u.typeId==1 ? QVariant(bool((index+1)%2)) : QVariant(-float(index+1)); u.spontaneous=false;
                if (sources[size_t(channel)].server->requestPointUpdate(u)) ++seedPending; else ++seedFailed;
            }
            if (seedNext == quint64(points) && !seedPending) phase=Phase::Waiting;
        }
        if (phase == Phase::Waiting) {
            bool ready=seedFailed == 0;
            for (const auto &c : sources) ready = ready && c.server->isRunning() && c.active;
            if (ready && (!p.isSet("start-gate") || QFileInfo::exists(p.value("start-gate")))) {
                stageStartedAt=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
                if (stages[stageIndex].name == "steady") startedAt=stageStartedAt;
                stageStartNs=Measurement104::monotonicNs(); steady.start(); phase=Phase::Running;
            }
        }
        if ((phase == Phase::Seed || phase == Phase::Waiting) && lifetime.elapsed() >= startupTimeout)
            fail("Startup timed out before all points were seeded and every client became active");
        if (phase == Phase::Running) {
            const auto &stage=stages[stageIndex];
            const quint64 planned=plannedFor(stage);
            const qint64 elapsed=steady.elapsed();
            const quint64 due=qMin(planned, slotsFor(stage,qMin(elapsed,stage.duration)));
            const qint64 cutoff=qMax<qint64>(0,elapsed-maxLate);
            const quint64 expired=qMin(due,slotsFor(stage,cutoff));
            while (next < expired) { ++sources[size_t(next%quint64(points)%quint64(channels))].missed; ++next; ++missed; }
            // Limit work per event-loop turn. Unserved slots age against the fixed clock.
            int work=0;
            while (next < due && work++ < 2048) {
                const quint64 event=next++, point=event%quint64(points), cycle=event/quint64(points);
                const auto channel=point%quint64(channels); auto &c=sources[size_t(channel)];
                const qint64 release=releaseNs(stage,event)/1000000;
                maxObservedLatenessMs=qMax(maxObservedLatenessMs,elapsed-release);
                if (pending >= quint64(maxInflight) || c.pending >= quint64(maxChannel) || !c.active) {
                    ++missed; ++c.missed; continue;
                }
                DataUpdate u; u.ioa=quint32(point/quint64(channels)+1); u.typeId=profile104Type(profile,point,channels);
                // All values are exact IEEE-754 integers; repeat deterministically every 64 cycles.
                const qint64 value=stage.name == "warmup" ? -qint64((cycle%64)*100000+point+100001)
                    : stage.name == "burst" ? qint64((cycle%32)*100000+point+8000000)
                    : qint64((cycle%64)*100000+point);
                u.value=u.typeId==1 ? QVariant(bool((++pointObservations[size_t(point)]+point+1)%2)) : QVariant(float(value)); u.spontaneous=true;
                const auto sentNs=Measurement104::monotonicNs();
                const auto requestId=c.server->requestPointUpdate(u);
                if (journal.active() && !journal.append({{"kind", "submission"}, {"stage", stage.name},
                    {"event", QString::number(event)}, {"point", int(point)}, {"channel", int(channel)},
                    {"ioa", int(u.ioa)}, {"typeId", int(u.typeId)}, {"value", QJsonValue::fromVariant(u.value)}, {"quality", int(u.quality)},
                    {"plannedNs", QString::number(stageStartNs + releaseNs(stage,event))},
                    {"submittedNs", QString::number(sentNs)}, {"requestId", QString::number(requestId)}}))
                    fail("Measurement journal failed or exhausted");
                if (!requestId) { ++submissionRejected; ++c.submissionRejected; continue; }
                ++submitted; ++c.submitted; ++pending; ++c.pending; maxPending=qMax(maxPending,pending);
            }
            if (elapsed >= stage.duration && next == planned) {
                stageElapsedMs=elapsed;
                stageFinishedAt=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
                if (stage.name == "steady") { steadyElapsedMs=elapsed; steadyFinishedAt=stageFinishedAt; }
                drain.start(); phase=Phase::Drain;
            }
        }
        if (phase == Phase::Drain && (!pending || drain.elapsed() >= drainTimeout)) {
            if (pending) fail("Source submission window did not drain before timeout");
            const auto &stage=stages[stageIndex];
            const quint64 planned=plannedFor(stage);
            if (missed || submissionRejected || rejected || next != planned || accepted != planned) fail("Planned source load was not completely accepted by the local IEC104 protocol");
            completedStages.append(QJsonObject{{"name",stage.name}, {"startedAt",stageStartedAt}, {"finishedAt",stageFinishedAt},
                {"durationMs",QString::number(stage.duration)}, {"elapsedMs",QString::number(stageElapsedMs)},
                {"drainMs",QString::number(drain.elapsed())}, {"periodMs",QString::number(stage.period)},{"rate",QString::number(stage.rate)},
                {"planned",QString::number(planned)}, {"offered",QString::number(next)}, {"missed",QString::number(missed)},
                {"submitted",QString::number(submitted)}, {"submissionRejected",QString::number(submissionRejected)},
                {"protocolAccepted",QString::number(accepted)}, {"protocolRejected",QString::number(rejected)},
                {"pending",QString::number(pending)}, {"maximumPending",QString::number(maxPending)},
                {"maximumObservedLatenessMs",QString::number(maxObservedLatenessMs)}, {"sourceStageMet",result == 0}});
            if (!result && stageIndex+1 < stages.size()) {
                ++stageIndex;
                next=submitted=submissionRejected=accepted=rejected=missed=maxPending=0;
                maxObservedLatenessMs=0;
                for (auto &c:sources) c.submitted=c.submissionRejected=c.accepted=c.rejected=c.missed=0;
                stageStartedAt=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
                if (stages[stageIndex].name == "steady") startedAt=stageStartedAt;
                stageStartNs=Measurement104::monotonicNs(); steady.restart(); phase=Phase::Running;
            } else { phase=Phase::Finished; finishedAt=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }
        }
        if (result && phase != Phase::Running && phase != Phase::Drain) { phase=Phase::Finished; finishedAt=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs); }
        static qint64 lastWrite=0;
        if (phase == Phase::Finished || lifetime.elapsed()-lastWrite >= 1000) {
            lastWrite=lifetime.elapsed(); if (!save(phase == Phase::Finished)) { result=1; phase=Phase::Finished; }
        }
        if (phase == Phase::Finished) {
            if (!journal.append({{"kind", "end"}, {"success", result == 0}}) || !journal.flush()) {
                fail("Measurement journal failed or exhausted"); save(true);
            }
            timer.stop(); if (!p.isSet("hold-after-load") || result) app.exit(result);
        }
    });
    QTimer stopTimer;
    QObject::connect(&stopTimer,&QTimer::timeout,&app,[&] { if (stopRequested) app.exit(phase==Phase::Finished ? result : 1); });
    std::signal(SIGTERM,requestStop); std::signal(SIGINT,requestStop);
    stopTimer.start(100);
    timer.start(5);
    return app.exec();
}
