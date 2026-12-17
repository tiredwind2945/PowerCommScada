#include "LocalForwardConfigStore.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDateTime>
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
constexpr qsizetype MaxBytes = LocalForwardConfigStore::MaximumConfigurationBytes;
constexpr qsizetype MaxRows = 1000000;
const QStringList Names{"channels", "points", "destinations", "mappings"};
const QStringList Tables{"channels", "points", "destinations", "mappings"};
const QList<QSet<QString>> Fields{
    {"id", "name", "enabled", "protocol", "address", "localAddress", "port", "commonAddress", "timeZone", "autoReconnect", "reconnectIntervalMs", "automaticGeneralInterrogation", "pointTable", "mms", "scl"},
    {"id", "channelId", "name", "type", "address", "typeId", "unit", "scale", "offset", "enabled", "sourceOrder", "sourceSheet", "sourceSheetOrder", "mmsReference", "mmsType"},
    {"id", "name", "enabled", "protocol", "address", "localAddress", "localPort", "port", "commonAddress", "timeZone", "intervalMs", "deadband", "sendMode", "maximumConnections", "independentSessions", "interrogationEnabled", "qualityLossPolicy", "defaultUnitId", "payloadProfileId", "maximumDatagramBytes", "batchWindowMs", "maximumPointsPerBatch", "ackMode", "ackTimeoutMs", "maximumRetries", "maximumPendingBatches", "stationId", "timestampZone", "missingSourceTime", "allowedClientAddresses"},
    {"id", "pointId", "destinationId", "enabled", "address", "type", "typeId", "operation", "scale", "offset", "unitId", "table", "valueEncoding", "registerCount", "wordOrder", "byteOrder", "key", "monitorIndex"}
};

Result failure(Status status, const QString &message) { return {status, {}, message}; }
bool execute(QSqlDatabase &db, const QString &sql) { QSqlQuery q(db); return q.exec(sql); }
QByteArray serialize(const QJsonObject &object) { return QJsonDocument(object).toJson(QJsonDocument::Compact); }
// Feed the same compact, key-ordered JSON bytes that Qt emits, without
// materializing a second full encoded copy just for the byte budget or SHA.
QByteArray digest(const QJsonObject &object, QString *error = nullptr) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qsizetype bytes=0, archiveBytes=0, legacyArchiveBytes=0;
    const auto add=[&](QByteArrayView chunk) {
        if(chunk.size()>MaxBytes-bytes){if(error)*error="LOCAL_CONFIGURATION_BUDGET_EXCEEDED";return false;}
        bytes+=chunk.size();hash.addData(chunk);return true;
    };
    if(!add("{"))return {};
    for(auto key:{"channels","destinations","mappings","points"}) {
        if(!add(R"(")")||!add(key)||!add(R"(":[)"))return {};
        bool first=true;
        for(const auto &value:object.value(key).toArray()) {
            if(!first&&!add(","))return {};
            auto row=value.toObject();
            const auto encoded=serialize(row);
            if(QByteArrayView(key)=="channels" && row.contains("pointTable")) {
                const auto source=row.take("pointTable").toObject();
                const auto size=encoded.size()-serialize(row).size();
                archiveBytes+=size;
                if(source.value("schemaVersion")==1)legacyArchiveBytes+=size;
            }
            if(!add(encoded))return {};
            first=false;
        }
        if(!add("],"))return {};
    }
    if(!add(R"("schemaVersion":1})"))return {};
    if(bytes-archiveBytes>LocalForwardConfigStore::MaximumRuntimeConfigurationBytes) {
        if(error)*error="LOCAL_RUNTIME_CONFIGURATION_BUDGET_EXCEEDED";
        return {};
    }
    // Continue accepting legacy snapshots that already fitted the original
    // envelope; readers must not change their durable digests on upgrade.
    if(archiveBytes>LocalForwardConfigStore::MaximumAcquisitionArchiveBytes &&
       (bytes>LocalForwardConfigStore::MaximumRuntimeConfigurationBytes ||
        archiveBytes-legacyArchiveBytes>LocalForwardConfigStore::MaximumAcquisitionArchiveBytes)) {
        if(error)*error="LOCAL_ACQUISITION_ARCHIVE_BUDGET_EXCEEDED";
        return {};
    }
    return hash.result().toHex();
}

