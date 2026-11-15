#include <powercomm/app/model/projectmodel.h>
#include <powercomm/app/model/projectmodeljsoncodec.h>
#include <powercomm/iec104/iec104client.h>
#include <powercomm/iec104/iec104server.h>
#include <QElapsedTimer>
#include <QDir>
#include <QFileInfo>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QLoggingCategory>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QRegularExpression>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QtTest>

using namespace PowerComm::App;
using PowerComm::Iec104::Iec104Client;
using PowerComm::Iec104::Iec104Server;

class Iec104Acceptance final : public QObject {
    Q_OBJECT
    QTemporaryDir directory;
    QProcess daemon;
    Iec104Server source;
    Iec104Client observer;
    QNetworkAccessManager http;
    QHash<quint32, PowerComm::Iec104::PointSample> values;
    int apiPort = 0, sourcePort = 0, outputPort = 0, status = 0;
    QByteArray token;
    quint64 samples = 0;
    qint64 worstRoundMs = 0;
    qint64 maximumRssKiB = 0;
    int completedRounds = 0;
    QElapsedTimer continuous;
    qint64 maximumVerificationGapMs = 0, verificationGapLimitMs = 0;
    bool continuityVerified = false;
    QByteArray daemonTail;
    static constexpr int DaemonTailLimit = 65536;
    QHash<quint64,bool> sourceResults;
    void drainDaemon() {
        const auto capture = [this](const QByteArray &bytes) {
            daemonTail.append(bytes);
            if (daemonTail.size() > DaemonTailLimit)
                daemonTail.remove(0, daemonTail.size() - DaemonTailLimit);
        };
        capture(daemon.readAllStandardOutput());
        capture(daemon.readAllStandardError());
    }
    static int port() { QTcpServer s; return s.listen(QHostAddress::LocalHost, 0) ? s.serverPort() : 0; }
    QJsonObject request(const QString &path, const QByteArray &method = "GET", const QJsonObject &body = {}) {
        QNetworkRequest req(QUrl(QStringLiteral("http://127.0.0.1:%1/api/v1").arg(apiPort) + path));
        req.setRawHeader("Authorization", "Bearer " + token);
        req.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        req.setTransferTimeout(10000);
        auto *reply = http.sendCustomRequest(req, method, method == "GET" ? QByteArray{} : QJsonDocument(body).toJson(QJsonDocument::Compact));
        QEventLoop loop;
        connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
        if (!reply->isFinished()) loop.exec();
        status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto result = QJsonDocument::fromJson(reply->readAll()).object();
        reply->deleteLater();
        return result;
    }
    bool startDaemon() {
        apiPort = port();
        daemonTail.clear();
        const QString executable = qEnvironmentVariable("FORWARDER_ACCEPTANCE_DAEMON", QStringLiteral(FORWARDER_EXECUTABLE));
        daemon.start(executable, {"--management-port", QString::number(apiPort), "--data-dir", directory.path(), "--web-root", qEnvironmentVariable("FORWARDER_ACCEPTANCE_WEB", QStringLiteral(FORWARDER_WEB_ROOT))});
        if (!daemon.waitForStarted(5000)) return false;
        QElapsedTimer timer; timer.start();
        while (timer.elapsed() < 10000 && daemon.state() != QProcess::NotRunning) {
            drainDaemon();
            if (daemonTail.contains("Management listening")) {
                QFile file(directory.filePath("management.token"));
                if (!file.open(QIODevice::ReadOnly)) return false;
                token = file.readAll().trimmed();
                return true;
            }
            QTest::qWait(10);
        }
        qWarning().noquote() << daemonTail;
        return false;
    }
    void sendRound(int round, quint8 quality = 0, bool spontaneous = true) {
        for (int i = 1; i <= 200; ++i) {
            PowerComm::Iec104::DataUpdate u;
            u.spontaneous = spontaneous;
            u.ioa = i; u.typeId = i <= 100 ? 1 : 13; u.quality = quality;
            u.value = i <= 100 ? QVariant(bool((i+round)%2)) : QVariant(float(double(round)*1000.0+i)/4.0f);
            QElapsedTimer deadline; deadline.start();
            bool accepted=false;
            while(!accepted && deadline.elapsed()<3000) {
                const quint64 id=source.requestPointUpdate(u); QVERIFY(id!=0);
                QElapsedTimer completion; completion.start();
                while(!sourceResults.contains(id) && completion.elapsed()<1000) QTest::qWait(1);
                QVERIFY(sourceResults.contains(id));
                accepted=sourceResults.take(id);
                if(!accepted) QTest::qWait(10);
            }
            QVERIFY2(accepted,"Source simulator could not submit point within 3 seconds");
        }
    }
    QJsonObject evidence() {
        QJsonObject process;
        QFile proc(QStringLiteral("/proc/%1/status").arg(daemon.processId()));
        if (proc.open(QIODevice::ReadOnly)) {
            const auto text=QString::fromUtf8(proc.readAll());
            for (const auto &key : {QStringLiteral("VmRSS"), QStringLiteral("Threads")}) {
                const auto match=QRegularExpression("(?:^|\\n)"+key+":\\s+(\\d+)").match(text);
                if (match.hasMatch()) process.insert(key=="VmRSS"?"rssKiB":"threads",match.captured(1));
            }
        }
        maximumRssKiB=qMax(maximumRssKiB,process.value("rssKiB").toString().toLongLong());
        qint64 bytes=0;
        for (const auto &file:QDir(directory.path()).entryInfoList({"*.db","*.db-wal","*.db-shm"},QDir::Files)) bytes+=file.size();
        return {{"time",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
            {"continuousSeconds",double(continuous.elapsed())/1000.0},{"completedRounds",completedRounds},
            {"worst200PointRoundMs",worstRoundMs},{"receivedSamples",QString::number(samples)},
            {"continuityVerified",continuityVerified},{"maximumVerificationGapMs",maximumVerificationGapMs},
            {"verificationGapLimitMs",verificationGapLimitMs},
            {"process",process},{"maximumRssKiB",QString::number(maximumRssKiB)},
            {"sqliteFilesBytes",QString::number(bytes)},
            {"runtimeMetrics",request("/metrics").value("data")},
            {"forwardQueue",request("/forward-queue").value("data")}};
    }
    bool matches(int round, quint8 quality = 0) const {
        if (values.size() != 200) return false;
        for (int i=1; i<=200; ++i) {
            const auto v = values.value(1000+i);
            if (v.commonAddress != 1 || v.quality != quality || v.typeId != (i<=100 ? 1 : 13)) return false;
            if (i<=100 ? v.singlePoint != bool((i+round)%2) : v.measurement != double(float(double(round)*1000.0+i)/4.0f)) return false;
        }
        return true;
    }
private slots:
    void initTestCase() {
        QLoggingCategory::setFilterRules("powercomm.comm.packet.*=false");
        auto environment=QProcessEnvironment::systemEnvironment();
        environment.insert("QT_LOGGING_RULES","powercomm.comm.packet.*=false");
        daemon.setProcessEnvironment(environment);
        connect(&daemon, &QProcess::readyReadStandardOutput, this, &Iec104Acceptance::drainDaemon);
        connect(&daemon, &QProcess::readyReadStandardError, this, &Iec104Acceptance::drainDaemon);
        connect(&source,&Iec104Server::pointUpdateFinished,this,[this](quint64 id,const PowerComm::Error &error){sourceResults.insert(id,!error);});
        QVERIFY(directory.isValid()); sourcePort=port(); outputPort=port();
        while (outputPort==sourcePort) outputPort=port();
        QVERIFY(sourcePort>0 && outputPort>0);
        connect(&observer, &Iec104Client::pointSampleReceived, this, [this](const auto &v){ values.insert(v.ioa, v); ++samples; });
        observer.setAutoReconnect(true); observer.setReconnectIntervalMs(100);
        source.start("127.0.0.1",sourcePort,1);
        QTRY_VERIFY_WITH_TIMEOUT(source.isRunning(),5000);
        sendRound(0,0,false);
        QVERIFY(startDaemon());
    }
    void patrolUdpPointForwarding() {
        QProcess receiver;
        receiver.start(QStringLiteral("python3"), {QStringLiteral("-u"), QStringLiteral(PATROL_RECEIVER_SCRIPT),
                                                   QStringLiteral("--port"), QStringLiteral("0")});
        QVERIFY(receiver.waitForStarted(5000));
        QVERIFY(receiver.waitForReadyRead(5000));
        const auto ready=QJsonDocument::fromJson(receiver.readLine()).object();
        QCOMPARE(ready.value("status").toString(),QStringLiteral("listening"));
        const int udpPort=ready.value("port").toInt();
        QVERIFY(udpPort>0);
        auto config=request("/config").value("data").toObject(); QCOMPARE(status,200);
        const QString csv=QStringLiteral("id,name,type,inputIoa,monitorIndex\ns1,开关,1,1,10\na1,电压,13,101,11\n");
        const auto preview=request("/config/iec104-preview","POST",{{"remoteAddress","127.0.0.1"},{"remotePort",sourcePort},
            {"remoteCommonAddress",1},{"udpForward",true},{"udpRemoteAddress","127.0.0.1"},
            {"udpRemotePort",udpPort},{"stationId",1},{"pointsCsv",csv}}).value("data").toObject();
        QCOMPARE(status,200); QCOMPARE(preview.value("pointCount").toInt(),2);
        config=request("/config/draft","PUT",{{"expectedRevision",config.value("draftRevision")},{"project",preview.value("project")}}).value("data").toObject();
        QCOMPARE(status,200);
        const auto revision=config.value("draftRevision");
        request("/config/validate","POST",{{"revision",revision}}); QCOMPARE(status,200);
        QVERIFY(!receiver.waitForReadyRead(100)); // Draft save and validation do not send.
        const auto job=request("/config/apply","POST",{{"revision",revision},{"expectedActiveRevision",QJsonValue(QJsonValue::Null)}}).value("data").toObject();
        QCOMPARE(status,202);
        QTRY_COMPARE_WITH_TIMEOUT(request("/operations/"+job.value("operationId").toString()).value("data").toObject().value("state").toString(),QStringLiteral("succeeded"),15000);
        sendRound(1);
        QByteArray buffered;
        bool gotStatus=false,gotAnalog=false;
        QElapsedTimer timer; timer.start();
        while(timer.elapsed()<15000 && (!gotStatus || !gotAnalog)) {
            QTest::qWait(20);
            buffered+=receiver.readAllStandardOutput();
            while(buffered.contains('\n')) {
                const int end=buffered.indexOf('\n');
                const auto row=QJsonDocument::fromJson(buffered.left(end)).object(); buffered.remove(0,end+1);
                if(row.value("status").toString()!=QStringLiteral("received") || row.value("station").toInt()!=1) continue;
                if(row.value("monitor").toInt()==10 && row.value("type").toString()==QStringLiteral("status") && row.value("value").toString()==QStringLiteral("分")) gotStatus=true;
                if(row.value("monitor").toInt()==11 && row.value("type").toString()==QStringLiteral("analog") && row.value("value").toString()==QStringLiteral("275.250000")) gotAnalog=true;
            }
        }
        QVERIFY2(gotStatus,"模拟巡视主机未收到 104 遥信变化");
        QVERIFY2(gotAnalog,"模拟巡视主机未收到 104 遥测变化");
        receiver.terminate(); QVERIFY(receiver.waitForFinished(5000));
    }
    void twoChannelsTwoHundredPoints() {
        sendRound(0,0,false); // The preceding UDP test changed two source values.
        auto config=request("/config").value("data").toObject(); QCOMPARE(status,200);
        QString csv="id,name,type,inputIoa,outputIoa\n";
        for(int i=1;i<=200;++i) csv+=QStringLiteral("p%1,point %1,%2,%1,%3\n").arg(i).arg(i<=100?1:13).arg(1000+i);
        const auto preview=request("/config/iec104-preview","POST",{{"remoteAddress","127.0.0.1"},{"remotePort",sourcePort},
            {"remoteCommonAddress",1},{"listenAddress","127.0.0.1"},{"listenPort",outputPort},{"localCommonAddress",1},{"pointsCsv",csv}}).value("data").toObject();
        QCOMPARE(status,200);QCOMPARE(preview.value("pointCount").toInt(),200);
        config=request("/config/draft","PUT",{{"expectedRevision",config.value("draftRevision")},{"project",preview.value("project")}}).value("data").toObject(); QCOMPARE(status,200);
        const auto revision=config.value("draftRevision");
        request("/config/validate","POST",{{"revision",revision}}); QCOMPARE(status,200);
        const auto job=request("/config/apply","POST",{{"revision",revision},{"expectedActiveRevision",config.value("activeRevision")}}).value("data").toObject(); QCOMPARE(status,202);
        QTRY_COMPARE_WITH_TIMEOUT(request("/operations/"+job.value("operationId").toString()).value("data").toObject().value("state").toString(),QStringLiteral("succeeded"),15000);
        observer.connectTo("127.0.0.1",outputPort);
        QTRY_VERIFY_WITH_TIMEOUT(observer.isConnected(),5000);
        observer.sendGeneralInterrogation();
        QTRY_VERIFY_WITH_TIMEOUT(matches(0),10000);
        const auto pointPage=request("/points?limit=100").value("data").toObject();
        QCOMPARE(pointPage.value("total").toInt(),200);
        QCOMPARE(pointPage.value("items").toArray().size(),100);
        for(const auto &point:pointPage.value("items").toArray()) {
            const auto current=point.toObject().value("current").toObject();
            QVERIFY(current.value("value").isBool());
            QCOMPARE(current.value("quality").toObject().value("validity").toString(),QStringLiteral("good"));
            QVERIFY(!current.value("receiveTime").toString().isEmpty());
        }
        const int minimumRounds=qMax(5,qEnvironmentVariableIntValue("FORWARDER_ACCEPTANCE_ROUNDS"));
        const int duration=qEnvironmentVariableIntValue("FORWARDER_ACCEPTANCE_DURATION_SECONDS");
        const int cadence=qMax(100,qEnvironmentVariableIntValue("FORWARDER_ACCEPTANCE_INTERVAL_MS"));
        QVERIFY(duration>=0 && duration<=604800);
        // Includes round verification and the two bounded HTTP evidence reads.
        verificationGapLimitMs = qint64(cadence) + 30000;
        const qint64 continuousPid = daemon.processId();
        qint64 lastVerifiedAtMs = 0;
        continuous.start();qint64 nextEvidence=0;
        while (completedRounds<minimumRounds || continuous.elapsed()<qint64(duration)*1000) {
            const int round=++completedRounds;
            QElapsedTimer timer; timer.start(); sendRound(round);
            QTRY_VERIFY_WITH_TIMEOUT(matches(round),10000);
            const qint64 verifiedAt = continuous.elapsed();
            maximumVerificationGapMs = qMax(maximumVerificationGapMs, verifiedAt - lastVerifiedAtMs);
            QVERIFY2(maximumVerificationGapMs <= verificationGapLimitMs,
                "Continuous workload lost its bounded verification cadence");
            QVERIFY(daemon.state() == QProcess::Running && daemon.processId() == continuousPid);
            lastVerifiedAtMs = verifiedAt;
            worstRoundMs=qMax(worstRoundMs,timer.elapsed());
            if (duration && continuous.elapsed()>=nextEvidence) {
                qInfo().noquote()<<"SOAK_SAMPLE"<<QJsonDocument(evidence()).toJson(QJsonDocument::Compact);
                nextEvidence=continuous.elapsed()+60000;
            }
            if (duration && timer.elapsed()<cadence) QTest::qWait(int(cadence-timer.elapsed()));
            // Check even the final wait: a long pause must not finish the soak successfully.
            maximumVerificationGapMs = qMax(maximumVerificationGapMs, continuous.elapsed() - lastVerifiedAtMs);
            QVERIFY2(maximumVerificationGapMs <= verificationGapLimitMs,
                "Continuous workload was paused beyond its allowed verification gap");
            QVERIFY(daemon.state() == QProcess::Running && daemon.processId() == continuousPid);
        }
        continuityVerified = true;
        const double continuousSeconds=double(continuous.elapsed())/1000.0;
        const auto finalEvidence=evidence();
        if (duration) qInfo().noquote()<<"SOAK_SAMPLE"<<QJsonDocument(finalEvidence).toJson(QJsonDocument::Compact);
        const int rounds=completedRounds;
        sendRound(rounds+1,0x40);
        QTRY_VERIFY_WITH_TIMEOUT(matches(rounds+1,0x40),10000);
        source.stop(); QTRY_VERIFY_WITH_TIMEOUT(!source.isRunning(),5000);
        QTRY_COMPARE_WITH_TIMEOUT(request("/system").value("data").toObject().value("runtimeState").toString(),QStringLiteral("degraded"),5000);
        source.start("127.0.0.1",sourcePort,1); QTRY_VERIFY_WITH_TIMEOUT(source.isRunning(),5000);
        { QElapsedTimer recovery; recovery.start(); while(recovery.elapsed()<15000 && request("/system").value("data").toObject().value("runtimeState").toString()!="running") QTest::qWait(50); if(request("/system").value("data").toObject().value("runtimeState").toString()!="running") qWarning()<<"RECOVERY FAILURE"<<request("/diagnostics"); QCOMPARE(request("/system").value("data").toObject().value("runtimeState").toString(),QStringLiteral("running")); }
        sendRound(rounds+2); QTRY_VERIFY_WITH_TIMEOUT(matches(rounds+2),10000);
        observer.disconnect(); QTRY_VERIFY_WITH_TIMEOUT(!observer.isConnected(),5000);
        sendRound(rounds+3); QTest::qWait(300);
        values.clear(); observer.connectTo("127.0.0.1",outputPort); QTRY_VERIFY_WITH_TIMEOUT(observer.isConnected(),5000);
        observer.sendGeneralInterrogation(); QTRY_VERIFY_WITH_TIMEOUT(matches(rounds+3),10000);
        daemon.kill(); QVERIFY(daemon.waitForFinished(5000));
        values.clear(); QVERIFY(startDaemon());
        { QElapsedTimer recovery; recovery.start(); while(recovery.elapsed()<15000 && request("/system").value("data").toObject().value("runtimeState").toString()!="running") QTest::qWait(50); if(request("/system").value("data").toObject().value("runtimeState").toString()!="running") qWarning()<<"RECOVERY FAILURE"<<request("/diagnostics"); QCOMPARE(request("/system").value("data").toObject().value("runtimeState").toString(),QStringLiteral("running")); }
        QCOMPARE(request("/config").value("data").toObject().value("activeRevision"),revision);
        QTRY_VERIFY_WITH_TIMEOUT(observer.isConnected(),10000);
        observer.sendGeneralInterrogation(); QTRY_VERIFY_WITH_TIMEOUT(matches(rounds+3),10000);
        const auto channels=request("/channels").value("data").toObject().value("items").toArray();
        QCOMPARE(channels.size(),2);
        for(const auto &channel:channels) {
            const auto stats=channel.toObject().value("statistics").toObject();
            QCOMPARE(stats.value("failedRequests").toString(),QStringLiteral("0"));
            QCOMPARE(stats.value("timedOutRequests").toString(),QStringLiteral("0"));
        }
        qInfo().noquote()<<"ACCEPTANCE"<<QJsonDocument(QJsonObject{{"channels",2},{"points",200},{"rounds",rounds},{"requestedDurationSeconds",duration},{"continuousSeconds",continuousSeconds},{"roundIntervalMs",cadence},{"continuityVerified",continuityVerified},{"maximumVerificationGapMs",maximumVerificationGapMs},{"verificationGapLimitMs",verificationGapLimitMs},{"evidence",finalEvidence},{"physicalIed",false},{"physicalPowerCut",false},{"osReboot",false},{"receivedSamples",QString::number(samples)},{"worst200PointRoundMs",worstRoundMs},{"sourceReconnect",true},{"targetReconnect",true},{"processCrashRecovery",true}}).toJson(QJsonDocument::Compact);
    }
    void cleanupTestCase() {
        drainDaemon();
        qInfo().noquote()<<"DAEMON DIAGNOSTICS"<<daemonTail.right(4000);
        observer.disconnect(); source.stop();
        if(daemon.state()!=QProcess::NotRunning){daemon.terminate(); if(!daemon.waitForFinished(15000)){daemon.kill();daemon.waitForFinished(5000);QFAIL("Graceful shutdown exceeded 15 seconds");} QCOMPARE(daemon.exitCode(),0);}
    }
};
QTEST_GUILESS_MAIN(Iec104Acceptance)
#include "iec104_acceptance.moc"
