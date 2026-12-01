#include "powercommscada/app/InstanceConfigurationStore.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QUuid>
#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace powercommscada::app {
namespace {
const QString Failure = QStringLiteral("实例设置无法核验，请检查本机配置；重新安装将清空旧实例");
struct Connection {
    QString name = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QSqlDatabase db;
    ~Connection() { if(db.isValid()){db.close();db={};QSqlDatabase::removeDatabase(name);} }
    bool open(const QString &file) {
        db=QSqlDatabase::addDatabase("QSQLITE",name);db.setDatabaseName(file);
        db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=1500;QSQLITE_OPEN_NOFOLLOW");
        if(!db.open())return false;
        QSqlQuery q(db);
        return q.exec("PRAGMA synchronous=FULL")&&q.exec("PRAGMA foreign_keys=ON");
    }
};
bool privateDirectory(const QString &directory) {
    if(!QDir::isAbsolutePath(directory)||QDir::cleanPath(directory)!=directory)return false;
    QFileInfo info(directory);
    for(auto current=info;current.absoluteFilePath()!="/";current=QFileInfo(current.absolutePath()))
        if(current.isSymLink())return false;
#ifdef Q_OS_UNIX
    struct stat s{};const auto path=QFile::encodeName(directory);
    return ::lstat(path.constData(),&s)==0&&S_ISDIR(s.st_mode)&&s.st_uid==::geteuid()&&(s.st_mode&0777)==0700;
#else
    return false; // Explicitly closed until the Windows ACL adapter is verified.
#endif
}
bool privateFile(const QString &file) {
#ifdef Q_OS_UNIX
    struct stat s{};const auto path=QFile::encodeName(file);
    return ::lstat(path.constData(),&s)==0&&S_ISREG(s.st_mode)&&s.st_uid==::geteuid()&&(s.st_mode&0777)==0600&&s.st_nlink==1;
#else
    return false;
#endif
}
QJsonObject state(QSqlDatabase &db) {
    QSqlQuery q(db);
    if(!q.exec("PRAGMA user_version")||!q.next()||q.value(0).toInt()!=2)return {};
    if(!q.exec("PRAGMA quick_check")||!q.next()||q.value(0).toString()!="ok")return {};
    if(!q.exec("SELECT instance_id,settings,business,version,phase,operation_id,code FROM instance WHERE id=1")||!q.next())return {};
    const auto settings=QJsonDocument::fromJson(q.value(1).toByteArray());
    const auto business=q.value(2).toString(),phase=q.value(4).toString();const auto version=q.value(3).toLongLong();
    if(!settings.isObject()||!QSet<QString>{"unconfigured","selected","preparing","starting","failed","running"}.contains(phase)
        ||(version==0?(business!=""||phase!="unconfigured"):(version<1||!QSet<QString>{"forward","auxiliary","central"}.contains(business)))
        ||q.value(0).toString().isEmpty()||(version>0&&q.value(5).toString().isEmpty()))return {};
    QJsonObject result{{"schemaVersion","1"},{"instanceId",q.value(0).toString()},{"settings",settings.object()},
        {"business",business.isEmpty()?QJsonValue(QJsonValue::Null):QJsonValue(business)},
        {"version",QString::number(version)},{"phase",phase},{"operationId",q.value(5).toString()},{"code",q.value(6).toString()}};
    q.prepare("SELECT business,version,status,code FROM operations WHERE operation_id=?");q.addBindValue(result.value("operationId").toString());
    if(!q.exec())return {};
    if(version>0){
        if(!q.next())return {};const auto status=q.value(2).toString();const auto operationVersion=q.value(1).toLongLong();
        if(!QSet<QString>{"pending","completed","failed"}.contains(status)||operationVersion<=0
            ||(status=="failed"?operationVersion!=version-1:operationVersion!=version||q.value(0).toString()!=business))return {};
        result.insert("operationBusiness",q.value(0).toString());result.insert("operationVersion",QString::number(operationVersion));result.insert("operationStatus",status);result.insert("operationCode",q.value(3).toString());
    }
    return result;
}
}
InstanceConfigurationStore::InstanceConfigurationStore(QString directory):m_directory(std::move(directory)){}
bool InstanceConfigurationStore::open(bool initialize,const QJsonObject &settings,QString *error) const {
    if(error)*error=Failure;
    if(!privateDirectory(m_directory))return false;
    const auto file=QDir(m_directory).filePath("instance.sqlite");
    if(initialize) {
        if(!QDir(m_directory).entryList(QDir::AllEntries|QDir::Hidden|QDir::System|QDir::NoDotAndDotDot).isEmpty())return false;
#ifdef Q_OS_UNIX
        const auto name=QFile::encodeName(file);int fd=::open(name.constData(),O_CREAT|O_EXCL|O_RDWR|O_NOFOLLOW|O_CLOEXEC,0600);
        if(fd<0)return false;::close(fd);
#else
        return false;
#endif
        Connection c;if(!c.open(file)||!c.db.transaction())return false;QSqlQuery q(c.db);
        if(!q.exec("CREATE TABLE instance(id INTEGER PRIMARY KEY CHECK(id=1),instance_id TEXT NOT NULL,settings BLOB NOT NULL,business TEXT NOT NULL DEFAULT '',version INTEGER NOT NULL DEFAULT 0 CHECK(version>=0),phase TEXT NOT NULL,operation_id TEXT NOT NULL DEFAULT '',code TEXT NOT NULL DEFAULT '')")
            ||!q.exec("CREATE TABLE operations(operation_id TEXT PRIMARY KEY,business TEXT NOT NULL,version INTEGER NOT NULL,time_utc TEXT NOT NULL,evidence BLOB NOT NULL DEFAULT '',status TEXT NOT NULL DEFAULT 'completed',previous_business TEXT NOT NULL DEFAULT '',code TEXT NOT NULL DEFAULT '')")
            ||!q.exec("CREATE TABLE audit(sequence INTEGER PRIMARY KEY,operation_id TEXT NOT NULL,action TEXT NOT NULL,time_utc TEXT NOT NULL)")
            ||!q.exec("CREATE TABLE project_rebuild (slot INTEGER PRIMARY KEY CHECK(slot=1), operation_id TEXT NOT NULL, "
                       "operation_json BLOB NOT NULL, stage TEXT NOT NULL, code TEXT NOT NULL)")
            ||!q.exec("PRAGMA user_version=2"))return false;
        q.prepare("INSERT INTO instance(id,instance_id,settings,phase) VALUES(1,?,?,'unconfigured')");
        q.addBindValue(QUuid::createUuid().toString(QUuid::WithoutBraces));q.addBindValue(QJsonDocument(settings).toJson(QJsonDocument::Compact));
        if(!q.exec()||!c.db.commit())return false;
    }
    if(!privateFile(file))return false;
    QString detail;const auto current=read(&detail);
    if(current.isEmpty()||current.value("settings").toObject()!=settings)return false;
    if (current.value("business") == QStringLiteral("auxiliary")) {
        Connection connection;
        if (!connection.open(file)) return false;
        QSqlQuery query(connection.db);
        if (!query.exec("CREATE TABLE IF NOT EXISTS project_rebuild ("
                        "slot INTEGER PRIMARY KEY CHECK(slot=1), operation_id TEXT NOT NULL, "
                        "operation_json BLOB NOT NULL, stage TEXT NOT NULL, code TEXT NOT NULL)"))
            return false;
    }
    if(error)error->clear();return true;
}
QJsonObject InstanceConfigurationStore::read(QString *error) const {
    if(error)*error=Failure;const auto file=QDir(m_directory).filePath("instance.sqlite");
    if(!privateDirectory(m_directory)||!privateFile(file))return {};
    Connection c;if(!c.open(file))return {};auto result=state(c.db);if(!result.isEmpty()&&error)error->clear();return result;
}
QJsonObject InstanceConfigurationStore::select(const QString &business,const QString &operationId,QString *error) const {
    if(error)*error=Failure;
    if(!QSet<QString>{"forward","auxiliary","central"}.contains(business)
        ||!QRegularExpression("^[A-Za-z0-9][A-Za-z0-9._:-]{0,127}$").match(operationId).hasMatch())return {};
    const auto file=QDir(m_directory).filePath("instance.sqlite");if(!privateDirectory(m_directory)||!privateFile(file))return {};
    Connection c;if(!c.open(file))return {};QSqlQuery q(c.db);if(!q.exec("BEGIN IMMEDIATE"))return {};
    const auto current=state(c.db);if(current.isEmpty())return {};
    if(current.value("version")!="0") {
        if(current.value("operationId")==operationId&&current.value("business")==business){if(error)error->clear();return current;}
        if(error)*error="INSTANCE_SELECTION_CONFLICT";return {};
    }
    const auto now=QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    q.prepare("INSERT INTO operations(operation_id,business,version,time_utc) VALUES(?,?,1,?)");q.addBindValue(operationId);q.addBindValue(business);q.addBindValue(now);if(!q.exec())return {};
    q.prepare("INSERT INTO audit(operation_id,action,time_utc) VALUES(?,'select-business',?)");q.addBindValue(operationId);q.addBindValue(now);if(!q.exec())return {};
    q.prepare("UPDATE instance SET business=?,version=1,phase='selected',operation_id=? WHERE id=1 AND version=0");q.addBindValue(business);q.addBindValue(operationId);
    if(!q.exec()||q.numRowsAffected()!=1||!c.db.commit())return {};
    const auto result=state(c.db);if(!result.isEmpty()&&error)error->clear();return result;
}
bool InstanceConfigurationStore::phase(const QString &phase,const QString &code,const QString &version) const {
    if(!QSet<QString>{"preparing","starting","failed","running"}.contains(phase)||code.size()>128)return false;
    const auto file=QDir(m_directory).filePath("instance.sqlite");if(!privateDirectory(m_directory)||!privateFile(file))return false;
    Connection c;if(!c.open(file))return false;QSqlQuery q(c.db);
    q.prepare("UPDATE instance SET phase=?,code=? WHERE id=1 AND version>0"+(version.isEmpty()?QString{}:QStringLiteral(" AND version=?")));q.addBindValue(phase);q.addBindValue(code.isNull()?QStringLiteral(""):code);if(!version.isEmpty())q.addBindValue(version);
    return q.exec()&&q.numRowsAffected()==1;
}

