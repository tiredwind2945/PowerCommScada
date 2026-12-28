#include "InstanceStorageImagePrivate.h"
#include "InstanceStoragePrivate.h"
#include "../infrastructure/MySqlDriverRegistration.h"
#include "../infrastructure/RecoveryObservationStoragePrivate.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
#include "powercommscada/persistence/mysql/MySqlInstanceInstallation.h"
#include "powercommscada/persistence/mysql/MySqlMigrationRunner.h"
#include "powercommscada/persistence/mysql/MySqlMigrations.h"
#include "powercommscada/project/PlainInstanceRecords.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QUuid>
#include <unistd.h>
#include <fcntl.h>

namespace powercommscada::persistence::mysql {
namespace {
using namespace package_snapshot;
constexpr quint64 RowLimit=512ULL*1024*1024, SegmentLimit=64ULL*1024*1024;
QString quoted(const QString &name) {
    require(QRegularExpression(QStringLiteral("^[a-z][a-z0-9_]{0,63}$")).match(name).hasMatch(),"INSTANCE_STORAGE_IDENTIFIER_INVALID");
    return QStringLiteral("`")+name+QStringLiteral("`");
}
bool included(const QString &name) {
    return name!="iam_sessions"&&name!="control_resource_guards"&&!name.startsWith("powercommscada_schema_");
}
void command(QSqlDatabase &db,const QString &sql) {
    QSqlQuery q(db);require(q.exec(sql),"INSTANCE_STORAGE_SQL_FAILED");
}
void privatePath(const QString &path,bool exists) {
    QFileInfo info(path);
    require(info.isAbsolute()&&QDir::cleanPath(path)==path,"INSTANCE_STORAGE_PATH_INVALID");
    for(auto p=info;;p=QFileInfo(p.dir().absolutePath())) {
        require(!p.isSymLink(),"INSTANCE_STORAGE_PATH_INVALID");
        if(p.absoluteFilePath()==p.dir().absolutePath())break;
    }
    const auto parent=exists?info:QFileInfo(info.dir().absolutePath());
    require(parent.isDir()&&parent.ownerId()==uint(geteuid())
        &&!(parent.permissions()&(QFile::ReadGroup|QFile::WriteGroup|QFile::ExeGroup|QFile::ReadOther|QFile::WriteOther|QFile::ExeOther)),"INSTANCE_STORAGE_PATH_INVALID");
}
void durable(QFile &f) { require(f.flush()&&::fsync(f.handle())==0,"INSTANCE_STORAGE_SYNC_FAILED"); }
QByteArray readFile(const QString &path,quint64 limit) {
    QFileInfo info(path);QFile file(path);
    require(info.isFile()&&!info.isSymLink()&&info.ownerId()==uint(geteuid())&&quint64(info.size())<=limit
        &&!(info.permissions()&(QFile::ReadGroup|QFile::WriteGroup|QFile::ReadOther|QFile::WriteOther))
        &&file.open(QIODevice::ReadOnly),"INSTANCE_STORAGE_FILE_INVALID");
    const auto bytes=file.readAll();require(file.error()==QFile::NoError,"INSTANCE_STORAGE_READ_FAILED");return bytes;
}
void writeFile(const QString &path,const QByteArray &bytes) {
    QFile f(path);require(f.open(QIODevice::WriteOnly|QIODevice::NewOnly)&&f.setPermissions(QFile::ReadOwner|QFile::WriteOwner)
        &&f.write(bytes)==bytes.size(),"INSTANCE_STORAGE_WRITE_FAILED");durable(f);
}
bool binary(const QString &type) {
    static const QSet<QString> types{"binary","varbinary","tinyblob","blob","mediumblob","longblob","bit"};return types.contains(type);
}
QJsonArray schema(QSqlDatabase &db) {
    QSqlQuery q(db);
    require(q.exec("SELECT COUNT(*) FROM information_schema.TRIGGERS WHERE TRIGGER_SCHEMA=DATABASE()")&&q.next()&&number(q.value(0))==0,"INSTANCE_STORAGE_TRIGGER_UNSUPPORTED");
    require(q.exec("SELECT COUNT(*) FROM information_schema.TABLES WHERE TABLE_SCHEMA=DATABASE() AND (TABLE_TYPE<>'BASE TABLE' OR ENGINE<>'InnoDB')")&&q.next()&&number(q.value(0))==0,"INSTANCE_STORAGE_ENGINE_UNSUPPORTED");
    QStringList found;
    require(q.exec("SELECT TABLE_NAME FROM information_schema.TABLES WHERE TABLE_SCHEMA=DATABASE() ORDER BY TABLE_NAME"),"INSTANCE_STORAGE_SCHEMA_FAILED");
    while(q.next())found.append(q.value(0).toString());
    auto expected=instanceStorageTables();expected.sort();require(found==expected,"INSTANCE_STORAGE_SCHEMA_INCOMPLETE");
    QJsonArray tables;
    for(const auto &table:expected) {
        QJsonArray columns,keys,foreign; q.prepare("SELECT COLUMN_NAME,DATA_TYPE,COLUMN_TYPE,IS_NULLABLE,COALESCE(COLLATION_NAME,''),EXTRA FROM information_schema.COLUMNS WHERE TABLE_SCHEMA=DATABASE() AND TABLE_NAME=? ORDER BY ORDINAL_POSITION");q.addBindValue(table);
        require(q.exec(),"INSTANCE_STORAGE_SCHEMA_FAILED");
        while(q.next()) {
            const auto name=q.value(0).toString(),type=q.value(1).toString();quoted(name);
            static const QSet<QString> allowed{"tinyint","smallint","mediumint","int","bigint","decimal","float","double","char","varchar","tinytext","text","mediumtext","longtext","json","date","datetime","timestamp","time","year","enum","set"};
            require(allowed.contains(type)||binary(type),"INSTANCE_STORAGE_COLUMN_TYPE_UNSUPPORTED");
            require(q.value(5).toString().isEmpty()||q.value(5).toString()=="auto_increment"
                ||q.value(5).toString()=="DEFAULT_GENERATED","INSTANCE_STORAGE_GENERATED_COLUMN_UNSUPPORTED");
            columns.append(QJsonObject{{"name",name},{"type",type},{"definition",q.value(2).toString()},
                {"nullable",q.value(3).toString()=="YES"},{"collation",q.value(4).toString()},{"extra",q.value(5).toString()}});
        }
        require(!columns.isEmpty(),"INSTANCE_STORAGE_SCHEMA_FAILED");
        q.prepare("SELECT COLUMN_NAME FROM information_schema.KEY_COLUMN_USAGE WHERE TABLE_SCHEMA=DATABASE() AND TABLE_NAME=? AND CONSTRAINT_NAME='PRIMARY' ORDER BY ORDINAL_POSITION");q.addBindValue(table);require(q.exec(),"INSTANCE_STORAGE_SCHEMA_FAILED");
        while(q.next())keys.append(q.value(0).toString());require(!keys.isEmpty(),"INSTANCE_STORAGE_PRIMARY_KEY_REQUIRED");
        q.prepare("SELECT CONSTRAINT_NAME,COLUMN_NAME,REFERENCED_TABLE_NAME,REFERENCED_COLUMN_NAME,REFERENCED_TABLE_SCHEMA FROM information_schema.KEY_COLUMN_USAGE WHERE TABLE_SCHEMA=DATABASE() AND TABLE_NAME=? AND REFERENCED_TABLE_NAME IS NOT NULL ORDER BY CONSTRAINT_NAME,ORDINAL_POSITION");q.addBindValue(table);require(q.exec(),"INSTANCE_STORAGE_SCHEMA_FAILED");
        while(q.next()) {
            require(q.value(4).toString()==db.databaseName(),"INSTANCE_STORAGE_EXTERNAL_FOREIGN_KEY");
            const auto referenced=q.value(2).toString();require(expected.contains(referenced),"INSTANCE_STORAGE_FOREIGN_KEY_INVALID");
            foreign.append(QJsonObject{{"constraint",q.value(0).toString()},{"column",q.value(1).toString()},
                {"table",referenced},{"referencedColumn",q.value(3).toString()}});
        }
        tables.append(QJsonObject{{"name",table},{"columns",columns},{"primaryKey",keys},{"foreignKeys",foreign},{"included",included(table)}});
    }
    return tables;
}
QString selectRows(const QJsonObject &table,bool includeObservationContext=false) {
    QStringList columns,order;
    for(const auto &v:table.value("columns").toArray()) {
        const auto c=v.toObject();const auto name=quoted(c.value("name").toString());
        columns.append(binary(c.value("type").toString())?"HEX("+name+")":"CAST("+name+" AS CHAR CHARACTER SET utf8mb4)");
    }
    // Only capture requests this extra value. The stream primary key bounds
    // the lookup and the image itself retains exactly the schema columns.
    if(includeObservationContext)
        columns.append("(SELECT s.context_bytes FROM recovery_observation_streams s "
                       "WHERE s.stream_id=recovery_observation_inputs.stream_id)");
    for(const auto &v:table.value("primaryKey").toArray())order.append(quoted(v.toString()));
    return "SELECT "+columns.join(',')+" FROM "+quoted(table.value("name").toString())+" ORDER BY "+order.join(',');
}

// Storage image v1 uses uppercase HEX for BLOBs. Keep it portable to a
// pre-compression reader, including the payload length checked on restore.
struct ObservationImageColumns {
    int stream=-1,record=-1,sha=-1,length=-1;
    explicit ObservationImageColumns(const QJsonObject &table) {
        if(table.value("name").toString()!=u"recovery_observation_inputs")return;
        const auto columns=table.value("columns").toArray();
        for(int i=0;i<columns.size();++i){
            const auto name=columns.at(i).toObject().value("name").toString();
            if(name==u"stream_id")stream=i;
            if(name==u"record_bytes")record=i;
            if(name==u"record_sha256")sha=i;
            if(name==u"payload_bytes")length=i;
        }
        require(stream>=0&&record>=0&&sha>=0&&length>=0,"INSTANCE_STORAGE_SCHEMA_MISMATCH");
    }
    QJsonArray portableRow(QJsonArray row,const QByteArray &dictionary={})const {
        if(record<0)return row;
        const auto hex=row.at(record).toString();
        require(!hex.isEmpty()&&hex.size()<=2*PowerComm::ForwardWire::Recovery::MaximumRecordBytes,
            "INSTANCE_STORAGE_OBSERVATION_INVALID");
        const auto stored=QByteArray::fromHex(hex.toLatin1());
        require(row.at(length).toString()==QString::number(stored.size()),"INSTANCE_STORAGE_OBSERVATION_INVALID");
        const auto raw=observation_storage::decode(stored,dictionary);
        require(!raw.isEmpty()&&digest(raw)==row.at(sha).toString().toLatin1(),"INSTANCE_STORAGE_OBSERVATION_INVALID");
        row[record]=QString::fromLatin1(raw.toHex().toUpper());
        row[length]=QString::number(raw.size());
        return row;
    }
};

struct ImageWriter {
    QString directory;QJsonArray tables;quint64 total=0,count=0;bool done=false;
    ~ImageWriter(){if(!done&&!directory.isEmpty())QDir(directory).removeRecursively();}
};
struct InstallationReceipt {
    QString path;
    QJsonObject value;
    void update(const QString &phase,const QString &diagnostic={}) {
        value.insert("phase",phase);value.insert("diagnostic",diagnostic);
        QSaveFile file(path);file.setDirectWriteFallback(false);
        const auto bytes=QJsonDocument(value).toJson(QJsonDocument::Compact);
        require(file.open(QIODevice::WriteOnly)&&file.setPermissions(QFile::ReadOwner|QFile::WriteOwner)
            &&file.write(bytes)==bytes.size()&&file.flush()&&::fsync(file.handle())==0&&file.commit(),"INSTANCE_INSTALL_RECEIPT_FAILED");
        const auto directory=QFileInfo(path).dir().absolutePath().toUtf8();const int fd=::open(directory.constData(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
        const bool synced=fd>=0&&::fsync(fd)==0;if(fd>=0)::close(fd);require(synced,"INSTANCE_INSTALL_RECEIPT_FAILED");
    }
};
void foreignKeys(QSqlDatabase &db,const QJsonArray &tables) {
    for(const auto &v:tables) {
        const auto table=v.toObject();QMap<QString,QJsonArray> groups;
        for(const auto &f:table.value("foreignKeys").toArray())groups[f.toObject().value("constraint").toString()].append(f);
        for(const auto &refs:groups) {
            QStringList equal,nonnull;
            for(const auto &r:refs) {
                const auto f=r.toObject();const auto left="a."+quoted(f.value("column").toString());
                nonnull.append(left+" IS NOT NULL");equal.append(left+"=b."+quoted(f.value("referencedColumn").toString()));
            }
            QSqlQuery q(db);
            require(q.exec("SELECT 1 FROM "+quoted(table.value("name").toString())+" a WHERE "+nonnull.join(" AND ")+" AND NOT EXISTS (SELECT 1 FROM "+quoted(refs[0].toObject().value("table").toString())+" b WHERE "+equal.join(" AND ")+") LIMIT 1")&&!q.next()&&!q.lastError().isValid(),"INSTANCE_STORAGE_FOREIGN_KEY_MISMATCH");
        }
    }
}
}
namespace package_snapshot {
void captureStorageImage(QSqlDatabase &db,const QString &directory,const PackageSnapshotOptions &options) {
    privatePath(directory,false);require(!QFileInfo::exists(directory),"INSTANCE_STORAGE_DIRECTORY_EXISTS");
    ImageWriter writer;require(QDir().mkdir(directory),"INSTANCE_STORAGE_DIRECTORY_FAILED");writer.directory=directory;
    require(QFile::setPermissions(directory,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner),"INSTANCE_STORAGE_PERMISSIONS_FAILED");
    command(db,"SET SESSION information_schema_stats_expiry=0");
    QDeadlineTimer deadline(options.timeoutMilliseconds);const auto description=schema(db);
    for(const auto &v:description) {
        auto table=v.toObject();const auto name=table.value("name").toString();
        QJsonArray segments;QCryptographicHash hash(QCryptographicHash::Sha256);quint64 count=0,bytes=0,segmentBytes=0;std::unique_ptr<QFile> file;
        QString next;
        if(included(name)) {
            const ObservationImageColumns observation(table);
            QSqlQuery seq(db);seq.prepare("SELECT AUTO_INCREMENT FROM information_schema.TABLES WHERE TABLE_SCHEMA=DATABASE() AND TABLE_NAME=?");seq.addBindValue(name);
            require(seq.exec()&&seq.next(),"INSTANCE_STORAGE_SCHEMA_FAILED");if(!seq.value(0).isNull())next=QString::number(number(seq.value(0)));
            QSqlQuery q(db);q.setForwardOnly(true);require(q.exec(selectRows(table,observation.stream>=0)),"INSTANCE_STORAGE_READ_FAILED");
            // Primary-key order groups records by stream. Keep a single
            // dictionary even when an instance contains many capture epochs.
            QString currentStream;
            QByteArray dictionary;
            while(q.next()) {
                require(!deadline.hasExpired(),"INSTANCE_STORAGE_TIMEOUT");QJsonArray row;
                for(int i=0;i<table.value("columns").toArray().size();++i)row.append(q.value(i).isNull()?QJsonValue(QJsonValue::Null):QJsonValue(q.value(i).toString()));
                if(observation.stream>=0&&row.at(observation.stream).toString()!=currentStream){
                    currentStream=row.at(observation.stream).toString();
                    const auto context=q.value(row.size()).toByteArray();
                    require(!context.isEmpty(),"INSTANCE_STORAGE_OBSERVATION_INVALID");
                    dictionary=observation_storage::streamDictionary(currentStream,context);
                }
                const auto data=QJsonDocument(observation.portableRow(std::move(row),dictionary)).toJson(QJsonDocument::Compact)+'\n';
                require(quint64(data.size())<=RowLimit&&quint64(data.size())<=options.maximumTotalBytes-writer.total&&writer.count<options.maximumRecords,"INSTANCE_STORAGE_CAPACITY");
                if(file&&segmentBytes+quint64(data.size())>SegmentLimit){durable(*file);file.reset();segmentBytes=0;}
                if(!file) {
                    require(segments.size()<10000,"INSTANCE_STORAGE_CAPACITY");const auto leaf=name+QStringLiteral(".%1.ndjson").arg(segments.size(),6,10,QLatin1Char('0'));
                    file=std::make_unique<QFile>(QDir(directory).filePath(leaf));require(file->open(QIODevice::WriteOnly|QIODevice::NewOnly)&&file->setPermissions(QFile::ReadOwner|QFile::WriteOwner),"INSTANCE_STORAGE_WRITE_FAILED");segments.append(leaf);
                }
                require(file->write(data)==data.size(),"INSTANCE_STORAGE_WRITE_FAILED");hash.addData(data);bytes+=data.size();segmentBytes+=data.size();writer.total+=data.size();++count;++writer.count;
            }
            require(!q.lastError().isValid(),"INSTANCE_STORAGE_READ_FAILED");
        }
        if(file)durable(*file);
        table.insert("segments",segments);table.insert("count",QString::number(count));table.insert("bytes",QString::number(bytes));
        table.insert("sha256",QString::fromLatin1(hash.result().toHex()));table.insert("nextSequence",next);writer.tables.append(table);
    }
    const auto data=QJsonDocument(QJsonObject{{"format","powercommscada.mysql-storage"},{"version",1},{"tables",writer.tables}}).toJson(QJsonDocument::Compact);
    require(data.size()<=1024*1024,"INSTANCE_STORAGE_CATALOG_LIMIT");writeFile(QDir(directory).filePath("catalog.json"),data);writer.done=true;
}
}
DbResult<IndependentInstanceInstallation> MySqlInstanceInstallation::install(const MySqlProbeConfig &config,QStringView password,const QString &recordsDirectory,const QString &storageDirectory,const QString &receiptPath,QStringView reviewPassword) {
    using R=DbResult<IndependentInstanceInstallation>;
    const auto connectionName=QStringLiteral("instance-install-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    QSqlDatabase db;
    std::unique_ptr<InstallationReceipt> receipt;
    const auto close=[&]{if(db.isValid()){db.rollback();db.close();db={};removeMySqlDatabase(connectionName);}};
    try {
        require(reviewPassword.isEmpty()||QRegularExpression(QStringLiteral("\\A[0-9a-f]{64}\\z")).match(reviewPassword.toString()).hasMatch(),"INSTANCE_REVIEW_PASSWORD_INVALID");
        const auto migrations=loadMySqlMigrations();require(bool(migrations)&&!migrations.value().isEmpty(),"INSTANCE_INSTALL_MIGRATIONS_INVALID");
        const auto version=migrations.value().last().logicalVersion;QString error;QJsonObject canonical;
        require(project::verifyPlainInstanceRecords(recordsDirectory,version,&canonical,&error),"INSTANCE_INSTALL_RECORDS_INVALID");
        privatePath(storageDirectory,true);
        const auto data=readFile(QDir(storageDirectory).filePath("catalog.json"),1024*1024);
        const auto document=QJsonDocument::fromJson(data);const auto image=document.object();
        require(document.toJson(QJsonDocument::Compact)==data&&image.size()==3&&image.value("format")=="powercommscada.mysql-storage"&&image.value("version")==1&&image.value("tables").isArray(),"INSTANCE_STORAGE_CATALOG_INVALID");
        require(MySqlConnectionProbe::isDriverAvailable(),"QMYSQL_DRIVER_MISSING");
        db=registerMySqlDatabase(connectionName);db.setHostName(config.host);db.setPort(config.port);db.setDatabaseName(config.databaseName);
        QStringList connectionOptions;
        for(const auto &part:config.connectOptions.split(';',Qt::SkipEmptyParts))
            if(!part.startsWith("MYSQL_OPT_CONNECT_TIMEOUT=")&&!part.startsWith("MYSQL_OPT_READ_TIMEOUT=")
                &&!part.startsWith("MYSQL_OPT_WRITE_TIMEOUT=")&&!part.startsWith("MYSQL_OPT_RECONNECT="))connectionOptions.append(part);
        connectionOptions.append({"MYSQL_OPT_CONNECT_TIMEOUT=5","MYSQL_OPT_READ_TIMEOUT=30","MYSQL_OPT_WRITE_TIMEOUT=30","MYSQL_OPT_RECONNECT=FALSE"});
        db.setConnectOptions(connectionOptions.join(';'));
        require(db.open(config.username,password.toString()),"INSTANCE_INSTALL_CONNECT_FAILED");
        const auto candidate="powercomm_restore_"+QUuid::createUuid().toString(QUuid::Id128);
        privatePath(receiptPath,false);
        // Persist candidate identity before CREATE. A lost response or process
        // exit can be inspected by the coordinator; the same receipt cannot
        // claim another install or silently create another candidate.
        writeFile(receiptPath,QByteArray("{}"));
        receipt=std::make_unique<InstallationReceipt>();receipt->path=receiptPath;
        const auto target=QJsonDocument(QJsonObject{{"host",config.host},{"port",int(config.port)},
            {"username",config.username}}).toJson(QJsonDocument::Compact);
        receipt->value={{"schemaVersion",1},{"database",candidate},{"sourceSchemaVersion",int(version)},
            {"inputSha256",QString::fromLatin1(digest(QJsonDocument(canonical).toJson(QJsonDocument::Compact)+data))},
            {"targetSha256",QString::fromLatin1(digest(target))},{"activationEligible",false}};
        receipt->update("creating");
        // No IF NOT EXISTS: successful CREATE proves exclusive ownership.
        command(db,"CREATE DATABASE "+quoted(candidate)+" CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs");
        receipt->update("migrating");
        MySqlMigrationOptions options;options.connection=config;options.connection.databaseName=candidate;options.actor="instance-independent-install";
        // DDL must use this offline installer's bounded connection policy,
        // not the source application's shorter interactive-query timeout.
        // Reconnection remains disabled: an unknown migration is inspected,
        // never silently replayed on another connection.
        options.connection.connectOptions=connectionOptions.join(';');
        // CREATE above established a new empty schema; there is no prior
        // candidate data to preserve. The verified source remains untouched.
        options.backupConfirmed=true;
        const auto migrated=MySqlMigrationRunner::apply(options,password,migrations.value());if(!migrated)throw Failure{migrated.error()};
        db.close();db.setDatabaseName(candidate);require(db.open(config.username,password.toString()),"INSTANCE_INSTALL_CONNECT_FAILED");
        command(db,"SET time_zone='+00:00'");command(db,"SET SESSION information_schema_stats_expiry=0");
        command(db,"SET SESSION sql_mode='STRICT_ALL_TABLES,NO_ZERO_DATE,NO_ZERO_IN_DATE,ERROR_FOR_DIVISION_BY_ZERO,NO_ENGINE_SUBSTITUTION'");
        const auto expected=schema(db);
        auto sourceTables=expected;
        if (canonical.value("sourceSchemaVersion")==QJsonValue(65) && version==66) {
            for (qsizetype index=0; index<sourceTables.size(); ++index) {
                if (sourceTables[index].toObject().value("name")==QJsonValue("history_automatic_cleanup")) {
                    sourceTables.removeAt(index);
                    break;
                }
            }
        }
        const auto tables=image.value("tables").toArray();
        require(tables.size()==sourceTables.size(),"INSTANCE_STORAGE_SCHEMA_MISMATCH");
        QSet<QString> declared{"catalog.json"};quint64 allBytes=0,allCount=0;
        for(int i=0;i<tables.size();++i) {
            auto t=tables[i].toObject();for(const auto *field:{"segments","count","bytes","sha256","nextSequence"})t.remove(field);
            require(t==sourceTables[i].toObject()&&tables[i].toObject().size()==10,"INSTANCE_STORAGE_SCHEMA_MISMATCH");
            const auto original=tables[i].toObject();bool sequenceColumn=false;
            for(const auto &column:t.value("columns").toArray())sequenceColumn|=column.toObject().value("extra")=="auto_increment";
            require(original.value("nextSequence").isString(),"INSTANCE_STORAGE_SEQUENCE_INVALID");
            if(sequenceColumn&&included(t.value("name").toString())) {
                bool valid=false;const auto next=original.value("nextSequence").toString();const auto n=next.toULongLong(&valid);
                require(valid&&n&&QString::number(n)==next,"INSTANCE_STORAGE_SEQUENCE_INVALID");
            } else require(original.value("nextSequence")=="","INSTANCE_STORAGE_SEQUENCE_INVALID");
        }
        command(db,"SET FOREIGN_KEY_CHECKS=0");command(db,"START TRANSACTION");
        receipt->update("installing");
        // New migrated candidate contains only repository-owned seed data.
        for(const auto &v:expected)if(included(v.toObject().value("name").toString()))command(db,"DELETE FROM "+quoted(v.toObject().value("name").toString()));
        QDeadlineTimer deadline(3600000);
        for(const auto &v:tables) {
            const auto table=v.toObject();const auto name=table.value("name").toString();const auto columns=table.value("columns").toArray();
            const ObservationImageColumns observation(table);
            QStringList names,holders;for(const auto &c:columns){names.append(quoted(c.toObject().value("name").toString()));holders.append(binary(c.toObject().value("type").toString())?"UNHEX(?)":"?");}
            QSqlQuery insert(db);require(insert.prepare("INSERT INTO "+quoted(name)+" ("+names.join(',')+") VALUES ("+holders.join(',')+")"),"INSTANCE_STORAGE_PREPARE_FAILED");
            QCryptographicHash hash(QCryptographicHash::Sha256);quint64 count=0,bytes=0;const auto segments=table.value("segments").toArray();
            require(table.value("segments").isArray()&&segments.size()<10000,"INSTANCE_STORAGE_SEGMENT_INVALID");
            for(int index=0;index<segments.size();++index) {
                const auto leaf=name+QStringLiteral(".%1.ndjson").arg(index,6,10,QLatin1Char('0'));
                require(segments[index]==leaf&&!declared.contains(leaf)&&declared.size()<10000&&included(name),"INSTANCE_STORAGE_SEGMENT_INVALID");declared.insert(leaf);
                const auto path=QDir(storageDirectory).filePath(leaf);QFileInfo info(path);QFile file(path);
                require(info.isFile()&&!info.isSymLink()&&quint64(info.size())<=RowLimit+SegmentLimit&&file.open(QIODevice::ReadOnly),"INSTANCE_STORAGE_FILE_INVALID");
                require(file.size()>0,"INSTANCE_STORAGE_SEGMENT_INVALID");
                while(!file.atEnd()) {
                    require(!deadline.hasExpired(),"INSTANCE_STORAGE_TIMEOUT");const auto line=file.readLine(RowLimit+2);
                    require(!line.isEmpty()&&line.endsWith('\n')&&quint64(line.size())<=RowLimit&&allBytes+quint64(line.size())<=10ULL*1024*1024*1024&&allCount<100000000,"INSTANCE_STORAGE_CAPACITY");
                    const auto rowDocument=QJsonDocument::fromJson(line);const auto row=rowDocument.array();
                    require(rowDocument.isArray()&&rowDocument.toJson(QJsonDocument::Compact)+'\n'==line&&row.size()==columns.size(),"INSTANCE_STORAGE_ROW_INVALID");
                    // Only canonical bytes are admissible here. A compressed
                    // image must not bypass the import's line/total budgets.
                    if(observation.record>=0)require(observation.portableRow(row)==row,"INSTANCE_STORAGE_OBSERVATION_INVALID");
                    for(int col=0;col<row.size();++col) {
                        const auto definition=columns[col].toObject();require(row[col].isString()||(row[col].isNull()&&definition.value("nullable").toBool()),"INSTANCE_STORAGE_ROW_TYPE_INVALID");
                        if(row[col].isString()&&binary(definition.value("type").toString())) {
                            const auto encoded=row[col].toString().toLatin1();require(encoded.size()%2==0&&QByteArray::fromHex(encoded).toHex().toUpper()==encoded,"INSTANCE_STORAGE_BINARY_INVALID");
                        }
                        insert.bindValue(col,row[col].isNull()?QVariant(QMetaType(QMetaType::QString)):QVariant(row[col].toString()));
                    }
                    require(insert.exec(),"INSTANCE_STORAGE_INSERT_FAILED");hash.addData(line);++count;++allCount;bytes+=line.size();allBytes+=line.size();
                }
                require(file.error()==QFile::NoError,"INSTANCE_STORAGE_READ_FAILED");
            }
            require(table.value("count")==QString::number(count)&&table.value("bytes")==QString::number(bytes)&&table.value("sha256")==QString::fromLatin1(hash.result().toHex()),"INSTANCE_STORAGE_DIGEST_MISMATCH");
            // Target migration receipts are generated by the target migration
            // runner and intentionally differ from the source. They are
            // independently verified by captureCurrentStorage below.
            if(name.startsWith("powercommscada_schema_"))continue;
            // Re-read through the target schema, detecting truncation, coercion,
            // changed JSON, floating-point values, defaults or lost binary bytes.
            QCryptographicHash readHash(QCryptographicHash::Sha256);quint64 readCount=0;QSqlQuery read(db);read.setForwardOnly(true);require(read.exec(selectRows(table)),"INSTANCE_STORAGE_READ_FAILED");
            while(read.next()) {QJsonArray row;for(int col=0;col<columns.size();++col)row.append(read.value(col).isNull()?QJsonValue(QJsonValue::Null):QJsonValue(read.value(col).toString()));readHash.addData(QJsonDocument(row).toJson(QJsonDocument::Compact)+'\n');++readCount;}
            require(!read.lastError().isValid()&&readCount==count&&readHash.result()==hash.result(),"INSTANCE_STORAGE_READBACK_MISMATCH_"+name.toUpper());
            for(const auto &column:columns)if(column.toObject().value("extra")=="auto_increment") {
                QSqlQuery maximum(db);require(maximum.exec("SELECT COALESCE(MAX("+quoted(column.toObject().value("name").toString())+"),0) FROM "+quoted(name))&&maximum.next(),"INSTANCE_STORAGE_SEQUENCE_INVALID");
                require(table.value("nextSequence").toString().toULongLong()>number(maximum.value(0)),"INSTANCE_STORAGE_SEQUENCE_INVALID");
            }
        }
        const auto actual=QDir(storageDirectory).entryList(QDir::AllEntries|QDir::Hidden|QDir::System|QDir::NoDotAndDotDot);
        require(QSet<QString>(actual.begin(),actual.end())==declared,"INSTANCE_STORAGE_UNDECLARED_FILE");
        foreignKeys(db,expected);command(db,"SET FOREIGN_KEY_CHECKS=1");
        receipt->update("verifying");
        std::map<QString,std::unique_ptr<QCryptographicHash>> hashes;QMap<QString,quint64> counts,sizes;
        for(const auto &p:canonical.value("participants").toArray())hashes[p.toObject().value("id").toString()]=std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);
        PackageSnapshotOptions capture;capture.timeoutMilliseconds=3600000;
        const auto captured=captureCurrentStorage(db,[&](QStringView id,QByteArrayView payload,QString *){
            const auto found=hashes.find(id.toString());if(found==hashes.end())return false;found->second->addData(payload);found->second->addData(QByteArrayView("\n",1));++counts[id.toString()];sizes[id.toString()]+=payload.size()+1;return true;
        },capture);
        for(const auto &p:canonical.value("participants").toArray()) {
            const auto item=p.toObject();const auto id=item.value("id").toString();
            require(item.value("recordCount")==QString::number(counts.value(id))&&item.value("bytes")==QString::number(sizes.value(id))
                &&item.value("sha256")==QString::fromLatin1(hashes.at(id)->result().toHex()),"INSTANCE_INSTALL_CODEC_READBACK_MISMATCH");
        }
        // Verify the original backup bytes before stripping execution authority.
        command(db,"UPDATE history_automatic_cleanup SET enabled=0 WHERE enabled=1");
        receipt->update("committing");command(db,"COMMIT");
        for(const auto &v:tables) {
            const auto t=v.toObject();const auto next=t.value("nextSequence").toString();
            if(next.isEmpty())continue;bool valid=false;const auto sequence=next.toULongLong(&valid);
            require(valid&&sequence&&QString::number(sequence)==next,"INSTANCE_STORAGE_SEQUENCE_INVALID");
            bool hasSequence=false;for(const auto &c:t.value("columns").toArray())hasSequence|=c.toObject().value("extra")=="auto_increment";
            require(hasSequence&&included(t.value("name").toString()),"INSTANCE_STORAGE_SEQUENCE_INVALID");
            command(db,"ALTER TABLE "+quoted(t.value("name").toString())+" AUTO_INCREMENT="+QString::number(sequence));
            QSqlQuery verified(db);verified.prepare("SELECT AUTO_INCREMENT FROM information_schema.TABLES WHERE TABLE_SCHEMA=DATABASE() AND TABLE_NAME=?");verified.addBindValue(t.value("name").toString());
            require(verified.exec()&&verified.next()&&number(verified.value(0))==sequence,"INSTANCE_STORAGE_SEQUENCE_READBACK_MISMATCH");
        }
        QString reviewUsername;
        if(!reviewPassword.isEmpty()) {
            reviewUsername="pc_review_"+QUuid::createUuid().toString(QUuid::Id128).left(20);
            receipt->value.insert("reviewUsername",reviewUsername);
            receipt->update("provisioning_review"); // Never retry CREATE after an unknown result.
            const auto account="'"+reviewUsername+"'@'%'";
            QSqlQuery user(db);user.prepare("CREATE USER "+account+" IDENTIFIED BY ?");user.addBindValue(reviewPassword.toString());
            require(user.exec(),"INSTANCE_REVIEW_ACCOUNT_FAILED");
            // Database-level GRANT patterns interpret '_' as a wildcard on
            // some MySQL configurations. Table-level grants bind exactly this
            // generated schema, independently of partial_revokes settings.
            for(const auto &table:expected)
                command(db,"GRANT SELECT ON "+quoted(candidate)+"."+quoted(table.toObject().value("name").toString())+" TO "+account);
            // Authentication appends use the existing audit-retirement locking
            // read. LOCK TABLES permits that read without granting UPDATE or
            // DELETE on immutable audit/business records. Escape database
            // patterns only when MySQL actually treats them as patterns.
            QSqlQuery grantMode(db);
            require(grantMode.exec("SELECT @@partial_revokes")&&grantMode.next(),"INSTANCE_REVIEW_GRANT_MODE_FAILED");
            auto grantDatabase=quoted(candidate);
            if(!grantMode.value(0).toBool())grantDatabase.replace("_","\\_");
            command(db,"GRANT LOCK TABLES ON "+grantDatabase+".* TO "+account);
            command(db,"GRANT INSERT,UPDATE ON "+quoted(candidate)+".iam_sessions TO "+account);
            command(db,"GRANT INSERT ON "+quoted(candidate)+".iam_administration_audit TO "+account);
        }
        receipt->value.insert("recordCount",QString::number(captured.recordCount));receipt->update("candidate_verified");
        close();return R::success({candidate,version,captured.recordCount,reviewUsername});
    } catch(const package_snapshot::Failure &f){close();if(receipt)try{receipt->update("failed",f.error.diagnosticCode);}catch(...){}return R::failure(f.error);}
    catch(...){close();if(receipt)try{receipt->update("failed","INSTANCE_INSTALL_INTERNAL_FAILURE");}catch(...){}return R::failure({DbErrorCode::Internal,QStringLiteral("独立恢复安装未完成"),QStringLiteral("INSTANCE_INSTALL_INTERNAL_FAILURE"),false});}
}
}
