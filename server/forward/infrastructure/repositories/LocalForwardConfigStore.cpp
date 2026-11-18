#include "LocalForwardConfigStore.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QThread>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <limits>
#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace PowerCommForwarder {
namespace {
using Result = LocalForwardConfigStore::Result;
using Status = LocalForwardConfigStore::Status;
constexpr qsizetype MaxBytes = 64 * 1024 * 1024;
constexpr qsizetype MaxRows = 1000000;
const QStringList Names{"channels", "points", "destinations", "mappings"};
const QStringList Tables{"channels", "points", "destinations", "mappings"};
const QList<QSet<QString>> Fields{
    {"id", "name", "enabled", "protocol", "address", "localAddress", "port", "commonAddress", "timeZone", "autoReconnect", "reconnectIntervalMs", "automaticGeneralInterrogation"},
    {"id", "channelId", "name", "type", "address", "typeId", "unit", "scale", "offset", "enabled", "sourceOrder", "sourceSheet", "sourceSheetOrder"},
    {"id", "name", "enabled", "protocol", "address", "localAddress", "localPort", "port", "commonAddress", "timeZone", "intervalMs", "deadband", "sendMode", "maximumConnections", "independentSessions", "interrogationEnabled", "qualityLossPolicy", "defaultUnitId", "payloadProfileId", "maximumDatagramBytes", "batchWindowMs", "maximumPointsPerBatch", "ackMode", "ackTimeoutMs", "maximumRetries", "maximumPendingBatches", "stationId", "timestampZone", "missingSourceTime", "allowedClientAddresses"},
    {"id", "pointId", "destinationId", "enabled", "address", "type", "typeId", "operation", "scale", "offset", "unitId", "table", "valueEncoding", "registerCount", "wordOrder", "byteOrder", "key", "monitorIndex"}
};

Result failure(Status status, const QString &message) { return {status, {}, message}; }
bool execute(QSqlDatabase &db, const QString &sql) { QSqlQuery q(db); return q.exec(sql); }
QByteArray serialize(const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact); }
QByteArray digest(const QJsonObject &object) { return QCryptographicHash::hash(serialize(object), QCryptographicHash::Sha256).toHex(); }