std::shared_ptr<void> InstanceConfigurationStore::configurationLock(bool exclusive) const {
#ifdef Q_OS_UNIX
    if(!privateDirectory(m_directory))return {};
    const auto path=QFile::encodeName(QDir(m_directory).filePath("configuration.lock"));
    const int fd=::open(path.constData(),O_CREAT|O_RDWR|O_NOFOLLOW|O_CLOEXEC,0600);if(fd<0)return {};
    struct stat s{};if(::fstat(fd,&s)!=0||!S_ISREG(s.st_mode)||s.st_uid!=::geteuid()||(s.st_mode&0777)!=0600||s.st_nlink!=1||::flock(fd,(exclusive?LOCK_EX:LOCK_SH)|LOCK_NB)!=0){::close(fd);return {};}
    return std::shared_ptr<void>(new int(fd),[](void *p){auto fd=static_cast<int*>(p);::flock(*fd,LOCK_UN);::close(*fd);delete fd;});
#else
    return {};
#endif
}
bool InstanceConfigurationStore::runtimeMatches(const QString &instanceId,const QString &business,const QString &version) const {
    const auto s=read();
    if (s.isEmpty() || s.value("instanceId") != instanceId || s.value("business") != business
        || s.value("version") != version || s.value("operationStatus") == "pending") return false;
    if (business != u"auxiliary") return true;
    const auto operation = projectRebuild();
    return operation && !projectRebuildPending(*operation);
}

