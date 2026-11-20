#pragma once
#include "powercommscada/persistence/mysql/MySqlPackageSnapshotRepository.h"
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QTimeZone>
#include <QtEndian>
#include <map>

namespace powercommscada::persistence::mysql::package_snapshot {
struct Failure { DbError error; };
bool validateSnapshotPayload(QStringView participant, QByteArrayView payload);
[[noreturn]] inline void fail(QString diagnostic, DbErrorCode code = DbErrorCode::InvalidData) {
    throw Failure{{code, QStringLiteral("完整实例快照未完成，请检查数据、容量或运行环境"),
        std::move(diagnostic), code == DbErrorCode::Timeout || code == DbErrorCode::Unavailable}};
}
inline void require(bool valid, QString diagnostic = QStringLiteral("PACKAGE_SNAPSHOT_ROW_INVALID")) {
    if (!valid) fail(std::move(diagnostic));
}
inline quint64 number(const QVariant &v) {
    bool ok = false; auto n = v.toString().toULongLong(&ok);
    require(!v.isNull() && ok); return n;
}
inline bool boolean(const QVariant &v) {
    const auto n = number(v); require(n <= 1); return n == 1;
}
inline QDateTime utc(const QVariant &v) {
    auto d = v.toDateTime(); d.setTimeZone(QTimeZone::UTC); return d;
}
inline QJsonObject object(const QByteArray &bytes) {
    QJsonParseError e; const auto d = QJsonDocument::fromJson(bytes, &e);
    require(e.error == QJsonParseError::NoError && d.isObject()); return d.object();
}
inline QByteArray digest(QByteArrayView bytes) {
    return QCryptographicHash::hash(bytes.toByteArray(), QCryptographicHash::Sha256).toHex();
}
inline QByteArray binaryDigest(const QVariant &v) {
    auto b = v.toByteArray(); require(b.size() == 64);
    auto decoded = QByteArray::fromHex(b); require(decoded.size() == 32 && decoded.toHex() == b); return decoded;
}
inline void hashRecord(QCryptographicHash &hash, QByteArrayView bytes) {
    char size[8]; qToBigEndian<quint64>(quint64(bytes.size()), reinterpret_cast<uchar *>(size));
    hash.addData(QByteArrayView(size, 8)); hash.addData(bytes);
}
struct Context {
    QSqlDatabase &db;
    const PackageSnapshotSink &sink;
    const PackageSnapshotOptions &options;
    QDeadlineTimer deadline;
    PackageSnapshotResult result;
    std::map<QString, std::unique_ptr<QCryptographicHash>> hashes, projectHashes;
    QCryptographicHash identityHash{QCryptographicHash::Sha256}, authzHash{QCryptographicHash::Sha256};
    QMap<QString, quint64> participantCounts;
    QMap<QString, quint64> observedTableRows;
    QMap<QString, qsizetype> projectIndex;
    std::function<void()> boundaryCheck;
    void check() const { if (deadline.hasExpired()) fail(QStringLiteral("PACKAGE_SNAPSHOT_TIMEOUT"), DbErrorCode::Timeout); }
    template<class Mapper> void scan(const QString &sql, Mapper mapper) {
        check(); if(boundaryCheck)boundaryCheck(); QSqlQuery q(db); q.setForwardOnly(true);
        if (!q.exec(sql)) fail(QStringLiteral("PACKAGE_SNAPSHOT_SELECT_FAILED"), DbErrorCode::Unavailable);
        while (q.next()) { check(); mapper(q); }
        if (q.lastError().isValid()) fail(QStringLiteral("PACKAGE_SNAPSHOT_FETCH_FAILED"), DbErrorCode::Unavailable);
        q.finish(); if(boundaryCheck)boundaryCheck(); check();
    }
    void write(QStringView participant, const QByteArray &payload, QStringView projectId = {}, bool configuration = false) {
        check(); require(!payload.isEmpty() && validateSnapshotPayload(participant, payload), QStringLiteral("PACKAGE_SNAPSHOT_CODEC_INVALID"));
        const auto framedBytes = quint64(payload.size()) + 1;
        if (quint64(payload.size()) > options.maximumRecordBytes || result.recordCount >= options.maximumRecords
            || framedBytes > options.maximumTotalBytes - result.totalBytes)
            fail(QStringLiteral("PACKAGE_SNAPSHOT_CAPACITY_EXCEEDED"), DbErrorCode::CapacityExceeded);
        QString error;
        if (!sink(participant, payload, &error)) fail(QStringLiteral("PACKAGE_SNAPSHOT_SINK_FAILED"), DbErrorCode::Unavailable);
        check(); const auto id = participant.toString(); auto &hash = hashes[id];
        if (!hash) hash = std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);
        hash->addData(payload); hash->addData(QByteArrayView("\n", 1));
        ++participantCounts[id]; ++result.recordCount; result.totalBytes += framedBytes;
        if (id.startsWith(QStringLiteral("identity."))) {
            hashRecord(identityHash, id.toUtf8()); hashRecord(identityHash, payload);
        }
        if (configuration) {
            require(projectIndex.contains(projectId.toString()), QStringLiteral("PACKAGE_SNAPSHOT_PROJECT_REFERENCE_INVALID"));
            auto &projectHash = projectHashes[projectId.toString()];
            if (!projectHash) projectHash = std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);
            hashRecord(*projectHash, id.toUtf8()); hashRecord(*projectHash, payload);
        }
    }
    template<class Mapper> void scanPrepared(const QString &sql, const QVariantList &values, Mapper mapper) {
        check(); if(boundaryCheck)boundaryCheck(); QSqlQuery q(db); q.setForwardOnly(true); q.prepare(sql);
        for (const auto &v : values) q.addBindValue(v);
        if (!q.exec()) fail(QStringLiteral("PACKAGE_SNAPSHOT_SELECT_FAILED"), DbErrorCode::Unavailable);
        while (q.next()) { check(); mapper(q); }
        if (q.lastError().isValid()) fail(QStringLiteral("PACKAGE_SNAPSHOT_FETCH_FAILED"), DbErrorCode::Unavailable);
        q.finish(); if(boundaryCheck)boundaryCheck(); check();
    }
};
void captureReports(Context &);
void captureStatistics(Context &);
void captureForwardNodes(Context &);
void captureEngineering(Context &);
void captureEquipmentScope(Context &);
void captureIdentity(Context &);
void captureRuntime(Context &);
void captureRecoveryObservations(Context &);
void captureObservationMono(Context &);
void captureCalculations(Context &);
void capturePublicationBatches(Context &);
void captureData(Context &);
void captureHistoryRetention(Context &);
void capturePackageJobs(Context &);
void captureRecoveryIsolation(Context &);
// Caller owns and verifies the complete transaction boundary. No START,
// COMMIT, ROLLBACK, UNLOCK, reconnect or connection close is performed here.
PackageSnapshotResult captureCurrentStorage(QSqlDatabase &,const PackageSnapshotSink &,const PackageSnapshotOptions &,
    std::function<void()> boundaryCheck = {});
}
