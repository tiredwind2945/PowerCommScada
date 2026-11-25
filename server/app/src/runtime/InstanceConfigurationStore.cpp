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
#include <limits>
#include <unistd.h>
#endif

namespace powercommscada::app {
namespace {
const QString Failure = QStringLiteral("实例设置无法核验，请检查本机配置或恢复实例备份");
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
            ||!q.exec("PRAGMA user_version=2"))return false;
        q.prepare("INSERT INTO instance(id,instance_id,settings,phase) VALUES(1,?,?,'unconfigured')");
        q.addBindValue(QUuid::createUuid().toString(QUuid::WithoutBraces));q.addBindValue(QJsonDocument(settings).toJson(QJsonDocument::Compact));
        if(!q.exec()||!c.db.commit())return false;
    }
    // Upgrade only this instance's small control repository. Business data is untouched.
    if(!privateFile(file))return false;
    {Connection c;if(!c.open(file))return false;QSqlQuery q(c.db);
     if(!q.exec("PRAGMA user_version")||!q.next())return false;const int schema=q.value(0).toInt();q.finish();
     if(schema==1){
        if(!q.exec("SELECT settings FROM instance WHERE id=1")||!q.next()||QJsonDocument::fromJson(q.value(0).toByteArray()).object()!=settings)return false;q.finish();
        if(!q.exec("BEGIN IMMEDIATE"))return false;
        const QStringList migration{
            "ALTER TABLE instance RENAME TO instance_v1",
            "CREATE TABLE instance(id INTEGER PRIMARY KEY CHECK(id=1),instance_id TEXT NOT NULL,settings BLOB NOT NULL,business TEXT NOT NULL DEFAULT '',version INTEGER NOT NULL DEFAULT 0 CHECK(version>=0),phase TEXT NOT NULL,operation_id TEXT NOT NULL DEFAULT '',code TEXT NOT NULL DEFAULT '')",
            "INSERT INTO instance SELECT * FROM instance_v1", "DROP TABLE instance_v1",
            "ALTER TABLE operations ADD COLUMN evidence BLOB NOT NULL DEFAULT ''",
            "ALTER TABLE operations ADD COLUMN status TEXT NOT NULL DEFAULT 'completed'",
            "ALTER TABLE operations ADD COLUMN previous_business TEXT NOT NULL DEFAULT ''",
            "ALTER TABLE operations ADD COLUMN code TEXT NOT NULL DEFAULT ''", "PRAGMA user_version=2"};
        for(const auto &sql:migration)if(!q.exec(sql))return false;
        if(state(c.db).isEmpty()||!c.db.commit())return false;
     }else if(schema!=2)return false;
    }
    QString detail;const auto current=read(&detail);
    if(current.isEmpty()||current.value("settings").toObject()!=settings)return false;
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

