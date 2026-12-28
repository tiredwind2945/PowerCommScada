// Isolated single-stream benchmark. Only tests/acceptance/run_recovery_observations_mysql.py
// --append-benchmark supplies the dedicated database and result file.
#include "../../server/persistence/adapters/mysql/src/infrastructure/RecoveryObservationStoragePrivate.h"
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QSaveFile>
#include <QScopeGuard>
#include <vector>

namespace raw_append_benchmark {
constexpr int Groups=160, GroupRows=2048, WindowGroups=16;
constexpr int Windows=Groups/WindowGroups, WindowRows=WindowGroups*GroupRows, Rows=Groups*GroupRows;
static_assert(Groups%WindowGroups==0 && GroupRows==2*R::MaximumBatchRecords);
const QString Stream=QStringLiteral("1597ad14-08e6-4c70-ae9b-ea21832c1883");

// Use fixed identities and a 4,080-point cycle to keep both the input bytes
// and their order reproducible. This measures storage, not the IEC104 parser.
QJsonObject record(quint64 n)
{
    static const QJsonObject ctx=[] {
        auto value=context();
        value["captureId"]="c1aadd75-f0c0-4ae7-9202-657fc7b17716";
        value["monotonicEpoch"]="1f2cc294-7a19-48bc-bce8-af1809d00b0b";
        return value;
    }();
    static const auto gap=input(1,true), sample=input(2);
    auto row=n==1 ? gap : sample;
    row["streamId"]=Stream;
    row["context"]=ctx;
    if (n==1) return row;
    const quint64 order=n-1, nanos=order*1000000000ULL/4080;
    const int slot=int((order-1)%4080)+1;
    const auto id=QString::number(slot).rightJustified(4,'0');
    row["sequence"]=QString::number(n);
    row["storeSequence"]=QString::number(order);
    row["monotonicNanos"]=QString::number(nanos);
    auto point=sample["point"].toObject();
    point["pointId"]="point-station-01-"+id;
    point["bindingId"]="binding-station-01-"+id;
    point["channelId"]="channel-iec104-1";
    point["sequence"]=QString::number(order);
    static const QJsonObject quality{{"validity","good"},{"freshness","fresh"},{"test",false},
        {"substituted",false},{"raw",QJsonObject{{"protocol","iec104"},{"bits","0"}}}};
    static const QJsonObject on{{"kind","singlePoint"},{"value",true}}, off{{"kind","singlePoint"},{"value",false}};
    point["quality"]=quality;
    if (slot>3072 && slot<4080)
        point["value"]=QJsonObject{{"kind","float64"},{"value",double(order%16384)/16.0}};
    else
        point["value"]=((order-1)/4080+slot)%2 ? on : off;
    point["receivedTime"]=QJsonObject{{"seconds",QString::number(1720000000ULL+nanos/1000000000ULL)},
                                      {"nanos",int(nanos%1000000000ULL)}};
    row["point"]=point;
    return row;
}

struct Fingerprint {
    QCryptographicHash digest{QCryptographicHash::Sha256};
    qint64 bytes=0;
    void append(const QByteArray &canonical) {
        // Unambiguous framing: decimal UTF-8 byte count, colon, canonical JSON.
        digest.addData(QByteArray::number(canonical.size())+':');
        digest.addData(canonical);
        bytes+=canonical.size();
    }
    QString hex() const { return QString::fromLatin1(digest.result().toHex()); }
};

using Counters=QMap<QString,qint64>;
std::optional<Counters> counters(QSqlDatabase &db)
{
    QSqlQuery query(db);
    if (!query.exec("SHOW GLOBAL STATUS WHERE Variable_name IN ('Innodb_os_log_written',"
                    "'Innodb_data_written','Innodb_log_waits','Innodb_buffer_pool_pages_flushed',"
                    "'Innodb_buffer_pool_wait_free')")) return std::nullopt;
    Counters result;
    while (query.next()) {
        bool ok=false;
        const auto value=query.value(1).toLongLong(&ok);
        if (!ok || value<0) return std::nullopt;
        result.insert(query.value(0).toString(),value);
    }
    if (query.lastError().isValid() || result.size()!=5) return std::nullopt;
    return result;
}
} // namespace raw_append_benchmark