// Canonical order makes content equality independent of input row ordering.
bool normalize(const QJsonObject &input, QJsonObject *output, QString *error) {
    if (input.size() != 5 || input.value("schemaVersion") != 1) {
        *error = "invalid configuration format"; return false;
    }
    *output = {{"schemaVersion", 1}};
    QSet<QString> channelIds, pointIds, destinationIds, pointOrders;
    QHash<QString,QString> sheetNames;
    qsizetype total = 0;
    for (int group = 0; group < Names.size(); ++group) {
        const auto value = input.value(Names[group]);
        if (!value.isArray()) { *error = "missing configuration array"; return false; }
        const auto array = value.toArray(); total += array.size();
        if (total > MaxRows) { *error = "too many configuration rows"; return false; }
        QList<QJsonObject> rows; QSet<QString> ids;
        rows.reserve(array.size());
        for (const auto &item : array) {
            if (!item.isObject()) { *error = "configuration row is not an object"; return false; }
            const auto row = item.toObject();
            for (auto it = row.begin(); it != row.end(); ++it) {
                if (!Fields[group].contains(it.key())) { *error = "unknown configuration field"; return false; }
                const auto v = it.value();
                const QString key = it.key();
                if (key == "allowedClientAddresses") {
                    if (group != 2 || !v.isArray() || v.toArray().isEmpty() || v.toArray().size() > 64) { *error = "invalid allowed client addresses"; return false; }
                    for (const auto &address : v.toArray()) if (!address.isString() || address.toString().size() > 45) { *error = "invalid allowed client address"; return false; }
                    continue;
                }
                const bool stringField = key == "id" || key == "channelId" || key == "pointId"
                    || key == "destinationId" || key == "name" || key == "protocol"
                    || key == "type" || key == "unit" || key == "sourceSheet" || key == "timeZone" || key == "localAddress"
                    || key == "sendMode" || key == "operation" || key == "qualityLossPolicy"
                    || key == "payloadProfileId" || key == "ackMode" || key == "timestampZone" || key == "missingSourceTime"
                    || key == "table" || key == "valueEncoding" || key == "wordOrder" || key == "byteOrder" || key == "key"
                    || (key == "address" && (group == 0 || group == 2));
                const bool booleanField = key == "enabled" || key == "autoReconnect" || key == "automaticGeneralInterrogation"
                    || key == "independentSessions" || key == "interrogationEnabled";
                if ((stringField && (!v.isString() || v.toString().size() > 1024))
                    || (booleanField && !v.isBool())
                    || (!stringField && !booleanField && (!v.isDouble() || !std::isfinite(v.toDouble())))) {
                    *error = "invalid configuration field"; return false;
                }
                if (key == "port" || key == "localPort" || key == "commonAddress" || key == "intervalMs" || key == "reconnectIntervalMs"
                    || key == "maximumConnections" || key == "typeId" || key == "defaultUnitId" || key == "unitId" || key == "registerCount"
                    || key == "maximumDatagramBytes" || key == "batchWindowMs" || key == "maximumPointsPerBatch" || key == "ackTimeoutMs"
                    || key == "maximumRetries" || key == "maximumPendingBatches" || key == "stationId" || key == "monitorIndex" || key == "sourceOrder" || key == "sourceSheetOrder"
                    || (key == "address" && !stringField)) {
                    const double number = v.toDouble();
                    const double maximum = key == "port" || key == "localPort" || key == "commonAddress" || key == "stationId" || key == "monitorIndex" ? 65535.0
                        : key == "typeId" || key == "defaultUnitId" || key == "unitId" ? 255.0
                        : key == "address" ? 16777215.0 : 2147483647.0;
                    if (number < (key == "sourceOrder" || key == "sourceSheetOrder" ? 1 : 0) || number > maximum || number != std::floor(number)) {
                        *error = "configuration number out of range"; return false;
                    }
                }
            }
            const auto id = row.value("id");
            if (!id.isString() || id.toString().isEmpty() || id.toString().size() > 128 || ids.contains(id.toString())) {
                *error = "invalid or duplicate identifier"; return false;
            }
            const auto ref = [&](const char *name, const QSet<QString> &known) {
                const auto v = row.value(name); return v.isString() && known.contains(v.toString());
            };
            if ((group == 1 && !ref("channelId", channelIds)) ||
                (group == 3 && (!ref("pointId", pointIds) || !ref("destinationId", destinationIds)))) {
                *error = "configuration reference not found"; return false;
            }
            if (group == 1 && (row.contains("sourceOrder") || row.contains("sourceSheet") || row.contains("sourceSheetOrder"))) {
                if (!row.contains("sourceOrder") || !row.contains("sourceSheet") || !row.contains("sourceSheetOrder")) {
                    *error="incomplete source point order";return false;
                }
                const auto sheetKey=row.value("channelId").toString()+u'\0'+QString::number(row.value("sourceSheetOrder").toInt());
                const auto orderKey=sheetKey+u'\0'+QString::number(row.value("sourceOrder").toInt());
                const auto sheet=row.value("sourceSheet").toString();
                if(pointOrders.contains(orderKey) || (sheetNames.contains(sheetKey) && sheetNames.value(sheetKey)!=sheet)) {
                    *error="duplicate source point order";return false;
                }
                pointOrders.insert(orderKey);sheetNames.insert(sheetKey,sheet);
            }
            ids.insert(id.toString()); rows.append(row);
        }
        std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) {
            return a.value("id").toString() < b.value("id").toString();
        });
        QJsonArray sorted; for (const auto &row : rows) sorted.append(row);
        output->insert(Names[group], sorted);
        if (group == 0) channelIds = ids;
        else if (group == 1) pointIds = ids;
        else if (group == 2) destinationIds = ids;
    }
    if (serialize(*output).size() > MaxBytes) { *error = "configuration exceeds size limit"; return false; }
    return true;
}

QJsonObject emptyConfiguration() {
    return {{"schemaVersion", 1}, {"channels", QJsonArray{}}, {"points", QJsonArray{}},
            {"destinations", QJsonArray{}}, {"mappings", QJsonArray{}}};
}
}

struct LocalForwardConfigStore::Impl {
    explicit Impl(QString dir) : directory(std::move(dir)), connection(QUuid::createUuid().toString()) {}
    ~Impl() {
        if (db.isValid()) { Q_ASSERT(owner == QThread::currentThread()); db.close(); db = {}; QSqlDatabase::removeDatabase(connection); }
    }
    bool onOwner() const { return owner && owner == QThread::currentThread(); }
    QString directory, connection;
    QThread *owner = nullptr;
    QSqlDatabase db;
};

LocalForwardConfigStore::LocalForwardConfigStore(QString directory) : d(std::make_unique<Impl>(std::move(directory))) {}
LocalForwardConfigStore::~LocalForwardConfigStore() = default;

LocalForwardConfigStore::Result LocalForwardConfigStore::validate(const QJsonObject &configuration) {
    QJsonObject normalized; QString error;
    if (!normalize(configuration, &normalized, &error)) return failure(Status::Invalid, error);
    return {Status::Ok, {normalized, digest(normalized), 0}, {}};
}

