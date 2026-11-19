#include "infrastructure/repositories/LocalForwardConfigStore.h"
#include "application/LocalForwardConfigActivation.h"
#include "application/LocalForwardConfigBackup.h"

#include <QDir>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUuid>
#include <QtEndian>
#include <zlib.h>
#include <QtTest>

using Store = PowerCommForwarder::LocalForwardConfigStore;

namespace {
QJsonObject sample() {
    return {{"schemaVersion", 1},
        {"channels", QJsonArray{QJsonObject{{"id", "c1"}, {"name", "采集"}, {"protocol", "iec104"}, {"address", "127.0.0.1"}, {"port", 2404}}}},
        {"points", QJsonArray{QJsonObject{{"id", "p1"}, {"channelId", "c1"}, {"name", "点一"}, {"type", "single_point"}, {"address", 1}}}},
        {"destinations", QJsonArray{QJsonObject{{"id", "d1"}, {"address", "127.0.0.1"}, {"port", 2405}}}},
        {"mappings", QJsonArray{QJsonObject{{"id", "m1"}, {"pointId", "p1"}, {"destinationId", "d1"}, {"address", 10}}}}};
}
class Connection {
public:
    explicit Connection(const QString &directory) : name(QUuid::createUuid().toString()) {
        db = QSqlDatabase::addDatabase("QSQLITE", name);
        db.setDatabaseName(QDir(directory).filePath("forward-config.sqlite"));
    }
    ~Connection() { db.close(); db = {}; QSqlDatabase::removeDatabase(name); }
    QString name; QSqlDatabase db;
};
}

