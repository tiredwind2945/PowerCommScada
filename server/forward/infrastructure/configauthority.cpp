#include "configauthority.h"
#include "../integration/scada/managedconfigsnapshot.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <algorithm>
#include <utility>
#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace PowerCommForwarder {
namespace {
constexpr qint64 MaximumBytes = 1024 * 1024;
constexpr int MaximumChanges = 1024;
bool fail(QString *error, const QString &message) { if (error) *error = message; return false; }
bool stableId(const QString &value) {
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
    return pattern.match(value).hasMatch();
}
bool annotation(const QString &value, int limit) {
    if (value.trimmed().isEmpty() || value.size() > limit) return false;
    return std::none_of(value.begin(), value.end(), [](QChar c) {return c.isNull() || c.category() == QChar::Other_Control;});
}
QJsonObject state(const ConfigAuthority &a) {
    return {{"generation",a.generation},{"mode",a.mode},{"ownerId",a.ownerId},{"nodeId",a.nodeId},
            {"snapshotPath",a.snapshotPath},{"eventDatabase",a.eventDatabase},{"resetLocalConfig",a.resetLocalConfig}};
}
QString eventFile(int generation) {
    return generation == 1 ? QStringLiteral("events.db") : QStringLiteral("events-authority-%1.db").arg(generation);
}
}

ConfigAuthorityStore::ConfigAuthorityStore(QString directory)
    : m_directory(QFileInfo(std::move(directory)).canonicalFilePath()) {}

bool ConfigAuthorityStore::managedIdentity(const QString &ownerId, const QString &nodeId,
                                           const QString &snapshotPath, QString *normalized, QString *error) const {
    const QFileInfo snapshot(snapshotPath);
    if (!stableId(ownerId) || !stableId(nodeId) || snapshotPath.isEmpty()
        || snapshot.isSymLink() || (snapshot.exists() && !snapshot.isFile())
        || snapshot.fileName() == "authority.json"
        || QFileInfo(snapshot.absolutePath()).canonicalFilePath() != m_directory
        || !snapshot.fileName().endsWith(".json"))
        return fail(error,"Managed authority requires valid owner/node IDs and a non-symlink JSON snapshot directly in --data-dir");
    *normalized = QDir(m_directory).filePath(snapshot.fileName());
    return true;
}

bool ConfigAuthorityStore::hasLegacyData() const {
    const auto files = QDir(m_directory).entryList(QDir::Files | QDir::Hidden | QDir::System);
    return std::any_of(files.begin(),files.end(),[](const QString &name) {
        return name.endsWith(".db") || name.endsWith(".db-wal") || name.endsWith(".db-shm")
            || name.endsWith(".json");
    });
}