void MySqlRecoveryObservationTests::sustainedRawAppend()
{
    using namespace raw_append_benchmark;
    auto config=monoConfig();
    const auto output=qEnvironmentVariable("POWERCOMMSCADA_TEST_APPEND_BENCHMARK_JSON");
    if (config.databaseName!="powercommscada_recovery_observations_append_benchmark"
        || output.isEmpty() || qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION")!=1)
        QSKIP("Use the dedicated disposable --append-benchmark runner");
    const auto migrations=loadMySqlMigrations();
    QVERIFY(migrations);
    MySqlMigrationOptions options;
    options.connection=config;
    options.connection.connectOptions="MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=5";
    options.actor="raw-append-benchmark";
    options.backupConfirmed=true;
    const auto migrated=MySqlMigrationRunner::apply(options,{},migrations.value());
    QVERIFY2(migrated,migrated?"":qPrintable(migrated.error().diagnosticCode));
    QCOMPARE(migrated.value().versionAfter,migrations.value().constLast().logicalVersion);
    const QString name="raw-append-benchmark-reader";
    const auto cleanup=qScopeGuard([&]{QSqlDatabase::removeDatabase(name);});
    auto reader=QSqlDatabase::addDatabase("QMYSQL",name);
    reader.setHostName(config.host);
    reader.setPort(config.port);
    reader.setDatabaseName(config.databaseName);
    QVERIFY(reader.open(config.username,{}));
    QSqlQuery sql(reader);
    QVERIFY(sql.exec("SELECT (SELECT COUNT(*) FROM recovery_observation_inputs),"
                     "(SELECT COUNT(*) FROM recovery_observation_streams)"));
    QVERIFY(sql.next());
    QCOMPARE(sql.value(0).toLongLong(),qint64(0));
    QCOMPARE(sql.value(1).toLongLong(),qint64(0));
    sql.finish();

    // Fixed bound: 160 validated groups. Reuse their immutable records for
    // verification instead of retaining a second copy of all canonical bytes.
    QElapsedTimer phase;
    phase.start();
    std::vector<R::ValidatedGroup> groups;
    groups.reserve(Groups);
    Fingerprint source;
    QJsonArray windows;
    for (int window=0;window<Windows;++window) {
        Fingerprint slice;
        for (int i=0;i<WindowGroups;++i) {
            QJsonArray rows;
            for (int offset=1;offset<=GroupRows;++offset) {
                const auto row=raw_append_benchmark::record(groups.size()*GroupRows+offset);
                const auto canonical=R::encode(row);
                source.append(canonical);
                slice.append(canonical);
                rows.append(row);
            }
            auto validated=validatedGroup(rows);
            QVERIFY(validated);
            QCOMPARE(validated->recordCount(),qsizetype(GroupRows));
            QCOMPARE(validated->frameCount(),qsizetype(2));
            groups.push_back(std::move(*validated));
        }
        windows.append(QJsonObject{{"firstSequence",window*WindowRows+1},
            {"lastSequence",(window+1)*WindowRows},{"sourceBytes",slice.bytes},{"sourceSha256",slice.hex()}});
    }
    const auto prepareNs=phase.nsecsElapsed();
    QVERIFY(source.bytes>=qint64(Rows)*755 && source.bytes<=qint64(Rows)*775);
    qInfo()<<"RAW_APPEND_PREPARED"<<Rows<<source.bytes<<source.hex();

    auto connected=MySqlRecoveryObservationRepository::connect(config,{});
    QVERIFY(connected);
    auto writer=connected.takeValue();
    auto previous=counters(reader);
    QVERIFY(previous);
    QString checkpoint;
    QJsonObject deltas;
    QElapsedTimer elapsed;
    elapsed.start();
    for (int window=0;window<Windows;++window) {
        phase.start();
        for (int i=0;i<WindowGroups;++i) {
            const int index=window*WindowGroups+i;
            const auto saved=writer->persistGroup(groups[index]);
            QVERIFY2(saved,saved?"":qPrintable(saved.error().diagnosticCode));
            QCOMPARE(saved.value().streamId,Stream);
            QCOMPARE(saved.value().nextSequence,quint64((index+1)*GroupRows+1));
            QCOMPARE(saved.value().rowVersion,quint64(index+2));
            QVERIFY(!saved.value().checkpointId.isEmpty());
            checkpoint=saved.value().checkpointId;
        }
        const auto windowNs=phase.nsecsElapsed();
        auto current=counters(reader);
        QVERIFY(current);
        QJsonObject delta;
        for (auto it=current->cbegin();it!=current->cend();++it) {
            QVERIFY(previous->contains(it.key()));
            const auto change=it.value()-previous->value(it.key());
            QVERIFY(change>=0);
            delta.insert(it.key(),change);
            deltas.insert(it.key(),deltas.value(it.key()).toInteger()+change);
        }
        previous=std::move(current);
        auto slice=windows.at(window).toObject();
        slice["elapsedNs"]=windowNs;
        slice["mysqlDelta"]=delta;
        windows[window]=slice;
        qInfo()<<"RAW_APPEND_WINDOW"<<window+1<<windowNs<<delta;
    }
    const auto appendNs=elapsed.nsecsElapsed();
    writer.reset();

    // Cross-check from fresh sessions after the timed writes. Query one
    // bounded page at a time. Count stored bytes independently of the codec.
    phase.start();
    auto reopened=MySqlRecoveryObservationRepository::connect(config,{});
    QVERIFY(reopened);
    const auto head=reopened.value()->stream(Stream);
    QVERIFY(head && head.value());
    const auto &stream=*head.value();
    QCOMPARE(stream.streamId,Stream);
    QCOMPARE(stream.context,groups.front().records().first().toObject().value("context").toObject());
    QCOMPARE(stream.recordSchemaVersion,1);
    QCOMPARE(stream.checkpointId,checkpoint);
    QCOMPARE(stream.nextSequence,quint64(Rows+1));
    QCOMPARE(stream.rowVersion,quint64(Groups+1));
    QCOMPARE(stream.lastStoreSequence,quint64(Rows-1));
    QCOMPARE(stream.lastMonotonicNanos,quint64(Rows-1)*1000000000ULL/4080);
    QVERIFY(!stream.captureClosed);
    QVERIFY(sql.exec("SELECT COUNT(*),SUM(OCTET_LENGTH(record_bytes)),SUM(payload_bytes),"
                     "COUNT(DISTINCT stream_id) FROM recovery_observation_inputs"));
    QVERIFY(sql.next());
    const auto storedCount=sql.value(0).toLongLong();
    const auto storedBytes=sql.value(1).toLongLong();
    QCOMPARE(storedCount,qint64(Rows));
    QCOMPARE(sql.value(2).toLongLong(),storedBytes);
    QCOMPARE(sql.value(3).toLongLong(),qint64(1));
    sql.finish();
    QVERIFY(sql.prepare("SELECT sequence,record_bytes,record_sha256,payload_bytes "
                        "FROM recovery_observation_inputs WHERE stream_id=? AND sequence>=CAST(? AS UNSIGNED) "
                        "AND sequence<CAST(? AS UNSIGNED) ORDER BY sequence"));
    const auto dictionary=observation_storage::streamDictionary(Stream,R::encode(stream.context));
    Fingerprint restored;
    qint64 physical=0;
    for (int window=0;window<Windows;++window) {
        Fingerprint verified;
        qint64 sliceBytes=0;
        for (int i=0;i<WindowGroups;++i) {
            const int index=window*WindowGroups+i;
            const auto &expected=groups[index].records();
            const int first=index*GroupRows+1;
            sql.bindValue(0,Stream);
            sql.bindValue(1,QString::number(first));
            sql.bindValue(2,QString::number(first+GroupRows));
            QVERIFY(sql.exec());
            for (int offset=0;offset<GroupRows;++offset) {
                QVERIFY(sql.next());
                QCOMPARE(sql.value(0).toInt(),first+offset);
                const auto stored=sql.value(1).toByteArray();
                QCOMPARE(sql.value(3).toLongLong(),qint64(stored.size()));
                const auto canonical=observation_storage::decode(stored,dictionary);
                QCOMPARE(canonical,R::encode(expected.at(offset).toObject()));
                QCOMPARE(sql.value(2).toByteArray(),QCryptographicHash::hash(canonical,QCryptographicHash::Sha256).toHex());
                sliceBytes+=stored.size();
                restored.append(canonical);
                verified.append(canonical);
            }
            QVERIFY(!sql.next() && !sql.lastError().isValid());
            sql.finish();
        }
        auto slice=windows.at(window).toObject();
        QCOMPARE(verified.hex(),slice.value("sourceSha256").toString());
        QCOMPARE(verified.bytes,slice.value("sourceBytes").toInteger());
        slice["storedBytes"]=sliceBytes;
        slice["verifiedSha256"]=verified.hex();
        physical+=sliceBytes;
        windows[window]=slice;
    }
    QCOMPARE(physical,storedBytes);
    QCOMPARE(restored.bytes,source.bytes);
    QCOMPARE(restored.hex(),source.hex());
    const QJsonObject report{{"schemaVersion",1},{"fixture","raw-schema1-4080-v1"},
        {"groups",Groups},{"groupRows",GroupRows},{"windowRows",WindowRows},{"windows",windows},
        {"sourceBytes",source.bytes},{"sourceSha256",source.hex()},{"verifiedSha256",restored.hex()},
        {"hashFraming","decimal-byte-length:canonical-json"},{"storedBytes",storedBytes},
        {"storedCount",storedCount},{"nextSequence",qint64(stream.nextSequence)},{"rowVersion",qint64(stream.rowVersion)},
        {"prepareNs",prepareNs},{"appendElapsedNs",appendNs},{"verificationNs",phase.nsecsElapsed()},
        {"mysqlDelta",deltas}};
    QSaveFile file(output);
    QVERIFY(file.open(QIODevice::WriteOnly));
    const auto json=QJsonDocument(report).toJson(QJsonDocument::Indented);
    QCOMPARE(file.write(json),qint64(json.size()));
    QVERIFY(file.commit());
}