class LocalForwardConfigTests final : public QObject {
    Q_OBJECT
private slots:
    void draftsPersistWithoutChangingRunningConfiguration() {
        QTemporaryDir dir; QString error; const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces);
        {
            Store store(dir.path()); QVERIFY2(store.open(&error),qPrintable(error));
            QVERIFY(store.saveDraft(id,sample(),0).ok());
            QCOMPARE(store.read().snapshot.generation,0);
            QVERIFY(store.read().snapshot.configuration["points"].toArray().isEmpty());
            QCOMPARE(store.readDraft(id).draft.state,QString("draft"));
        }
        Store reopened(dir.path()); QVERIFY2(reopened.open(&error),qPrintable(error));
        QCOMPARE(reopened.readDraft(id).draft.candidate.configuration,sample());
        QCOMPARE(reopened.read().snapshot.generation,0);
    }
    void migratesV1WithoutChangingExistingConfiguration() {
        QTemporaryDir dir; QString error; QByteArray sha;
        { Store store(dir.path()); QVERIFY(store.open(&error)); sha=store.replace(sample(),0).snapshot.sha256; }
        { Connection old(dir.path()); QVERIFY(old.db.open()); QSqlQuery q(old.db);
          QVERIFY(q.exec("DROP TABLE configuration_drafts")); QVERIFY(q.exec("PRAGMA user_version=1")); }
        Store store(dir.path()); QVERIFY2(store.open(&error),qPrintable(error));
        QCOMPARE(store.read().snapshot.generation,1); QCOMPARE(store.read().snapshot.sha256,sha);
        QVERIFY(store.saveDraft(QUuid::createUuid().toString(QUuid::WithoutBraces),sample(),1).ok());
    }
    void draftIdentityAndBaselineCannotBeReused() {
        QTemporaryDir dir; QString error; Store store(dir.path()); QVERIFY(store.open(&error));
        const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces);
        QVERIFY(store.saveDraft(id,sample(),0).ok()); QVERIFY(store.saveDraft(id,sample(),0).ok());
        auto other=sample(); other["mappings"]=QJsonArray{};
        QCOMPARE(store.saveDraft(id,other,0).error,QString("DRAFT_ID_REUSED"));
        QVERIFY(store.replace(other,0).ok());
        QCOMPARE(store.claimDraft(id).error,QString("GENERATION_CONFLICT"));
        QCOMPARE(store.readDraft(id).draft.state,QString("draft"));
    }
    void publicationReceiptCommitsAtomicallyAndCannotReplay() {
        QTemporaryDir dir; QString error; Store store(dir.path()); QVERIFY(store.open(&error));
        const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces);
        QVERIFY(store.saveDraft(id,sample(),0).ok());
        QCOMPARE(store.replace(sample(),0,id).status,Store::Status::Conflict);
        QVERIFY(store.claimDraft(id).ok());
        QCOMPARE(store.claimDraft(id).error,QString("DRAFT_ALREADY_DISPATCHED"));
        Connection injector(dir.path()); QVERIFY(injector.db.open()); QSqlQuery q(injector.db);
        QVERIFY(q.exec("CREATE TRIGGER fail_draft_commit BEFORE UPDATE OF generation ON metadata BEGIN SELECT RAISE(FAIL,'injected'); END"));
        QVERIFY(!store.replace(sample(),0,id).ok());
        QCOMPARE(store.read().snapshot.generation,0); QCOMPARE(store.readDraft(id).draft.state,QString("publishing"));
        QCOMPARE(store.readDraft(id).draft.publishedGeneration,-1);
        QVERIFY(q.exec("DROP TRIGGER fail_draft_commit"));
        QVERIFY(store.replace(sample(),0,id).ok());
        QCOMPARE(store.readDraft(id).draft.publishedGeneration,1); QCOMPARE(store.readDraft(id).draft.state,QString("published"));
        QVERIFY(!store.failDraft(id)); QVERIFY(!store.replace(sample(),1,id).ok());
        QCOMPARE(store.read().snapshot.generation,1);
    }
    void unchangedPublicationStillHasDurableReceipt() {
        QTemporaryDir dir; QString error; Store store(dir.path()); QVERIFY(store.open(&error)); QVERIFY(store.replace(sample(),0).ok());
        const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces);
        QVERIFY(store.saveDraft(id,sample(),1).ok()); QVERIFY(store.claimDraft(id).ok());
        QVERIFY(store.replace(sample(),1,id).ok());
        QCOMPARE(store.read().snapshot.generation,1); QCOMPARE(store.readDraft(id).draft.publishedGeneration,1);
    }
    void interruptedPublicationRemainsUnknownAfterReopen() {
        QTemporaryDir dir; QString error; const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces);
        { Store store(dir.path()); QVERIFY(store.open(&error)); QVERIFY(store.saveDraft(id,sample(),0).ok()); QVERIFY(store.claimDraft(id).ok()); }
        Store store(dir.path()); QVERIFY(store.open(&error));
        QCOMPARE(store.readDraft(id).draft.state,QString("publishing"));
        QVERIFY(!store.claimDraft(id).ok()); QCOMPARE(store.read().snapshot.generation,0);
    }
    void draftCapacityDoesNotEvictPendingWork() {
        QTemporaryDir dir; QString error; Store store(dir.path()); QVERIFY(store.open(&error)); QString first;
        for(int i=0;i<16;++i) { const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces); if(i==0)first=id; QVERIFY(store.saveDraft(id,sample(),0).ok()); }
        const auto next=QUuid::createUuid().toString(QUuid::WithoutBraces);
        QCOMPARE(store.saveDraft(next,sample(),0).error,QString("DRAFT_CAPACITY_EXCEEDED"));
        QVERIFY(store.failDraft(first)); QVERIFY(store.saveDraft(next,sample(),0).ok());
        QCOMPARE(store.readDraft(first).error,QString("DRAFT_NOT_FOUND"));
    }
    void draftTamperingIsRejected() {
        QTemporaryDir dir; QString error; Store store(dir.path()); QVERIFY(store.open(&error));
        const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces); QVERIFY(store.saveDraft(id,sample(),0).ok());
        Connection injector(dir.path()); QVERIFY(injector.db.open()); QSqlQuery q(injector.db);
        QVERIFY(q.exec("UPDATE configuration_drafts SET sha256='invalid'"));
        QCOMPARE(store.readDraft(id).error,QString("DRAFT_INTEGRITY_FAILED")); QVERIFY(!store.claimDraft(id).ok());
    }
    void roundTripConflictAndNoop() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); QString error;
        QByteArray hash;
        {
            Store store(dir.path()); QVERIFY2(store.open(&error), qPrintable(error));
            QCOMPARE(store.read().snapshot.generation, 0);
            auto saved = store.replace(sample(), 0); QVERIFY2(saved.ok(), qPrintable(saved.error));
            QCOMPARE(saved.snapshot.generation, 1); hash = saved.snapshot.sha256;
            QCOMPARE(store.replace(sample(), 1).snapshot.generation, 1);
            QCOMPARE(store.replace(sample(), 0).status, Store::Status::Conflict);
        }
        {
            Store store(dir.path()); QVERIFY2(store.open(&error), qPrintable(error));
            const auto snapshot = store.read(); QVERIFY(snapshot.ok());
            QCOMPARE(snapshot.snapshot.configuration, sample());
            QCOMPARE(snapshot.snapshot.generation, 1); QCOMPARE(snapshot.snapshot.sha256, hash);
        }
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files | QDir::NoDotAndDotDot), QStringList{"forward-config.sqlite"});
    }
    void invalidAndFailedWriteKeepOldConfiguration() {
        QTemporaryDir dir; Store store(dir.path()); QString error;
        QVERIFY2(store.open(&error), qPrintable(error)); QVERIFY(store.replace(sample(), 0).ok());
        auto invalid = sample(); auto points = invalid["points"].toArray(); auto point = points[0].toObject();
        point["channelId"] = "missing"; points[0] = point; invalid["points"] = points;
        QCOMPARE(store.replace(invalid, 1).status, Store::Status::Invalid);
        point["channelId"] = "c1"; point["rawFile"] = "should not persist"; points[0] = point; invalid["points"] = points;
        QCOMPARE(store.replace(invalid, 1).status, Store::Status::Invalid);
        Connection injector(dir.path()); QVERIFY(injector.db.open()); QSqlQuery q(injector.db);
        QVERIFY(q.exec("CREATE TRIGGER fail_points BEFORE INSERT ON points BEGIN SELECT RAISE(FAIL,'injected'); END"));
        auto changed = sample(); points = changed["points"].toArray(); point = points[0].toObject();
        point["name"] = "changed"; points[0] = point; changed["points"] = points;
        QCOMPARE(store.replace(changed, 1).status, Store::Status::Unavailable);
        const auto actual = store.read(); QVERIFY(actual.ok());
        QCOMPARE(actual.snapshot.generation, 1); QCOMPARE(actual.snapshot.configuration, sample());
    }
    void rejectsTamperedDatabaseAndUnsupportedVersion() {
        QTemporaryDir dir; QString error;
        { Store store(dir.path()); QVERIFY2(store.open(&error), qPrintable(error)); QVERIFY(store.replace(sample(), 0).ok()); }
        {
            Connection injector(dir.path()); QVERIFY(injector.db.open()); QSqlQuery q(injector.db);
            QVERIFY(q.exec("UPDATE channels SET data='{}'"));
        }
        { Store store(dir.path()); QVERIFY(!store.open(&error)); }
        {
            Connection injector(dir.path()); QVERIFY(injector.db.open()); QSqlQuery q(injector.db);
            QVERIFY(q.exec("PRAGMA user_version=99"));
        }
        { Store store(dir.path()); QVERIFY(!store.open(&error)); }
    }
    void refusesReadOnlyDatabaseWithoutChangingPermissions() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); QString error;
        { Store store(dir.path()); QVERIFY2(store.open(&error),qPrintable(error)); QVERIFY(store.replace(sample(),0).ok()); }
        const auto path=dir.filePath("forward-config.sqlite");
        QVERIFY(QFile::setPermissions(path,QFile::ReadOwner));
        { Store store(dir.path()); QVERIFY(!store.open(&error)); }
        QVERIFY(!(QFileInfo(path).permissions() & QFileDevice::WriteOwner));
        QVERIFY(QFile::setPermissions(path,QFile::ReadOwner|QFile::WriteOwner));
        { Store store(dir.path()); QVERIFY2(store.open(&error),qPrintable(error)); QCOMPARE(store.read().snapshot.configuration,sample()); }
    }
    void killedTransactionRecoversACompleteOldConfiguration() {
        QTemporaryDir dir; QVERIFY(dir.isValid()); QString error;
        { Store initial(dir.path()); QVERIFY2(initial.open(&error),qPrintable(error)); }
        QProcess process; process.start(QStringLiteral(LOCAL_CONFIG_CRASH_FIXTURE),{dir.path()});
        QVERIFY(process.waitForStarted(5000));
        QVERIFY(process.waitForReadyRead(10000)); QCOMPARE(process.readLine(),QByteArray("ready\n"));
        const QString wal=dir.filePath("forward-config.sqlite-wal"); QElapsedTimer deadline; deadline.start();
        while (process.state()!=QProcess::NotRunning && QFileInfo(wal).size()<=32 && deadline.elapsed()<15000) QTest::qWait(2);
        QVERIFY2(process.state()!=QProcess::NotRunning && QFileInfo(wal).size()>32,"did not observe an in-flight WAL write");
        process.kill(); QVERIFY(process.waitForFinished(5000));
        Store recovered(dir.path()); QVERIFY2(recovered.open(&error),qPrintable(error));
        const auto result=recovered.read(); QVERIFY2(result.ok(),qPrintable(result.error));
        QCOMPARE(result.snapshot.generation,0); QVERIFY(result.snapshot.configuration["points"].toArray().isEmpty());
        QVERIFY(result.snapshot.configuration["channels"].toArray().isEmpty());
    }
    void activationPreservesCommittedState() {
        using Activation = PowerCommForwarder::LocalForwardConfigActivation;
        QTemporaryDir dir; QString error; Store store(dir.path()); QVERIFY2(store.open(&error), qPrintable(error));
        bool stopOk = true, startOk = true, prepareOk = true; int stops = 0, starts = 0;
        Activation activation(store, {
            [&](const auto &, QString *e) { if (!prepareOk) *e = "bad model"; return prepareOk; },
            [&](QString *e) { ++stops; if (!stopOk) *e = "stop failed"; return stopOk; },
            [&](const auto &, QString *e) { ++starts; if (!startOk) *e = "port busy"; return startOk; }
        });
        QCOMPARE(activation.startSaved().state, Activation::State::Running);
        prepareOk = false;
        QCOMPARE(activation.apply(sample(), 0).status, Store::Status::Invalid);
        QCOMPARE(stops, 0); QCOMPARE(store.read().snapshot.generation, 0);
        prepareOk = true; startOk = false;
        const auto saved = activation.apply(sample(), 0);
        QCOMPARE(saved.status, Store::Status::Ok); QCOMPARE(saved.state, Activation::State::SavedNotRunning);
        QCOMPARE(saved.error, QString("port busy")); QCOMPARE(store.read().snapshot.generation, 1);
        const int earlierStarts = starts;
        QCOMPARE(activation.apply(sample(), 1).state, Activation::State::SavedNotRunning);
        QCOMPARE(starts, earlierStarts);
        startOk = true; QCOMPARE(activation.startSaved().state, Activation::State::Running);
        stopOk = false;
        auto changed = sample(); auto channels = changed["channels"].toArray(); auto channel = channels[0].toObject();
        channel["name"] = "changed"; channels[0] = channel; changed["channels"] = channels;
        QCOMPARE(activation.apply(changed, 1).state, Activation::State::RuntimeUnknown);
        QCOMPARE(store.read().snapshot.configuration, sample());
    }
    void activationRestoresOldRuntimeAfterDatabaseFailure() {
        using Activation = PowerCommForwarder::LocalForwardConfigActivation;
        QTemporaryDir dir; QString error; Store store(dir.path()); QVERIFY2(store.open(&error), qPrintable(error));
        QVERIFY(store.replace(sample(), 0).ok());
        QList<qint64> started; int stops = 0;
        Activation activation(store, {
            [](const auto &, QString *) { return true; },
            [&](QString *) { ++stops; return true; },
            [&](const auto &snapshot, QString *) { started.append(snapshot.generation); return true; }
        });
        QCOMPARE(activation.startSaved().state, Activation::State::Running);
        Connection injector(dir.path()); QVERIFY(injector.db.open()); QSqlQuery q(injector.db);
        QVERIFY(q.exec("CREATE TRIGGER fail_points BEFORE INSERT ON points BEGIN SELECT RAISE(FAIL,'injected'); END"));
        auto changed = sample(); auto channels = changed["channels"].toArray(); auto channel = channels[0].toObject();
        channel["name"] = "changed"; channels[0] = channel; changed["channels"] = channels;
        const auto result = activation.apply(changed, 1);
        QCOMPARE(result.status, Store::Status::Unavailable); QCOMPARE(result.state, Activation::State::Running);
        QCOMPARE(stops, 1); QCOMPARE(started, QList<qint64>({1, 1}));
        QCOMPARE(store.read().snapshot.configuration, sample());
    }
    void fiftyThousandPointsRoundTrip() {
        QTemporaryDir dir; QString error; Store store(dir.path()); QVERIFY2(store.open(&error), qPrintable(error));
        auto config = sample(); QJsonArray points;
        for (int i = 0; i < 50000; ++i)
            points.append(QJsonObject{{"id", QString("p%1").arg(i, 5, 10, QLatin1Char('0'))},
                {"channelId", "c1"}, {"name", QString("点%1").arg(i)}, {"type", "single_point"}, {"address", i}});
        config["points"] = points; config["mappings"] = QJsonArray{};
        QElapsedTimer timer; timer.start(); const auto saved = store.replace(config, 0);
        QVERIFY2(saved.ok(), qPrintable(saved.error)); const auto savedMs = timer.elapsed();
        timer.restart(); const auto read = store.read(); const auto readMs = timer.elapsed();
        QVERIFY(read.ok()); QCOMPARE(read.snapshot.configuration["points"].toArray().size(), 50000);
        QCOMPARE(read.snapshot.sha256, saved.snapshot.sha256);
        qInfo("50000-point local config: save=%lldms read=%lldms", savedMs, readMs);
        timer.restart(); const auto backup = PowerCommForwarder::LocalForwardConfigBackup::write(read.snapshot);
        QVERIFY2(backup.ok(), qPrintable(backup.error));
        const auto imported = PowerCommForwarder::LocalForwardConfigBackup::read(backup.archive);
        QVERIFY2(imported.ok(), qPrintable(imported.error)); QCOMPARE(imported.sha256, read.snapshot.sha256);
        qInfo("50000-point local backup: archive=%lld bytes write+read=%lldms", backup.archive.size(), timer.elapsed());
    }
    void backupValidatesEntireArchive() {
        using Backup = PowerCommForwarder::LocalForwardConfigBackup;
        QTemporaryDir dir; QString error; Store store(dir.path()); QVERIFY2(store.open(&error), qPrintable(error));
        const auto saved = store.replace(sample(), 0); QVERIFY(saved.ok());
        const auto exported = Backup::write(saved.snapshot); QVERIFY2(exported.ok(), qPrintable(exported.error));
        const auto imported = Backup::read(exported.archive); QVERIFY2(imported.ok(), qPrintable(imported.error));
        QCOMPARE(imported.configuration, sample()); QCOMPARE(imported.sha256, saved.snapshot.sha256);
        auto damaged = exported.archive; damaged[damaged.size() / 2] ^= 1;
        QVERIFY(!Backup::read(damaged).ok());
        QVERIFY(!Backup::read(QByteArrayView(exported.archive).first(exported.archive.size() - 1)).ok());
        damaged = exported.archive; damaged.append('x'); QVERIFY(!Backup::read(damaged).ok());
        auto forged = saved.snapshot; forged.sha256[0] = 'x'; QVERIFY(!Backup::write(forged).ok());
        auto unknown=exported.archive;
        const auto marker=unknown.indexOf("\"version\":1"); QVERIFY(marker>0);
        unknown[marker+10]='2';
        const auto nameLength=qFromLittleEndian<quint16>(unknown.constData()+26);
        const auto manifestSize=qFromLittleEndian<quint32>(unknown.constData()+22);
        const auto dataOffset=30+nameLength;
        const auto crc=quint32(crc32(0,reinterpret_cast<const Bytef *>(unknown.constData()+dataOffset),manifestSize));
        qToLittleEndian(crc,unknown.data()+14);
        const auto centralName=unknown.indexOf("manifest.json",dataOffset+manifestSize); QVERIFY(centralName>=46);
        qToLittleEndian(crc,unknown.data()+centralName-46+16);
        QCOMPARE(Backup::read(unknown).error,QString("unsupported manifest"));
        QVERIFY(!Backup::read(QByteArray(Backup::MaximumArchiveBytes+1,'x')).ok());
        const QString unzip = QStandardPaths::findExecutable("unzip");
        if (!unzip.isEmpty()) {
            QFile file(dir.filePath("export.zip")); QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(exported.archive), exported.archive.size()); file.close();
            QProcess process; process.start(unzip, {"-t", file.fileName()});
            QVERIFY(process.waitForFinished(10000)); QCOMPARE(process.exitCode(), 0);
        }
    }
    void fiftyThousandPointsAndMappingsBackupRestore() {
        using Backup=PowerCommForwarder::LocalForwardConfigBackup;
        QTemporaryDir firstDir, secondDir; QVERIFY(firstDir.isValid()); QVERIFY(secondDir.isValid());
        QString error; Store first(firstDir.path()), second(secondDir.path());
        QVERIFY2(first.open(&error),qPrintable(error)); QVERIFY2(second.open(&error),qPrintable(error));
        auto config=sample(); QJsonArray points, mappings;
        for (int i=0;i<50000;++i) {
            const auto id=QString("p%1").arg(i,5,10,QLatin1Char('0'));
            points.append(QJsonObject{{"id",id},{"channelId","c1"},{"name",id},{"type","single_point"},{"address",i}});
            mappings.append(QJsonObject{{"id",QString("m%1").arg(i,5,10,QLatin1Char('0'))},
                {"pointId",id},{"destinationId","d1"},{"address",i}});
        }
        config["points"]=points; config["mappings"]=mappings;
        QElapsedTimer timer; timer.start(); const auto saved=first.replace(config,0);
        QVERIFY2(saved.ok(),qPrintable(saved.error)); const auto savedMs=timer.elapsed();
        timer.restart(); const auto archive=Backup::write(saved.snapshot); QVERIFY2(archive.ok(),qPrintable(archive.error));
        const auto decoded=Backup::read(archive.archive); QVERIFY2(decoded.ok(),qPrintable(decoded.error));
        const auto zipMs=timer.elapsed(); timer.restart(); const auto restored=second.replace(decoded.configuration,0);
        QVERIFY2(restored.ok(),qPrintable(restored.error));
        const auto checked=second.read(); QVERIFY2(checked.ok(),qPrintable(checked.error));
        QCOMPARE(checked.snapshot.configuration,saved.snapshot.configuration); QCOMPARE(checked.snapshot.sha256,saved.snapshot.sha256);
        qInfo("50000 points and mappings: save=%lldms zip-write-read=%lldms restore-read=%lldms archive=%lld bytes",
            savedMs,zipMs,timer.elapsed(),archive.archive.size());
    }
};
QTEST_GUILESS_MAIN(LocalForwardConfigTests)
#include "local_forward_config_tests.moc"