bool ConfigAuthorityStore::read(ConfigAuthority *authority, QJsonArray *history, QString *error) const {
    if (m_directory.isEmpty() || !authority || !history) return fail(error,"Invalid authority data directory");
    const QString path=QDir(m_directory).filePath("authority.json");
    const QFileInfo info(path);
    if (info.isSymLink()) return fail(error,"Authority record may not be a symlink");
    if (!info.exists()) { *authority={}; *history={}; return true; }
    const auto unsafe = QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup
                      | QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther;
    if (!info.isFile() || (info.permissions() & unsafe)) return fail(error,"Authority record must be a private regular file");
#ifdef Q_OS_UNIX
    if (info.ownerId() != uint(geteuid())) return fail(error,"Authority record belongs to a different OS user");
#endif
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size()<1 || file.size()>MaximumBytes)
        return fail(error,"Authority record unavailable or oversized; restore it before starting");
    const QByteArray payload=file.read(MaximumBytes+1);
    QJsonParseError parseError;
    QJsonObject object=QJsonDocument::fromJson(payload,&parseError).object();
    if (payload.size()!=file.size() || parseError.error!=QJsonParseError::NoError || object.size()!=3
        || object.value("schemaVersion")!=1 || !object.value("changes").isArray()
        || !object.value("sha256").isString()) return fail(error,"Invalid authority record format");
    const auto digest=object.take("sha256").toString().toLatin1();
    if (QCryptographicHash::hash(QJsonDocument(object).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex()!=digest)
        return fail(error,"Authority record checksum mismatch");
    *history=object.value("changes").toArray();
    if (history->isEmpty() || history->size()>MaximumChanges) return fail(error,"Invalid authority history size");
    int generation=0;
    ConfigAuthority current;
    for (const auto &entry:*history) {
        const auto change=entry.toObject();
        const auto saved=change.value("state").toObject();
        if (change.size()!=6 || !annotation(change.value("actor").toString(),128)
            || !annotation(change.value("reason").toString(),1024)
            || !annotation(change.value("osUser").toString(),128)
            || !annotation(change.value("action").toString(),64)
            || !QDateTime::fromString(change.value("time").toString(),Qt::ISODateWithMs).isValid()
            || saved.size()!=7 || saved.value("generation")!=++generation
            || !saved.value("resetLocalConfig").isBool()) return fail(error,"Invalid authority audit entry");
        current={generation,saved.value("mode").toString(),saved.value("ownerId").toString(),
                 saved.value("nodeId").toString(),saved.value("snapshotPath").toString(),
                 saved.value("eventDatabase").toString(),saved.value("resetLocalConfig").toBool()};
        if (current.eventDatabase!=eventFile(generation)) return fail(error,"Invalid authority event database");
        if (current.mode=="managed") {
            QString normalized;
            if (current.resetLocalConfig || !managedIdentity(current.ownerId,current.nodeId,current.snapshotPath,&normalized,error)
                || normalized!=current.snapshotPath) return fail(error,"Invalid managed authority identity");
        } else if (current.mode!="local" || !current.ownerId.isEmpty() || !current.nodeId.isEmpty()
                   || !current.snapshotPath.isEmpty()) return fail(error,"Invalid authority mode");
    }
    *authority=current;
    return true;
}

bool ConfigAuthorityStore::load(ConfigAuthority *authority, QString *error) const {
    QJsonArray history;
    if (!read(authority,&history,error)) return false;
    return authority->generation>0 || fail(error,"Authority record missing; explicit migration required");
}

bool ConfigAuthorityStore::append(const ConfigAuthority &authority, QJsonArray history, const QString &action,
                                  const QString &actor, const QString &reason, QString *error) const {
    if (history.size()>=MaximumChanges || !annotation(actor,128) || !annotation(reason,1024))
        return fail(error,"Authority audit is full or actor/reason is invalid");
#ifdef Q_OS_UNIX
    const QString osUser=QString::number(geteuid());
#else
    const QString osUser=qEnvironmentVariable("USERNAME","unknown");
#endif
    history.append(QJsonObject{{"state",state(authority)},{"action",action},{"actor",actor},{"reason",reason},
                               {"osUser",osUser},{"time",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)}});
    QJsonObject object{{"schemaVersion",1},{"changes",history}};
    object.insert("sha256",QString::fromLatin1(QCryptographicHash::hash(
        QJsonDocument(object).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex()));
    const QByteArray bytes=QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (bytes.size()>MaximumBytes) return fail(error,"Authority audit storage limit reached");
    QSaveFile file(QDir(m_directory).filePath("authority.json"));
    if (!file.open(QIODevice::WriteOnly) || !file.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner)
        || file.write(bytes)!=bytes.size() || !file.commit()) return fail(error,"Authority and audit commit failed");
    return true;
}

