#include "powercommscada/history/HistoryRetention.h"
#include "powercommscada/history/HistorySample.h"
#include "powercommscada/history/HistoryTrendReducer.h"
#include "powercommscada/persistence/mysql/MySqlHistorySampleRepository.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/persistence/mysql/MySqlProjectRepository.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSysInfo>
#include <QTextStream>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <stdexcept>

#ifndef POWERCOMM_CAPACITY_BUILD_TYPE
#define POWERCOMM_CAPACITY_BUILD_TYPE "unspecified"
#endif

using namespace powercommscada;
using namespace persistence;
using namespace persistence::mysql;

namespace {
QString compilerVersion()
{
#if defined(__VERSION__)
    return QString::fromLatin1(__VERSION__);
#elif defined(_MSC_FULL_VER)
    return QStringLiteral("MSVC %1").arg(_MSC_FULL_VER);
#else
    return QStringLiteral("unreported");
#endif
}

void require(bool okay, const QString &message)
{
    if (!okay) throw std::runtime_error(message.toStdString());
}

QJsonObject status(QSqlDatabase &db)
{
    QSqlQuery query(db);
    require(query.exec(QStringLiteral("SHOW GLOBAL STATUS WHERE Variable_name IN "
        "('Com_select','Com_insert','Com_commit','Com_rollback','Bytes_received','Bytes_sent',"
        "'Innodb_data_fsyncs','Innodb_os_log_written','Innodb_rows_inserted')")),
        QStringLiteral("BENCHMARK_STATUS_UNAVAILABLE"));
    QJsonObject result;
    while (query.next()) result[query.value(0).toString()] = query.value(1).toString();
    return result;
}

QJsonObject difference(const QJsonObject &before, const QJsonObject &after)
{
    QJsonObject result;
    for (auto it = after.begin(); it != after.end(); ++it)
        result[it.key()] = QString::number(it.value().toString().toULongLong()
            - before.value(it.key()).toString().toULongLong());
    return result;
}

qint64 scalar(QSqlDatabase &db, const QString &sql)
{
    QSqlQuery query(db);
    require(query.exec(sql) && query.next(), QStringLiteral("BENCHMARK_SCALAR_FAILED"));
    return query.value(0).toLongLong();
}

history::HistorySample sample(quint64 sequence, const QString &stream, int point)
{
    history::HistorySample value;
    value.identity = {QStringLiteral("capacity-history"), QStringLiteral("node-capacity"),
        QStringLiteral("instance-capacity"), QStringLiteral("revision-capacity"), stream};
    value.sessionEpoch = 1;
    value.sequence = sequence;
    value.point.pointId = QStringLiteral("point-%1").arg(point);
    value.point.bindingId = QStringLiteral("binding-capacity");
    value.point.channelId = QStringLiteral("channel-capacity");
    value.point.sourceGeneration = 1;
    value.point.value = quint64{9007199254740993ULL + sequence};
    value.point.quality.validity = realtime::Validity::Good;
    value.point.quality.freshness = realtime::Freshness::Fresh;
    value.point.receivedTime = {1700000000 + qint64(sequence / 1000), quint32(sequence % 1000) * 1000000};
    value.point.sourceTime = realtime::SourceInstant{
        {value.point.receivedTime.seconds - 1, value.point.receivedTime.nanos},
        realtime::TimePrecision::Millisecond, true};
    return value;
}

double percentile(QVector<double> values, double quantile)
{
    std::sort(values.begin(), values.end());
    return values[std::max<qsizetype>(0, qsizetype(std::ceil(quantile * values.size())) - 1)];
}

QJsonObject measure(MySqlHistorySampleRepository &repository, QSqlDatabase &observer,
                    const QVector<QVector<history::HistorySample>> &batches,
                    const QString &operation, int batchSize, int pointCount, int repetition)
{
    const auto before = status(observer);
    const auto rowsBefore = scalar(observer, QStringLiteral("SELECT COUNT(*) FROM history_samples"));
    QVector<double> latencies;
    latencies.reserve(batches.size());
    QElapsedTimer total;
    total.start();
    qsizetype count = 0;
    for (const auto &batch : batches) {
        QElapsedTimer clock;
        clock.start();
        const auto result = repository.appendBatch(batch);
        const auto nanoseconds = clock.nsecsElapsed();
        require(bool(result), result ? QString{} : result.error().diagnosticCode);
        latencies.push_back(double(nanoseconds) / 1000000.0);
        count += batch.size();
    }
    const auto elapsed = total.nsecsElapsed();
    const auto rowsAfter = scalar(observer, QStringLiteral("SELECT COUNT(*) FROM history_samples"));
    const auto after = status(observer);
    const auto expected = operation == u"new" ? count : 0;
    require(rowsAfter - rowsBefore == expected, QStringLiteral("BENCHMARK_ROW_COUNT_MISMATCH"));
    QJsonArray batchLatencies;
    for (double latency : latencies) batchLatencies.append(latency);
    return {{"operation", operation}, {"batchSize", batchSize}, {"pointCount", pointCount},
        {"repetition", repetition}, {"samples", QString::number(count)},
        {"transactions", batches.size()}, {"elapsedNanoseconds", QString::number(elapsed)},
        {"samplesPerSecond", double(count) * 1000000000.0 / double(elapsed)},
        {"batchLatencyMilliseconds", QJsonObject{{"p50", percentile(latencies, .5)},
            {"p95", percentile(latencies, .95)}, {"p99", percentile(latencies, .99)}}},
        {"allBatchLatenciesMilliseconds", batchLatencies},
        {"rowsBefore", QString::number(rowsBefore)}, {"rowsAfter", QString::number(rowsAfter)},
        {"mysqlGlobalStatusDelta", difference(before, after)}};
}

QJsonObject correctness(MySqlHistorySampleRepository &repository, QSqlDatabase &db)
{
    auto original = sample(1, QStringLiteral("correctness"), 900);
    original.point.pointId = QStringLiteral("point-correctness-original");
    require(bool(repository.appendBatch({original})), QStringLiteral("CORRECTNESS_INITIAL_WRITE_FAILED"));
    auto changed = original;
    changed.point.value = quint64{1};
    auto pending = sample(2, QStringLiteral("correctness"), 900);
    pending.point.pointId = original.point.pointId;
    const auto rows = scalar(db, QStringLiteral("SELECT COUNT(*) FROM history_samples"));
    const auto conflict = repository.appendBatch({pending, changed});
    require(!conflict && conflict.error().code == DbErrorCode::Conflict,
        QStringLiteral("CORRECTNESS_CONFLICT_NOT_REJECTED"));
    require(scalar(db, QStringLiteral("SELECT COUNT(*) FROM history_samples")) == rows,
        QStringLiteral("CORRECTNESS_CONFLICT_NOT_ATOMIC"));
    require(bool(repository.appendBatch({original})), QStringLiteral("CORRECTNESS_REPLAY_FAILED"));
    const auto read = repository.query(u"capacity-history", u"point-correctness-original", {1699999999, 0}, {1700000100, 0}, 10);
    require(read && read.value().size() == 1, QStringLiteral("CORRECTNESS_QUERY_FAILED"));
    QByteArray encoded, roundtrip;
    require(history::HistorySampleCodec::encode(original, &encoded)
        && history::HistorySampleCodec::encode(read.value().first(), &roundtrip)
        && encoded == roundtrip, QStringLiteral("CORRECTNESS_TYPED_ROUNDTRIP_FAILED"));

    // Deliberately put the newer item first: checking only the first item for a
    // shared retention key would let the second item cross retainedFrom.
    history::HistoryRetentionHead head{{"capacity-history", "point-correctness-retained", "history"},
        false, 1095, 1, realtime::UtcInstant{1700000005, 0}};
    history::HistoryRetentionRecord record{"head", head.key.projectId, head.key.pointId,
        head.key.kind, {}, history::historyRetentionHeadJson(head)};
    QSqlQuery insert(db);
    require(insert.prepare(QStringLiteral("INSERT INTO history_retention_heads "
        "(project_id,point_id,kind,row_version,record_bytes) VALUES (?,?,?,1,?)")),
        QStringLiteral("CORRECTNESS_RETENTION_PREPARE_FAILED"));
    insert.addBindValue(head.key.projectId);
    insert.addBindValue(head.key.pointId);
    insert.addBindValue(head.key.kind);
    insert.addBindValue(history::encodeHistoryRetentionRecord(record));
    require(insert.exec(), QStringLiteral("CORRECTNESS_RETENTION_INSERT_FAILED"));
    auto newer = sample(6000, QStringLiteral("retention-check"), 901);
    auto older = sample(2000, QStringLiteral("retention-check"), 901);
    newer.point.pointId = head.key.pointId;
    older.point.pointId = head.key.pointId;
    const auto retained = repository.appendBatch({newer, older});
    require(!retained && retained.error().diagnosticCode == u"HISTORY_RETAINED_INPUT_GAP",
        QStringLiteral("CORRECTNESS_RETENTION_GAP_NOT_REJECTED"));
    require(scalar(db, QStringLiteral("SELECT COUNT(*) FROM history_samples")) == rows,
        QStringLiteral("CORRECTNESS_RETENTION_NOT_ATOMIC"));
    require(bool(repository.appendBatch({newer})), QStringLiteral("CORRECTNESS_NEWER_SAMPLE_REJECTED"));
    head.retainedFrom = realtime::UtcInstant{1700000007, 0};
    head.rowVersion = 2;
    record.payload = history::historyRetentionHeadJson(head);
    QSqlQuery update(db);
    require(update.prepare(QStringLiteral("UPDATE history_retention_heads SET row_version=2,record_bytes=? "
        "WHERE project_id='capacity-history' AND point_id='point-correctness-retained' AND kind='history'")),
        QStringLiteral("CORRECTNESS_RETENTION_UPDATE_PREPARE_FAILED"));
    update.addBindValue(history::encodeHistoryRetentionRecord(record));
    require(update.exec(), QStringLiteral("CORRECTNESS_RETENTION_UPDATE_FAILED"));
    const auto changedBoundary = repository.appendBatch({newer});
    require(!changedBoundary && changedBoundary.error().diagnosticCode == u"HISTORY_RETAINED_INPUT_GAP",
        QStringLiteral("CORRECTNESS_RETENTION_HEAD_CACHED_ACROSS_CALLS"));
    return {{"sameKeySameContentIdempotent", true}, {"sameKeyDifferentContentConflict", true},
        {"conflictingBatchRolledBack", true}, {"exactIntegerQualityAndDualTimestampRoundtrip", true},
        {"retentionChecksEarliestSampleInUnorderedBatch", true}, {"retentionRejectedBatchRolledBack", true},
        {"retentionHeadRecheckedAcrossCalls", true}};
}

QJsonObject queryTrend(const MySqlProbeConfig &config, MySqlHistorySampleRepository &writer,
                      QSqlDatabase &observer)
{
    constexpr int SampleCount = 32000, PageSize = 500, PageCount = 64;
    constexpr quint32 WindowSeconds = 3650U * 86400U, BucketSeconds = 31U * 86400U;
    constexpr qint64 StartSeconds = 1600000000;
    constexpr quint64 BaseValue = 9007199254740993ULL;
    const realtime::UtcInstant from{StartSeconds, 0}, through{StartSeconds + WindowSeconds, 0};
    const int bucketCount = (WindowSeconds + BucketSeconds - 1) / BucketSeconds;
    QVector<history::HistorySample> fixture;
    fixture.reserve(SampleCount);
    QVector<quint64> expectedCounts(bucketCount), expectedMinimum(bucketCount), expectedMaximum(bucketCount);
    qint64 payloadBytes = 0;
    for (int index = 0; index < SampleCount; ++index) {
        auto row = sample(quint64(index + 1), QStringLiteral("query-trend"), 0);
        row.point.pointId = QStringLiteral("point-query-trend");
        row.point.value = BaseValue + quint64((index * 37) % 101);
        row.point.receivedTime = {StartSeconds + qint64(index) * WindowSeconds / SampleCount, 123456789};
        row.point.sourceTime = realtime::SourceInstant{
            {row.point.receivedTime.seconds - 3, 123456000}, realtime::TimePrecision::Microsecond, true};
        const int bucket = int((row.point.receivedTime.seconds - StartSeconds) / BucketSeconds);
        const auto number = std::get<quint64>(row.point.value);
        if (!expectedCounts[bucket]) expectedMinimum[bucket] = expectedMaximum[bucket] = number;
        expectedMinimum[bucket] = std::min(expectedMinimum[bucket], number);
        expectedMaximum[bucket] = std::max(expectedMaximum[bucket], number);
        ++expectedCounts[bucket];
        QByteArray encoded;
        require(history::HistorySampleCodec::encode(row, &encoded), QStringLiteral("QUERY_TREND_FIXTURE_INVALID"));
        payloadBytes += encoded.size();
        fixture.push_back(std::move(row));
    }
    // This seed is intentionally outside both read and aggregate timing.
    const auto rowsBefore = scalar(observer, QStringLiteral("SELECT COUNT(*) FROM history_samples"));
    for (int offset = 0; offset < SampleCount; offset += 1000)
        require(bool(writer.appendBatch(fixture.sliced(offset, 1000))), QStringLiteral("QUERY_TREND_SEED_FAILED"));
    require(scalar(observer, QStringLiteral("SELECT COUNT(*) FROM history_samples")) - rowsBefore == SampleCount,
        QStringLiteral("QUERY_TREND_SEED_COUNT_MISMATCH"));
    const auto storedPayloadBytes = scalar(observer, QStringLiteral("SELECT SUM(OCTET_LENGTH(sample_bytes)) "
        "FROM history_samples WHERE project_id='capacity-history' AND point_id='point-query-trend'"));
    require(storedPayloadBytes == payloadBytes, QStringLiteral("QUERY_TREND_STORED_BYTES_MISMATCH"));
    QJsonArray rounds;
    for (int repetition = 0; repetition < 3; ++repetition) {
        auto connected = MySqlHistorySampleRepository::connect(config, {});
        require(bool(connected), QStringLiteral("QUERY_TREND_CONNECT_FAILED"));
        auto reader = connected.takeValue();
        require(bool(reader->beginReadSnapshot()), QStringLiteral("QUERY_TREND_SNAPSHOT_FAILED"));
        QVector<history::HistorySample> rows;
        rows.reserve(SampleCount);
        std::optional<history::HistorySampleCursor> after;
        QElapsedTimer queryClock;
        queryClock.start();
        for (int page = 0; page < PageCount; ++page) {
            const auto read = reader->query(u"capacity-history", u"point-query-trend", from, through, PageSize, after);
            require(read && read.value().size() == PageSize, QStringLiteral("QUERY_TREND_PAGE_INCOMPLETE"));
            rows += read.value();
            const auto &last = rows.constLast();
            history::HistorySampleCursor cursor;
            cursor.receivedTime = last.point.receivedTime;
            cursor.nodeId = last.identity.nodeId;
            cursor.instanceId = last.identity.instanceId;
            cursor.streamId = last.identity.streamId;
            cursor.sessionEpoch = last.sessionEpoch;
            cursor.sequence = last.sequence;
            cursor.sourceKind = QStringLiteral("acquired");
            after = std::move(cursor);
        }
        const auto queryNanoseconds = queryClock.nsecsElapsed();
        // Exactly 32000 known rows were seeded with no concurrent producer. No
        // extra empty 65th page is needed to establish this fixture's endpoint.
        require(rows.size() == SampleCount && rows.constLast().sequence == SampleCount,
            QStringLiteral("QUERY_TREND_WINDOW_INCOMPLETE"));
        for (int index = 0; index < SampleCount; ++index) {
            const auto &row = rows[index];
            const auto &expected = fixture[index];
            require(row.sequence == quint64(index + 1)
                && std::holds_alternative<quint64>(row.point.value)
                && std::get<quint64>(row.point.value) == std::get<quint64>(expected.point.value)
                && row.point.receivedTime.seconds == expected.point.receivedTime.seconds
                && row.point.receivedTime.nanos == expected.point.receivedTime.nanos
                && row.point.sourceTime && row.point.sourceTime->trusted
                && row.point.sourceTime->precision == realtime::TimePrecision::Microsecond
                && row.point.sourceTime->instant.seconds == row.point.receivedTime.seconds - 3
                && row.point.sourceTime->instant.nanos == 123456000
                && row.point.quality.validity == realtime::Validity::Good
                && row.point.quality.freshness == realtime::Freshness::Fresh,
                QStringLiteral("QUERY_TREND_TYPED_ROW_MISMATCH"));
        }
        QVector<history::HistoryAggregateBucket> buckets;
        QElapsedTimer aggregateClock;
        aggregateClock.start();
        const auto outcome = history::HistoryTrendReducer::aggregate(rows, from, through,
            BucketSeconds, WindowSeconds, &buckets);
        const auto aggregateNanoseconds = aggregateClock.nsecsElapsed();
        require(outcome == history::TrendReductionOutcome::Reduced && buckets.size() == bucketCount,
            QStringLiteral("QUERY_TREND_AGGREGATE_FAILED"));
        quint64 total = 0;
        for (int index = 0; index < bucketCount; ++index) {
            const auto &bucket = buckets[index];
            require(bucket.count == expectedCounts[index] && bucket.segments.size() == 1,
                QStringLiteral("QUERY_TREND_BUCKET_COUNT_MISMATCH"));
            const auto &segment = bucket.segments.constFirst();
            require(segment.numeric && segment.count == bucket.count && segment.minimum && segment.maximum
                && std::get<quint64>(segment.minimum->point.value) == expectedMinimum[index]
                && std::get<quint64>(segment.maximum->point.value) == expectedMaximum[index],
                QStringLiteral("QUERY_TREND_EXTREMA_MISMATCH"));
            total += bucket.count;
        }
        require(total == SampleCount, QStringLiteral("QUERY_TREND_AGGREGATE_COUNT_MISMATCH"));
        rounds.append(QJsonObject{{"repetition", repetition}, {"rows", rows.size()}, {"pages", PageCount},
            {"buckets", buckets.size()}, {"queryAndDecodeNanoseconds", QString::number(queryNanoseconds)},
            {"scannedSampleBytes", QString::number(storedPayloadBytes)},
            {"aggregateNanoseconds", QString::number(aggregateNanoseconds)},
            {"queryAndAggregateNanoseconds", QString::number(queryNanoseconds + aggregateNanoseconds)},
            {"exactValuesQualityAndDualTimestampsVerified", true}, {"bucketCountsAndExtremaVerified", true}});
        // Destruction closes the connection, rolling back its read-only RR
        // snapshot; the production repository deliberately has no end method.
        reader.reset();
    }
    return {{"complete", true}, {"samples", SampleCount}, {"seedBatches", 32}, {"pageSize", PageSize},
        {"windowDays", 3650}, {"windowSeconds", qint64(WindowSeconds)}, {"bucketSeconds", qint64(BucketSeconds)},
        {"fixturePayloadBytes", QString::number(payloadBytes)}, {"storedAndScannedSampleBytes", QString::number(storedPayloadBytes)},
        {"apiInputByteBudget", 16 * 1024 * 1024}, {"wouldExceedApiByteBudget", storedPayloadBytes > 16 * 1024 * 1024},
        {"rounds", rounds},
        {"measurement", QStringLiteral("Repository keyset query plus codec/decode and reducer only. Each round uses a fresh connection and one read-only repeatable-read snapshot. Connect, snapshot setup, seed and correctness checks are outside timings. No HTTP, authorization, retention pin, byte/time endpoint budget or concurrent writes are measured. 32000 sparse samples across 3650 days do not prove high-density multi-year trends.")}};
}
} // namespace

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption({QStringLiteral("output"), QStringLiteral("JSON output file"), QStringLiteral("path")});
    parser.addOption({QStringLiteral("samples-per-case"), QStringLiteral("Multiple of 1024, 1024..65536"), QStringLiteral("count"), QStringLiteral("2048")});
    parser.addOption({QStringLiteral("repetitions"), QStringLiteral("Repetitions, 1..10"), QStringLiteral("count"), QStringLiteral("3")});
    parser.addOption({QStringLiteral("bulk-only"), QStringLiteral("Measure batch sizes 64, 256 and 1024 only")});
    parser.process(app);
    try {
        const int samples = parser.value(QStringLiteral("samples-per-case")).toInt();
        const int repetitions = parser.value(QStringLiteral("repetitions")).toInt();
        const bool bulkOnly = parser.isSet(QStringLiteral("bulk-only"));
        const QVector<int> batchSizes = bulkOnly ? QVector<int>{64, 256, 1024} : QVector<int>{1, 64, 256, 1024};
        QJsonArray measuredBatchSizes;
        for (int batchSize : batchSizes) measuredBatchSizes.append(batchSize);
        require(samples >= 1024 && samples <= 65536 && samples % 1024 == 0
            && repetitions >= 1 && repetitions <= 10 && parser.isSet(QStringLiteral("output")),
            QStringLiteral("BENCHMARK_ARGUMENT_INVALID"));
        MySqlProbeConfig config;
        config.databaseName = qEnvironmentVariable("POWERCOMMSCADA_TEST_MYSQL_DATABASE");
        config.port = quint16(qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_PORT"));
        config.username = QStringLiteral("root");
        config.connectOptions = QStringLiteral("MYSQL_OPT_CONNECT_TIMEOUT=5;MYSQL_OPT_READ_TIMEOUT=60;MYSQL_OPT_WRITE_TIMEOUT=5");
        require(config.databaseName.startsWith(u"powercommscada_capacity_") && config.port != 0
            && qEnvironmentVariableIntValue("POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION") == 1,
            QStringLiteral("BENCHMARK_DISPOSABLE_MYSQL_REQUIRED"));
        const auto migrations = loadMySqlMigrations();
        require(bool(migrations), QStringLiteral("BENCHMARK_MIGRATIONS_MISSING"));
        MySqlMigrationOptions options;
        options.connection = config;
        options.actor = QStringLiteral("capacity-benchmark");
        options.backupConfirmed = true; // Newly created empty, disposable database only.
        const auto migrated = MySqlMigrationRunner::apply(options, {}, migrations.value());
        require(bool(migrated), migrated ? QString{} : migrated.error().diagnosticCode);
        auto projects = MySqlProjectRepository::connect(config, {});
        require(bool(projects), QStringLiteral("BENCHMARK_PROJECT_CONNECTION_FAILED"));
        project::Project project;
        project.projectId = QStringLiteral("capacity-history");
        project.name = QStringLiteral("disposable history capacity benchmark");
        project.status = project::ProjectStatus::PendingActivation;
        require(bool(projects.value()->create(project)), QStringLiteral("BENCHMARK_PROJECT_CREATE_FAILED"));
        auto connection = MySqlHistorySampleRepository::connect(config, {});
        require(bool(connection), QStringLiteral("BENCHMARK_HISTORY_CONNECTION_FAILED"));
        auto repository = connection.takeValue();
        const auto observerName = QUuid::createUuid().toString();
        auto observer = QSqlDatabase::addDatabase(QStringLiteral("QMYSQL"), observerName);
        observer.setHostName(config.host);
        observer.setPort(config.port);
        observer.setDatabaseName(config.databaseName);
        observer.setUserName(config.username);
        require(observer.open(), QStringLiteral("BENCHMARK_OBSERVER_CONNECTION_FAILED"));
        const auto checks = correctness(*repository, observer);
        // Warm the existing-key guard path before measuring all distributions.
        require(bool(repository->appendBatch({sample(1, QStringLiteral("warmup"), 902)})),
            QStringLiteral("BENCHMARK_WARMUP_FAILED"));
        QJsonArray results;
        for (int repetition = 0; repetition < repetitions; ++repetition) {
            for (int pointCount : {1, 64, 1024}) {
                for (int batchSize : batchSizes) {
                    QVector<QVector<history::HistorySample>> batches;
                    const auto stream = QStringLiteral("case-%1-%2-%3").arg(repetition).arg(pointCount).arg(batchSize);
                    for (int offset = 0; offset < samples; offset += batchSize) {
                        QVector<history::HistorySample> batch;
                        batch.reserve(batchSize);
                        for (int index = offset; index < offset + batchSize; ++index)
                            batch.push_back(sample(quint64(index + 1), stream, index % pointCount));
                        batches.push_back(std::move(batch));
                    }
                    results.append(measure(*repository, observer, batches, QStringLiteral("new"), batchSize, pointCount, repetition));
                    results.append(measure(*repository, observer, batches, QStringLiteral("idempotentReplay"), batchSize, pointCount, repetition));
                }
            }
        }
        const auto trend = queryTrend(config, *repository, observer);
        QJsonObject result{{"schemaVersion", 1}, {"complete", true}, {"qtVersion", QString::fromLatin1(qVersion())},
            {"buildType", QStringLiteral(POWERCOMM_CAPACITY_BUILD_TYPE)}, {"compiler", compilerVersion()},
            {"cpuArchitecture", QSysInfo::currentCpuArchitecture()}, {"operatingSystem", QSysInfo::prettyProductName()},
            {"samplesPerCase", samples}, {"repetitions", repetitions},
            {"profile", bulkOnly ? QStringLiteral("bulk-only") : QStringLiteral("full")}, {"batchSizes", measuredBatchSizes},
            {"schemaVersionAfter", QString::number(migrated.value().versionAfter)},
            {"correctness", checks}, {"cases", results}, {"queryTrend", trend},
            {"totalStoredSamples", QString::number(scalar(observer, QStringLiteral("SELECT COUNT(*) FROM history_samples")))},
            {"storedPayloadBytes", QString::number(scalar(observer, QStringLiteral("SELECT SUM(OCTET_LENGTH(sample_bytes)) FROM history_samples")))},
            {"measurement", QStringLiteral("Single writer; appendBatch wall time includes codec, SQL and durable COMMIT. Fixture generation, observer COUNT/status queries and migrations are outside timed intervals. Global status includes observer queries; no throughput threshold is asserted.")}};
        QSaveFile output(parser.value(QStringLiteral("output")));
        require(output.open(QIODevice::WriteOnly), QStringLiteral("BENCHMARK_OUTPUT_OPEN_FAILED"));
        require(output.write(QJsonDocument(result).toJson(QJsonDocument::Indented)) > 0 && output.commit(),
            QStringLiteral("BENCHMARK_OUTPUT_WRITE_FAILED"));
        observer.close();
        observer = {};
        QSqlDatabase::removeDatabase(observerName);
        QTextStream(stdout) << "History benchmark complete: " << results.size() << " measured cases\n";
        return 0;
    } catch (const std::exception &error) {
        QTextStream(stderr) << error.what() << '\n';
        return 1;
    }
}