// Canonical order makes content equality independent of input row ordering.
bool normalize(const QJsonObject &input, QJsonObject *output, QString *error) {
    if (input.size() != 5 || input.value("schemaVersion") != 1) {
        *error = "invalid configuration format"; return false;
    }
    *output = input;
    QSet<QString> channelIds, pointIds, destinationIds, pointOrders;
    QHash<QString,QString> sheetNames;
    qsizetype total = 0;
    for (int group = 0; group < Names.size(); ++group) {
        const auto value = input.value(Names[group]);
        if (!value.isArray()) { *error = "missing configuration array"; return false; }
        const auto array = value.toArray(); total += array.size();
        if (total > MaxRows) { *error = "too many configuration rows"; return false; }
        QSet<QString> ids;
        QString last;
        bool sorted=true;
        for (const auto &item : array) {
            if (!item.isObject()) { *error = "configuration row is not an object"; return false; }
            const auto row = item.toObject();
            for (auto it = row.begin(); it != row.end(); ++it) {
                if (!Fields[group].contains(it.key())) { *error = "unknown configuration field"; return false; }
                const auto v = it.value();
                const QString key = it.key();
                if (key=="mms" || key=="scl") {
                    if (group!=0 || row.value("protocol")!="iec61850" || !v.isObject()
                        || serialize(v.toObject()).size()>3*1024*1024) {*error="invalid MMS resource";return false;}
                    continue;
                }
                if(key=="pointTable"){
                    const auto table=v.toObject();
                    const auto version=table.value("schemaVersion");
                    if(group!=0||!v.isObject()||table.size()!=4||(version!=1&&version!=2)
                        ||!table.value("file").isObject()||!table.value("generated").isObject()||!table.value("resolutions").isObject()
                        ||serialize(table).size()>MaxBytes){*error="invalid acquisition source baseline";return false;}
                    if(version==2){
                        const auto packed=table.value("generated").toObject();
                        const auto size=packed["bytes"].toInteger(-1);
                        const auto encoded=packed["packed"];
                        const auto sha=packed["sha256"].toString().toLatin1();
                        if(packed.size()!=3||size<1||size>LocalForwardConfigStore::MaximumChannelBaselineBytes
                            ||!encoded.isString()||encoded.toString().isEmpty()
                            ||encoded.toString().size()>((size+2)/3)*4
                            ||sha.size()!=64||QByteArray::fromHex(sha).toHex()!=sha){
                            *error="invalid compressed acquisition source baseline";return false;}
                    }
                    continue;
                }
                if (key == "allowedClientAddresses") {
                    if (group != 2 || !v.isArray() || v.toArray().isEmpty() || v.toArray().size() > 64) { *error = "invalid allowed client addresses"; return false; }
                    for (const auto &address : v.toArray()) if (!address.isString() || address.toString().size() > 45) { *error = "invalid allowed client address"; return false; }
                    continue;
                }
                const bool stringField = key == "id" || key == "channelId" || key == "pointId"
                    || key == "destinationId" || key == "name" || key == "protocol"
                    || key == "mmsReference" || key == "mmsType" || key == "type" || key == "unit" || key == "sourceSheet" || key == "timeZone" || key == "localAddress"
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
            const auto idText=id.toString();
            if(!last.isEmpty()&&idText<last)sorted=false;
            last=idText;ids.insert(idText);
        }
        if(!sorted) {
            QList<QJsonObject> rows;rows.reserve(array.size());
            for(const auto &row:array)rows.append(row.toObject());
            std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) {
                return a.value("id").toString() < b.value("id").toString();
            });
            QJsonArray ordered;for(const auto &row:rows)ordered.append(row);
            output->insert(Names[group],ordered);
        }
        if (group == 0) channelIds = ids;
        else if (group == 1) pointIds = ids;
        else if (group == 2) destinationIds = ids;
    }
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
    const auto hash=digest(normalized,&error);
    if(hash.isEmpty())return failure(Status::Invalid,error);
    return {Status::Ok, {normalized, hash, 0}, {}};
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
    } else if (schema != 1 && schema != 2) { *error = "unsupported database version"; return false; }
    if (schema < 2) {
        if (!db.transaction()) { *error="cannot begin draft schema transaction"; return false; }
        if (!execute(db, "CREATE TABLE configuration_drafts (ordinal INTEGER PRIMARY KEY AUTOINCREMENT, id TEXT UNIQUE NOT NULL, base_generation INTEGER NOT NULL CHECK(base_generation>=0), sha256 TEXT NOT NULL, data BLOB NOT NULL, state TEXT NOT NULL CHECK(state IN ('draft','publishing','published','failed')), published_generation INTEGER)")
            || !execute(db,"PRAGMA user_version=2") || !db.commit()) {
            db.rollback(); *error="cannot migrate draft schema"; return false;
        }
    }
    QSqlQuery drafts(db);
    if (!drafts.exec("SELECT id,base_generation,sha256,data,state,published_generation FROM configuration_drafts LIMIT 0")) {
        *error="draft schema unavailable"; return false;
    }
    drafts.finish();
    // The MCP extension has its own schema version. Older binaries can still
    // open the unchanged v2 configuration schema during a program rollback.
    if (!db.transaction() ||
        !execute(db, "CREATE TABLE IF NOT EXISTS mcp_grant (id INTEGER PRIMARY KEY CHECK(id=1), schema_version INTEGER NOT NULL CHECK(schema_version=1), authz_version INTEGER NOT NULL, enabled INTEGER NOT NULL, actor TEXT NOT NULL)") ||
        !execute(db, "INSERT OR IGNORE INTO mcp_grant VALUES(1,1,0,0,'')") ||
        !execute(db, "CREATE TABLE IF NOT EXISTS mcp_audit (ordinal INTEGER PRIMARY KEY, time TEXT NOT NULL, action TEXT NOT NULL, actor TEXT NOT NULL, authz_version INTEGER NOT NULL, job_id TEXT UNIQUE, receipt BLOB)") ||
        !db.commit()) {
        db.rollback(); *error="cannot migrate MCP schema"; return false;
    }
    const auto result = read();
    if (!result.ok()) { *error = result.error; return false; }
    return true;
}