bool ConfigAuthorityStore::authorizeStartup(const QString &mode, const QString &ownerId, const QString &nodeId,
                                            const QString &snapshotPath, ConfigAuthority *authority, QString *error) {
    ConfigAuthority current; QJsonArray history; QString normalized;
    if (!read(&current,&history,error)) return false;
    if (mode=="managed" && !managedIdentity(ownerId,nodeId,snapshotPath,&normalized,error)) return false;
    if (mode!="managed" && mode!="local") return fail(error,"Invalid startup authority mode");
    if (!current.generation) {
        if (hasLegacyData()) return fail(error,"Existing data has no authority record; use explicit migrate-local or migrate-managed while stopped");
        current={1,mode,ownerId,nodeId,normalized,eventFile(1),false};
        if (!append(current,{},"initialize","service-startup","First startup in a fresh data directory",error)) return false;
    }
    if (current.mode!=mode || current.ownerId!=ownerId || current.nodeId!=nodeId || current.snapshotPath!=normalized)
        return fail(error,"Configuration authority mismatch; stop the service and use the explicit authority transition workflow");
    *authority=current;
    return true;
}

bool ConfigAuthorityStore::transition(const QString &action, int expectedGeneration, const QString &ownerId,
                                      const QString &nodeId, const QString &snapshotPath, const QString &actor,
                                      const QString &reason, ConfigAuthority *authority, QString *error) {
    ConfigAuthority current; QJsonArray history;
    if (!read(&current,&history,error)) return false;
    if (expectedGeneration!=current.generation) return fail(error,"Authority generation conflict");
    if (!annotation(actor,128) || !annotation(reason,1024)) return fail(error,"Explicit authority actor and reason are required");
    const bool migrateLocal=action=="migrate-local", migrateManaged=action=="migrate-managed";
    if (migrateLocal || migrateManaged) {
        if (current.generation) return fail(error,"Migration is only allowed when authority has not been recorded");
        if (!hasLegacyData()) return fail(error,"Migration requires existing data; fresh directories initialize on startup");
    } else if (action=="enroll") {
        if (current.mode!="local") return fail(error,"Enrollment requires local ownership");
    } else if (action=="release") {
        if (current.mode!="managed") return fail(error,"Release requires managed ownership");
    } else return fail(error,"Unknown authority action");
    QString normalized;
    if (!migrateLocal && !managedIdentity(ownerId,nodeId,snapshotPath,&normalized,error)) return false;
    if (migrateLocal && (!ownerId.isEmpty() || !nodeId.isEmpty() || !snapshotPath.isEmpty()))
        return fail(error,"Local migration does not accept managed identity options");
    if (action=="release" && (current.ownerId!=ownerId || current.nodeId!=nodeId || current.snapshotPath!=normalized))
        return fail(error,"Release requires the exact current managed identity");
    if (action=="enroll" && QFileInfo::exists(normalized))
        return fail(error,"Enrollment requires a new snapshot path; old managed snapshots cannot be reactivated");
    if (migrateManaged) {
        Scada::ManagedConfigSnapshot snapshot;
        if (!Scada::ManagedConfigSnapshotStore(normalized).load(&snapshot,error) || snapshot.nodeId!=nodeId)
            return fail(error,"Managed migration requires a valid applied snapshot belonging to the requested node");
    }
    const QFileInfo localDatabase(QDir(m_directory).filePath("forwarder.db"));
    if (migrateLocal && (!localDatabase.isFile() || localDatabase.isSymLink()))
        return fail(error,"Local migration requires an existing regular forwarder.db");
    const int generation=current.generation+1;
    const bool local=migrateLocal || action=="release";
    ConfigAuthority next{generation,local?QStringLiteral("local"):QStringLiteral("managed"),
                         local?QString{}:ownerId,local?QString{}:nodeId,local?QString{}:normalized,
                         eventFile(generation),action=="release"};
    if (action=="enroll" || action=="release") {
        for (const auto &suffix : {QString{},QStringLiteral("-wal"),QStringLiteral("-shm")}) {
            const QFileInfo nextQueue(QDir(m_directory).filePath(next.eventDatabase+suffix));
            if (nextQueue.exists() || nextQueue.isSymLink())
                return fail(error,"New authority event database already exists; preserve and inspect it before transition");
        }
    }
    if (!append(next,history,action,actor,reason,error)) return false;
    *authority=next;
    return true;
}
} // namespace PowerCommForwarder