std::optional<QJsonObject> InstanceConfigurationStore::projectRebuild() const
{
    const auto file = QDir(m_directory).filePath("instance.sqlite");
    Connection connection;
    if (!privateDirectory(m_directory) || !privateFile(file) || !connection.open(file)) return std::nullopt;
    QSqlQuery query(connection.db);
    if (!query.exec("SELECT operation_id,operation_json,stage,code FROM project_rebuild WHERE slot=1"))
        return std::nullopt;
    if (!query.next()) return QJsonObject{};
    auto operation = QJsonDocument::fromJson(query.value(1).toByteArray()).object();
    const auto stage = query.value(2).toString();
    if (operation.isEmpty() || operation.value("operationId") != query.value(0).toString()
        || !QSet<QString>{"accepted","rebuilding","database_cleared","restarting","completed","failed"}.contains(stage))
        return std::nullopt;
    operation.insert("stage", stage);
    operation.insert("code", query.value(3).toString());
    return operation;
}

bool InstanceConfigurationStore::projectRebuildPending(const QJsonObject &operation)
{
    const auto stage = operation.value("stage").toString();
    return !stage.isEmpty() && stage != u"completed" && stage != u"failed";
}

bool InstanceConfigurationStore::queueProjectRebuild(const QJsonObject &operation) const
{
    const auto file = QDir(m_directory).filePath("instance.sqlite");
    Connection connection;
    if (!privateDirectory(m_directory) || !privateFile(file) || !connection.open(file)) return false;
    QSqlQuery query(connection.db);
    if (!query.exec("BEGIN IMMEDIATE")) return false;
    if (!query.exec("SELECT operation_id,operation_json,stage FROM project_rebuild WHERE slot=1")) return false;
    const auto bytes = QJsonDocument(operation).toJson(QJsonDocument::Compact);
    const auto id = operation.value("operationId").toString();
    if (query.next()) {
        if (query.value(0).toString() == id) return query.value(1).toByteArray() == bytes;
        const auto stage = query.value(2).toString();
        if (stage != u"completed" && stage != u"failed") return false;
    }
    query.finish();
    query.prepare("INSERT INTO project_rebuild VALUES(1,?,?,'accepted','') "
                  "ON CONFLICT(slot) DO UPDATE SET operation_id=excluded.operation_id,"
                  "operation_json=excluded.operation_json,stage='accepted',code=''");
    query.addBindValue(id);
    query.addBindValue(bytes);
    return query.exec() && connection.db.commit();
}