std::optional<bool> LocalForwardConfigStore::withUnconfiguredInstance(const std::function<void()> &action) {
    if(!d->onOwner()||!d->db.isOpen())return {};
    auto &db=d->db;if(!execute(db,"BEGIN IMMEDIATE"))return {};
    struct Rollback {QSqlDatabase &db;~Rollback(){db.rollback();}} rollback{db};
    QSqlQuery q(db);
    if(!q.exec("SELECT generation,sha256 FROM metadata WHERE id=1")||!q.next())return {};
    const bool original=q.value(0).toLongLong()==0&&q.value(1).toByteArray()==digest(emptyConfiguration());q.finish();
    if(!original)return false;
    for(const auto &table:QStringList{"channels","points","destinations","mappings","configuration_drafts"}){
        if(!q.exec("SELECT 1 FROM "+table+" LIMIT 1"))return {};if(q.next())return false;q.finish();
    }
    action();return true;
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

LocalForwardConfigStore::Result LocalForwardConfigStore::replace(
    const QJsonObject &configuration, qint64 expectedGeneration, const QString &draftId, bool rebuild) {
    if (!d->onOwner() || !d->db.isOpen()) return failure(Status::Unavailable, "configuration database unavailable");
    QJsonObject normalized; QString error;
    if (!normalize(configuration, &normalized, &error) || expectedGeneration < 0) return failure(Status::Invalid, error);
    auto current = read(); if (!current.ok()) return current;
    if (current.snapshot.generation != expectedGeneration) return failure(Status::Conflict, "configuration generation changed");
    const auto hash = digest(normalized,&error);
    if(hash.isEmpty())return failure(Status::Invalid,error);
    if (rebuild && (!validDraftId(draftId) || std::any_of(Names.begin(), Names.end(),
          [&](const auto &name){return !normalized.value(name).toArray().isEmpty();})))
        return failure(Status::Invalid, "REBUILD_CONFIGURATION_INVALID");
    if (!rebuild && hash == current.snapshot.sha256 && draftId.isEmpty()) return current;
    if ((rebuild || hash != current.snapshot.sha256) && expectedGeneration == std::numeric_limits<qint64>::max())
        return failure(Status::Unavailable, "configuration generation exhausted");
    auto &db = d->db;
    if (!db.transaction()) return failure(Status::Unavailable, "cannot begin configuration transaction");
    const auto fail = [&]() { db.rollback(); return failure(Status::Unavailable, "cannot commit configuration"); };
    if (rebuild) {
        QSqlQuery check(db);
        if (!check.exec("SELECT 1 FROM configuration_drafts WHERE state='publishing' LIMIT 1")) return fail();
        if (check.next()) { db.rollback(); return failure(Status::Conflict, "REBUILD_PUBLICATION_PENDING"); }
        check.finish();
        if (!execute(db, "DELETE FROM configuration_drafts")) return fail();
        QSqlQuery receipt(db);
        receipt.prepare("INSERT INTO configuration_drafts(id,base_generation,sha256,data,state,published_generation) "
                        "VALUES(?,?,?,?,'published',?)");
        for (const QVariant &value : QVariantList{draftId, expectedGeneration, QString::fromLatin1(hash),
                                                   serialize(normalized), expectedGeneration + 1})
            receipt.addBindValue(value);
        if (!receipt.exec()) return fail();
    } else if (!draftId.isEmpty()) {
        QSqlQuery draft(db);
        draft.prepare("UPDATE configuration_drafts SET state='published',published_generation=? WHERE id=? AND state='publishing' AND base_generation=? AND sha256=?");
        draft.addBindValue(hash == current.snapshot.sha256 ? expectedGeneration : expectedGeneration+1);
        draft.addBindValue(draftId); draft.addBindValue(expectedGeneration); draft.addBindValue(QString::fromLatin1(hash));
        if (!draft.exec() || draft.numRowsAffected()!=1) { db.rollback(); return failure(Status::Conflict,"DRAFT_CONFLICT"); }
        if (hash == current.snapshot.sha256) {
            // Lock/check the baseline in the same transaction, including no-op publications.
            QSqlQuery check(db); check.prepare("SELECT generation,sha256 FROM metadata WHERE id=1");
            if (!check.exec() || !check.next() || check.value(0).toLongLong()!=expectedGeneration || check.value(1).toByteArray()!=hash) return fail();
            check.finish(); if (!db.commit()) return fail(); return current;
        }
    }
    current.snapshot.configuration={};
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

bool LocalForwardConfigStore::validDraftId(const QString &id) {
    return id.size()==36 && !QUuid(id).isNull() && QUuid(id).toString(QUuid::WithoutBraces)==id;
}
LocalForwardConfigStore::DraftResult LocalForwardConfigStore::readDraft(const QString &id,bool includeConfiguration) {
    if (!d->onOwner() || !d->db.isOpen()) return {Status::Unavailable,{},"DRAFT_STORAGE_UNAVAILABLE"};
    if (!validDraftId(id)) return {Status::Invalid,{},"DRAFT_ID_INVALID"};
    QSqlQuery q(d->db);
    q.prepare(QStringLiteral("SELECT base_generation,sha256,%1,state,published_generation,EXISTS(SELECT 1 FROM mcp_audit WHERE job_id=configuration_drafts.id),length(data) FROM configuration_drafts WHERE id=?")
              .arg(includeConfiguration?QStringLiteral("data"):QStringLiteral("NULL")));
    q.addBindValue(id);
    if (!q.exec()) return {Status::Unavailable,{},"DRAFT_READ_FAILED"};
    if (!q.next()) return {Status::Conflict,{},"DRAFT_NOT_FOUND"};
    const auto sha=q.value(1).toByteArray();
    const auto size=q.value(6).toLongLong();
    const auto base=q.value(0).toLongLong(), published=q.value(4).isNull()?-1:q.value(4).toLongLong();
    const auto state=q.value(3).toString();
    if(size<=0||size>MaxBytes||sha.size()!=64||std::any_of(sha.cbegin(),sha.cend(),[](char c){return !(c>='0'&&c<='9')&&!(c>='a'&&c<='f');})
        || base<0 || !QStringList{"draft","publishing","published","failed"}.contains(state)
        || (state=="published" ? (published<base || (published>base && published-base!=1)) : published!=-1))
        return {Status::Unavailable,{},"DRAFT_INTEGRITY_FAILED"};
    Snapshot candidate{{},sha,0};
    if(includeConfiguration) {
        const auto bytes=q.value(2).toByteArray();
        QJsonParseError error;const auto doc=QJsonDocument::fromJson(bytes,&error);
        const auto checked=validate(doc.object());
        if(error.error!=QJsonParseError::NoError||!checked.ok()||checked.snapshot.sha256!=sha)
            return {Status::Unavailable,{},"DRAFT_INTEGRITY_FAILED"};
        candidate=checked.snapshot;
    }
    return {Status::Ok,{id,state,candidate,base,published,q.value(5).toBool()},{}};
}
std::optional<LocalForwardConfigStore::McpGrant> LocalForwardConfigStore::mcpGrant() {
    if (!d->onOwner() || !d->db.isOpen()) return std::nullopt;
    QSqlQuery q(d->db);
    if (!q.exec("SELECT authz_version,enabled,actor FROM mcp_grant WHERE id=1 AND schema_version=1") || !q.next())
        return std::nullopt;
    return McpGrant{q.value(0).toLongLong(),q.value(2).toString(),q.value(1).toBool()};
}

bool LocalForwardConfigStore::setMcpGrant(bool enabled, const QString &actor) {
    if (!d->onOwner() || !d->db.isOpen() || actor.isEmpty() || !d->db.transaction()) return false;
    auto &db=d->db;
    QSqlQuery change(db);
    change.prepare("UPDATE mcp_grant SET authz_version=authz_version+1,enabled=?,actor=? WHERE id=1 AND schema_version=1 AND authz_version<9223372036854775807");
    change.addBindValue(enabled);
    change.addBindValue(actor);
    const bool changed=change.exec() && change.numRowsAffected()==1;
    change.finish();
    const auto grant=changed ? mcpGrant() : std::nullopt;
    QSqlQuery audit(db);
    audit.prepare("INSERT INTO mcp_audit(time,action,actor,authz_version) VALUES(?,?,?,?)");
    audit.addBindValue(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    audit.addBindValue(enabled ? "mcp.enable" : "mcp.revoke");
    audit.addBindValue(actor);
    audit.addBindValue(grant ? grant->version : 0);
    if (!grant || !audit.exec() || !db.commit()) { db.rollback(); return false; }
    return true;
}

std::optional<QJsonObject> LocalForwardConfigStore::mcpReceipt(const QString &id) {
    if (!d->onOwner() || !d->db.isOpen() || !validDraftId(id)) return std::nullopt;
    QSqlQuery q(d->db);
    q.prepare("SELECT receipt FROM mcp_audit WHERE job_id=? AND action='mcp.save-draft'");
    q.addBindValue(id);
    if (!q.exec()) return std::nullopt;
    if (!q.next()) return QJsonObject{};
    const auto value=QJsonDocument::fromJson(q.value(0).toByteArray()).object();
    return value.isEmpty() ? std::nullopt : std::optional<QJsonObject>(value);
}

LocalForwardConfigStore::DraftResult LocalForwardConfigStore::saveDraft(const QString &id, const QJsonObject &configuration, qint64 base, const McpSave *mcp) {
    if (!d->onOwner() || !d->db.isOpen()) return {Status::Unavailable,{},"DRAFT_STORAGE_UNAVAILABLE"};
    const auto candidate=validate(configuration);
    if (!validDraftId(id) || base<0) return {Status::Invalid,{},"DRAFT_INVALID"};
    if (!candidate.ok()) return {Status::Invalid,{},candidate.error.startsWith("LOCAL_")?candidate.error:"DRAFT_INVALID"};
    if (mcp && candidate.snapshot.sha256!=mcp->sha256) return {Status::Conflict,{},"PLAN_DIGEST_CHANGED"};
    const auto existing=readDraft(id,false);
    if (existing.ok()) {
        if (mcp) return {Status::Conflict,{},"DRAFT_ID_REUSED"};
        if (existing.draft.baseGeneration==base && existing.draft.candidate.sha256==candidate.snapshot.sha256) return readDraft(id);
        return {Status::Conflict,{},"DRAFT_ID_REUSED"};
    }
    if (existing.error!="DRAFT_NOT_FOUND") return existing;
    auto &db=d->db;
    if (!db.transaction()) return {Status::Unavailable,{},"DRAFT_SAVE_FAILED"};
    const auto fail=[&](Status status,const QString &code) { db.rollback(); return DraftResult{status,{},code}; };
    QSqlQuery meta(db);
    if (!meta.exec("SELECT generation FROM metadata WHERE id=1") || !meta.next()) return fail(Status::Unavailable,"DRAFT_SAVE_FAILED");
    if (meta.value(0).toLongLong()!=base) return fail(Status::Conflict,"GENERATION_CONFLICT");
    meta.finish();
    if (mcp) {
        const auto grant=mcpGrant();
        if (!grant || !grant->enabled || grant->version!=mcp->grantVersion)
            return fail(Status::Conflict,"MCP_GRANT_CHANGED");
        if (!mcp->parentDraftId.isEmpty()) {
            const auto parent=readDraft(mcp->parentDraftId);
            if (!parent.ok() || parent.draft.state!="draft" || parent.draft.baseGeneration!=base ||
                parent.draft.candidate.sha256!=mcp->parentSha256)
                return fail(Status::Conflict,"BASE_DRAFT_CHANGED");
        }
        QSqlQuery audit(db);
        audit.prepare("INSERT INTO mcp_audit(time,action,actor,authz_version,job_id,receipt) VALUES(?,'mcp.save-draft',?,?,?,?)");
        audit.addBindValue(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
        audit.addBindValue(grant->actor); audit.addBindValue(grant->version);
        audit.addBindValue(id); audit.addBindValue(serialize(mcp->receipt));
        if (!audit.exec()) return fail(Status::Unavailable,"MCP_AUDIT_FAILED");
    }
    const auto bytes=serialize(candidate.snapshot.configuration);
    for (;;) {
        QSqlQuery budget(db);
        if (!budget.exec("SELECT count(*),coalesce(sum(length(data)),0) FROM configuration_drafts") || !budget.next()) return fail(Status::Unavailable,"DRAFT_SAVE_FAILED");
        const bool fits=budget.value(0).toInt()<16 && budget.value(1).toLongLong()+bytes.size()<=MaximumDraftBytes;
        budget.finish(); if (fits) break;
        QSqlQuery prune(db);
        if (!prune.exec("DELETE FROM configuration_drafts WHERE ordinal=(SELECT min(ordinal) FROM configuration_drafts WHERE state IN ('published','failed'))")) return fail(Status::Unavailable,"DRAFT_SAVE_FAILED");
        if (prune.numRowsAffected()!=1) return fail(Status::Conflict,"DRAFT_CAPACITY_EXCEEDED");
    }
    QSqlQuery insert(db); insert.prepare("INSERT INTO configuration_drafts(id,base_generation,sha256,data,state) VALUES(?,?,?,?,'draft')");
    insert.addBindValue(id); insert.addBindValue(base); insert.addBindValue(QString::fromLatin1(candidate.snapshot.sha256)); insert.addBindValue(bytes);
    if (!insert.exec() || !db.commit()) return fail(Status::Unavailable,"DRAFT_SAVE_FAILED");
    return {Status::Ok,{id,"draft",candidate.snapshot,base,-1},{}};
}
LocalForwardConfigStore::DraftResult LocalForwardConfigStore::claimDraft(const QString &id) {
    const auto result=readDraft(id); if (!result.ok()) return result;
    if (result.draft.state!="draft") return {Status::Conflict,result.draft,"DRAFT_ALREADY_DISPATCHED"};
    QSqlQuery q(d->db);
    q.prepare("UPDATE configuration_drafts SET state='publishing' WHERE id=? AND state='draft' AND base_generation=(SELECT generation FROM metadata WHERE id=1)"); q.addBindValue(id);
    if (!q.exec()) return {Status::Unavailable,result.draft,"DRAFT_CLAIM_FAILED"};
    if (q.numRowsAffected()!=1) return {Status::Conflict,result.draft,"GENERATION_CONFLICT"};
    auto claimed=result; claimed.draft.state="publishing"; return claimed;
}
LocalForwardConfigStore::DraftListResult LocalForwardConfigStore::listDrafts() {
    if(!d->onOwner()||!d->db.isOpen())return {Status::Unavailable,{},"DRAFT_STORAGE_UNAVAILABLE"};
    auto &db=d->db;if(!db.transaction())return {Status::Unavailable,{},"DRAFT_LIST_FAILED"};
    QSqlQuery q(db);QStringList ids;
    if(!q.exec("SELECT id FROM configuration_drafts ORDER BY ordinal DESC LIMIT 17")){db.rollback();return {Status::Unavailable,{},"DRAFT_LIST_FAILED"};}
    while(q.next())ids.append(q.value(0).toString());q.finish();
    if(ids.size()>16){db.rollback();return {Status::Unavailable,{},"DRAFT_CAPACITY_EXCEEDED"};}
    QList<Draft> drafts;
    for(const auto &id:ids){auto value=readDraft(id,false);if(!value.ok()){db.rollback();return {value.status,{},value.error};}
        value.draft.candidate.configuration={};drafts.append(std::move(value.draft));}
    if(!db.commit()){db.rollback();return {Status::Unavailable,{},"DRAFT_LIST_FAILED"};}
    return {Status::Ok,drafts,{}};
}
LocalForwardConfigStore::DraftResult LocalForwardConfigStore::discardDraft(const QString &id,qint64 base,const QByteArray &sha) {
    const auto current=readDraft(id);if(!current.ok())return current;
    if(current.draft.baseGeneration!=base||current.draft.candidate.sha256!=sha||!QStringList{"draft","failed"}.contains(current.draft.state))
        return {Status::Conflict,current.draft,"DRAFT_DISCARD_CONFLICT"};
    QSqlQuery q(d->db);q.prepare("DELETE FROM configuration_drafts WHERE id=? AND base_generation=? AND sha256=? AND state IN ('draft','failed')");
    q.addBindValue(id);q.addBindValue(base);q.addBindValue(QString::fromLatin1(sha));
    if(!q.exec())return {Status::Unavailable,current.draft,"DRAFT_DISCARD_FAILED"};
    if(q.numRowsAffected()!=1)return {Status::Conflict,current.draft,"DRAFT_DISCARD_CONFLICT"};
    return {Status::Ok,current.draft,{}};
}
bool LocalForwardConfigStore::failDraft(const QString &id) {
    if (!d->onOwner() || !d->db.isOpen() || !validDraftId(id)) return false;
    QSqlQuery q(d->db); q.prepare("UPDATE configuration_drafts SET state='failed' WHERE id=? AND state IN ('draft','publishing')"); q.addBindValue(id);
    return q.exec() && q.numRowsAffected()==1;
}
} // namespace PowerCommForwarder