bool LocalForwardConfigStore::open(QString *error) {
    if (!error) return false;
    if (d->db.isValid()) { *error = "store already opened"; return false; }
    QFileInfo directory(d->directory);
    const QString path = QDir(d->directory).filePath("forward-config.sqlite");
    const QFileInfo existingFile(path);
    const bool fileExisted=existingFile.exists();
    const auto others=QFileDevice::ReadGroup|QFileDevice::WriteGroup|QFileDevice::ExeGroup
        |QFileDevice::ReadOther|QFileDevice::WriteOther|QFileDevice::ExeOther;
    if (!directory.isDir() || directory.isSymLink() || existingFile.isSymLink()
        || (fileExisted && (!existingFile.isFile() || !existingFile.isWritable()
            || (existingFile.permissions() & others)
#ifdef Q_OS_UNIX
            || existingFile.ownerId()!=uint(geteuid())
#endif
            ))) {
        *error = "invalid configuration directory"; return false;
    }
    d->owner = QThread::currentThread();
    d->db = QSqlDatabase::addDatabase("QSQLITE", d->connection);
    d->db.setDatabaseName(path); d->db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=1000");
    auto &db = d->db;
    if (!db.open() || (!fileExisted && !QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner))
        || !execute(db, "PRAGMA foreign_keys=ON") || !execute(db, "PRAGMA journal_mode=WAL")
        || !execute(db, "PRAGMA synchronous=FULL")) { *error = "cannot open configuration database"; return false; }
    QSqlQuery version(db);
    if (!version.exec("PRAGMA user_version") || !version.next()) { *error = "cannot inspect database version"; return false; }
    const int schema = version.value(0).toInt(); version.finish();
    if (schema == 0) {
        QSqlQuery existing(db);
        if (!existing.exec("SELECT count(*) FROM sqlite_master WHERE name NOT LIKE 'sqlite_%'") || !existing.next() || existing.value(0).toInt()) {
            *error = "unrecognized database"; return false;
        }
        existing.finish();
        if (!db.transaction()) { *error = "cannot begin schema transaction"; return false; }
        const QStringList ddl{
            "CREATE TABLE metadata (id INTEGER PRIMARY KEY CHECK(id=1), generation INTEGER NOT NULL CHECK(generation>=0), sha256 TEXT NOT NULL)",
            "CREATE TABLE channels (id TEXT PRIMARY KEY NOT NULL, data BLOB NOT NULL)",
            "CREATE TABLE points (id TEXT PRIMARY KEY NOT NULL, channel_id TEXT NOT NULL REFERENCES channels(id), data BLOB NOT NULL)",
            "CREATE TABLE destinations (id TEXT PRIMARY KEY NOT NULL, data BLOB NOT NULL)",
            "CREATE TABLE mappings (id TEXT PRIMARY KEY NOT NULL, point_id TEXT NOT NULL REFERENCES points(id), destination_id TEXT NOT NULL REFERENCES destinations(id), data BLOB NOT NULL)"};
        for (const auto &sql : ddl) if (!execute(db, sql)) { db.rollback(); *error = "cannot create configuration schema"; return false; }
        QSqlQuery insert(db); insert.prepare("INSERT INTO metadata VALUES(1,0,?)"); insert.addBindValue(QString::fromLatin1(digest(emptyConfiguration())));
        if (!insert.exec() || !execute(db, "PRAGMA user_version=1") || !db.commit()) {
            db.rollback(); *error = "cannot commit configuration schema"; return false;
        }
    } else if (schema != 1) { *error = "unsupported database version"; return false; }
    const auto result = read();
    if (!result.ok()) { *error = result.error; return false; }
    return true;
}