namespace {
using BusinessStore=DeploymentBusinessStore;
BusinessStore::Result controlResult(QSqlDatabase &db,const QString &operationId={}){
    const auto current=state(db);if(current.isEmpty())return {};
    BusinessStore::Result result;result.status=BusinessStore::Status::Ok;result.business=current.value("business").toString();result.version=current.value("version").toString().toULongLong();
    if(operationId.isEmpty())return result;
    QSqlQuery q(db);q.prepare("SELECT business,version,evidence,status,code FROM operations WHERE operation_id=?");q.addBindValue(operationId);
    if(!q.exec())return {};if(!q.next()){result.status=BusinessStore::Status::NotFound;return result;}
    const auto e=QJsonDocument::fromJson(q.value(2).toByteArray()).object();BusinessStore::Operation op;
    op.operationId=operationId;op.business=q.value(0).toString();op.resultVersion=q.value(1).toULongLong();
    op.status=q.value(3).toString();op.code=q.value(4).toString();
    op.expectedVersion=e.value("expectedVersion").toString().toULongLong();op.actorId=e.value("actorId").toString();op.sessionId=e.value("sessionId").toString();
    op.grantId=e.value("grantId").toString();op.authzVersion=e.value("authzVersion").toString();op.requestId=e.value("requestId").toString();op.timeUtc=e.value("timeUtc").toString();result.operation=op;return result;
}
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
    const auto s=read();return !s.isEmpty()&&s.value("instanceId")==instanceId&&s.value("business")==business&&s.value("version")==version&&s.value("operationStatus")!="pending";
}
BusinessStore::Result InstanceConfigurationStore::lookup(const QString &operationId) const {
    const auto file=QDir(m_directory).filePath("instance.sqlite");if(!privateDirectory(m_directory)||!privateFile(file))return {};
    Connection c;if(!c.open(file))return {};return controlResult(c.db,operationId);
}
BusinessStore::Result InstanceConfigurationStore::reselect(const BusinessStore::Operation &op,const std::function<bool()> &authorize) const {
    const auto file=QDir(m_directory).filePath("instance.sqlite");if(!privateDirectory(m_directory)||!privateFile(file))return {};
    Connection c;if(!c.open(file))return {};QSqlQuery q(c.db);if(!q.exec("BEGIN IMMEDIATE"))return {};
    auto result=controlResult(c.db,op.operationId);
    if(result.status==BusinessStore::Status::Ok){
        const auto &old=*result.operation;
        if(old.business!=op.business||old.expectedVersion!=op.expectedVersion||old.actorId!=op.actorId)result.status=BusinessStore::Status::DuplicateMismatch;
        else if(!authorize())result.status=BusinessStore::Status::Denied;
        return result;
    }
    if(result.status!=BusinessStore::Status::NotFound)return {};
    const auto s=state(c.db);
    if(result.version!=op.expectedVersion||!result.version||result.version>=quint64(std::numeric_limits<qint64>::max()-2)||result.business==op.business||s.value("operationStatus")=="pending")return {BusinessStore::Status::Conflict};
    if(!q.exec("SELECT count(*) FROM operations")||!q.next()||q.value(0).toInt()>=512)return {BusinessStore::Status::Full};q.finish();
    if(!authorize())return {BusinessStore::Status::Denied};
    const QJsonObject evidence{{"expectedVersion",QString::number(op.expectedVersion)},{"actorId",op.actorId},{"sessionId",op.sessionId},{"grantId",op.grantId},{"authzVersion",op.authzVersion},{"requestId",op.requestId},{"timeUtc",op.timeUtc}};
    q.prepare("INSERT INTO operations(operation_id,business,version,time_utc,evidence,status,previous_business) VALUES(?,?,?,?,?,'pending',?)");
    q.addBindValue(op.operationId);q.addBindValue(op.business);q.addBindValue(qulonglong(op.expectedVersion+1));q.addBindValue(op.timeUtc);q.addBindValue(QJsonDocument(evidence).toJson(QJsonDocument::Compact));q.addBindValue(result.business);if(!q.exec())return {};
    q.prepare("INSERT INTO audit(operation_id,action,time_utc) VALUES(?,'reselect-business',?)");q.addBindValue(op.operationId);q.addBindValue(op.timeUtc);if(!q.exec())return {};
    q.prepare("UPDATE instance SET business=?,version=?,phase='selected',operation_id=?,code='' WHERE id=1 AND version=?");q.addBindValue(op.business);q.addBindValue(qulonglong(op.expectedVersion+1));q.addBindValue(op.operationId);q.addBindValue(qulonglong(op.expectedVersion));
    if(!q.exec()||q.numRowsAffected()!=1||!authorize())return {BusinessStore::Status::Denied};
    if(!c.db.commit())return {};
    result=controlResult(c.db,op.operationId);if(!authorize())result.status=BusinessStore::Status::Unknown;return result;
}
bool InstanceConfigurationStore::complete(const QString &version) const {
    const auto file=QDir(m_directory).filePath("instance.sqlite");if(!privateDirectory(m_directory)||!privateFile(file))return false;
    Connection c;if(!c.open(file))return false;QSqlQuery q(c.db);if(!q.exec("BEGIN IMMEDIATE"))return false;
    const auto s=state(c.db);if(s.isEmpty()||s.value("version")!=version)return false;
    q.prepare("UPDATE operations SET status='completed' WHERE operation_id=? AND status='pending'");q.addBindValue(s.value("operationId").toString());
    if(!q.exec())return false;
    q.prepare("UPDATE instance SET phase='running',code='' WHERE id=1 AND version=?");q.addBindValue(version);return q.exec()&&q.numRowsAffected()==1&&c.db.commit();
}
bool InstanceConfigurationStore::rollback(const QString &version,const QString &code) const {
    const auto file=QDir(m_directory).filePath("instance.sqlite");if(!privateDirectory(m_directory)||!privateFile(file))return false;
    Connection c;if(!c.open(file))return false;QSqlQuery q(c.db);if(!q.exec("BEGIN IMMEDIATE"))return false;
    const auto s=state(c.db);if(s.isEmpty()||s.value("version")!=version||s.value("operationStatus")!="pending")return false;
    q.prepare("SELECT previous_business FROM operations WHERE operation_id=? AND status='pending'");q.addBindValue(s.value("operationId").toString());
    if(!q.exec()||!q.next())return false;const auto previous=q.value(0).toString();q.finish();if(!QSet<QString>{"forward","auxiliary","central"}.contains(previous))return false;
    q.prepare("UPDATE operations SET status='failed',code=? WHERE operation_id=? AND status='pending'");q.addBindValue(code);q.addBindValue(s.value("operationId").toString());if(!q.exec()||q.numRowsAffected()!=1)return false;
    q.prepare("UPDATE instance SET business=?,version=version+1,phase='selected',code=? WHERE id=1 AND version=?");q.addBindValue(previous);q.addBindValue(code);q.addBindValue(version);if(!q.exec()||q.numRowsAffected()!=1)return false;
    q.prepare("INSERT INTO audit(operation_id,action,time_utc) VALUES(?,'reselect-rollback',?)");q.addBindValue(s.value("operationId").toString());q.addBindValue(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));return q.exec()&&c.db.commit();
}
}