bool InstanceConfigurationStore::advanceProjectRebuild(const QString &operationId, const QString &from,
                                                        const QString &to, const QString &code) const
{
    const auto file = QDir(m_directory).filePath("instance.sqlite");
    Connection connection;
    if (!privateDirectory(m_directory) || !privateFile(file) || !connection.open(file)) return false;
    QSqlQuery query(connection.db);
    query.prepare("UPDATE project_rebuild SET stage=?,code=? WHERE slot=1 AND operation_id=? AND stage=?");
    query.addBindValue(to);
    query.addBindValue(code.isNull() ? QStringLiteral("") : code);
    query.addBindValue(operationId);
    query.addBindValue(from);
    return query.exec() && query.numRowsAffected() == 1;
}
bool InstanceConfigurationStore::complete(const QString &version) const {
    const auto file=QDir(m_directory).filePath("instance.sqlite");if(!privateDirectory(m_directory)||!privateFile(file))return false;
    Connection c;if(!c.open(file))return false;QSqlQuery q(c.db);if(!q.exec("BEGIN IMMEDIATE"))return false;
    const auto s=state(c.db);if(s.isEmpty()||s.value("version")!=version)return false;
    q.prepare("UPDATE operations SET status='completed' WHERE operation_id=? AND status='pending'");q.addBindValue(s.value("operationId").toString());
    if(!q.exec())return false;
    q.prepare("UPDATE instance SET phase='running',code='' WHERE id=1 AND version=?");q.addBindValue(version);return q.exec()&&q.numRowsAffected()==1&&c.db.commit();
}
}