LocalForwardConfigStore::Result LocalForwardConfigStore::read() {
    if (!d->onOwner() || !d->db.isOpen()) return failure(Status::Unavailable, "configuration database unavailable");
    auto &db = d->db;
    if (!db.transaction()) return failure(Status::Unavailable, "cannot start read transaction");
    QSqlQuery meta(db);
    if (!meta.exec("SELECT generation,sha256 FROM metadata WHERE id=1") || !meta.next()) {
        db.rollback(); return failure(Status::Unavailable, "configuration metadata unavailable");
    }
    const qint64 generation = meta.value(0).toLongLong();
    const auto expected = meta.value(1).toByteArray(); meta.finish();
    QJsonObject configuration{{"schemaVersion",1}};
    const QStringList selects{
        "SELECT id,data FROM channels ORDER BY id",
        "SELECT id,channel_id,data FROM points ORDER BY id",
        "SELECT id,data FROM destinations ORDER BY id",
        "SELECT id,point_id,destination_id,data FROM mappings ORDER BY id"};
    qsizetype bytesRead = 0, rowCount = 0;
    for (int i = 0; i < Tables.size(); ++i) {
        QSqlQuery rows(db); QJsonArray array;
        if (!rows.exec(selects[i])) { db.rollback(); return failure(Status::Unavailable, "cannot read configuration"); }
        while (rows.next()) {
            const int dataColumn = i == 3 ? 3 : i == 1 ? 2 : 1;
            const auto bytes = rows.value(dataColumn).toByteArray();
            bytesRead += bytes.size(); ++rowCount;
            if (bytesRead > MaxBytes || rowCount > MaxRows) {
                db.rollback(); return failure(Status::Unavailable, "stored configuration exceeds limit");
            }
            QJsonParseError parse;
            const auto doc = QJsonDocument::fromJson(bytes, &parse);
            if (parse.error != QJsonParseError::NoError || !doc.isObject()) { db.rollback(); return failure(Status::Unavailable, "invalid stored configuration"); }
            const auto row = doc.object();
            if (row.value("id").toString() != rows.value(0).toString()
                || (i == 1 && row.value("channelId").toString() != rows.value(1).toString())
                || (i == 3 && (row.value("pointId").toString() != rows.value(1).toString()
                    || row.value("destinationId").toString() != rows.value(2).toString()))) {
                db.rollback(); return failure(Status::Unavailable, "stored configuration references differ");
            }
            array.append(row);
        }
        configuration.insert(Names[i], array);
    }
    QJsonObject normalized; QString error;
    if (!normalize(configuration, &normalized, &error) || generation < 0 || digest(normalized) != expected || !db.commit()) {
        db.rollback(); return failure(Status::Unavailable, "configuration integrity check failed");
    }
    return {Status::Ok, {normalized, expected, generation}, {}};
}

LocalForwardConfigStore::Result LocalForwardConfigStore::replace(const QJsonObject &configuration, qint64 expectedGeneration) {
    if (!d->onOwner() || !d->db.isOpen()) return failure(Status::Unavailable, "configuration database unavailable");
    QJsonObject normalized; QString error;
    if (!normalize(configuration, &normalized, &error) || expectedGeneration < 0) return failure(Status::Invalid, error);
    const auto current = read(); if (!current.ok()) return current;
    if (current.snapshot.generation != expectedGeneration) return failure(Status::Conflict, "configuration generation changed");
    const auto hash = digest(normalized);
    if (hash == current.snapshot.sha256) return current;
    if (expectedGeneration == std::numeric_limits<qint64>::max()) return failure(Status::Unavailable, "configuration generation exhausted");
    auto &db = d->db;
    if (!db.transaction()) return failure(Status::Unavailable, "cannot begin configuration transaction");
    const auto fail = [&]() { db.rollback(); return failure(Status::Unavailable, "cannot commit configuration"); };
    for (const auto &table : QStringList{"mappings", "points", "destinations", "channels"})
        if (!execute(db, "DELETE FROM " + table)) return fail();
    const QStringList sql{
        "INSERT INTO channels(id,data) VALUES(?,?)",
        "INSERT INTO points(id,channel_id,data) VALUES(?,?,?)",
        "INSERT INTO destinations(id,data) VALUES(?,?)",
        "INSERT INTO mappings(id,point_id,destination_id,data) VALUES(?,?,?,?)"};
    for (int i = 0; i < Names.size(); ++i) {
        QSqlQuery insert(db); if (!insert.prepare(sql[i])) return fail();
        for (const auto &value : normalized.value(Names[i]).toArray()) {
            const auto row = value.toObject(); insert.bindValue(0, row.value("id").toString());
            if (i == 1) insert.bindValue(1, row.value("channelId").toString());
            if (i == 3) { insert.bindValue(1, row.value("pointId").toString()); insert.bindValue(2, row.value("destinationId").toString()); }
            insert.bindValue(i == 3 ? 3 : i == 1 ? 2 : 1, serialize(row));
            if (!insert.exec()) return fail();
        }
    }
    QSqlQuery update(db); update.prepare("UPDATE metadata SET generation=?,sha256=? WHERE id=1 AND generation=?");
    update.addBindValue(expectedGeneration + 1); update.addBindValue(QString::fromLatin1(hash)); update.addBindValue(expectedGeneration);
    if (!update.exec() || update.numRowsAffected() != 1 || !db.commit()) return fail();
    return {Status::Ok, {normalized, hash, expectedGeneration + 1}, {}};
}
} // namespace PowerCommForwarder
