#include "controlsimulationrepository.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QUuid>
namespace PowerCommForwarder::Infrastructure {
QJsonObject ControlSimulationRepository::execute(const QString &path, const QJsonObject &request, std::function<bool()> authorize) {
    QJsonObject result{{"protocolVersion",1},{"messageType","ControlResult"},
        {"commandId",request.value("commandId")},{"projectId",request.value("projectId")},
        {"nodeId",request.value("nodeId")},{"instanceId",request.value("instanceId")},
        {"sessionEpoch",request.value("sessionEpoch")},{"state","rejected"},
        {"requestSha256",request.value("command").toObject().value("requestSha256")},
        {"reasonCode","CONTROL_STORAGE_UNAVAILABLE"},{"simulation",true}};
    const auto expires=QDateTime::fromString(request.value("grantUntil").toString(),Qt::ISODateWithMs);
    if(!expires.isValid()||expires<=QDateTime::currentDateTimeUtc()) {result["reasonCode"]="CONTROL_GRANT_EXPIRED";return result;}
    if(path.isEmpty() || QFileInfo(path).size()>64*1024*1024) {result["reasonCode"]="CONTROL_STORAGE_LIMIT";return result;}
    const QString name="forward-control-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
    {
        auto db=QSqlDatabase::addDatabase("QSQLITE",name); db.setDatabaseName(path); db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=1000");
        const auto work=[&]()->QJsonObject {
            if(!db.open()) return result;
            QSqlQuery q(db);
            if(!q.exec("PRAGMA user_version") || !q.next() || (q.value(0).toInt()!=0&&q.value(0).toInt()!=1)) {result["reasonCode"]="CONTROL_STORAGE_VERSION_UNSUPPORTED";return result;}
            const auto version=q.value(0).toInt();q.finish();
            if(version==0&&!db.transaction())return result;
            if(!q.exec("CREATE TABLE IF NOT EXISTS simulation_commands (project_id TEXT NOT NULL,command_id TEXT NOT NULL,digest BLOB NOT NULL,result_json BLOB NOT NULL,PRIMARY KEY(project_id,command_id))")
                ||!q.exec("CREATE TABLE IF NOT EXISTS simulation_devices (project_id TEXT NOT NULL,target_id TEXT NOT NULL,state_json BLOB NOT NULL,PRIMARY KEY(project_id,target_id))")){if(version==0)db.rollback();return result;}
            if(version==0 && (!q.exec("PRAGMA user_version=1") || !db.commit()))return result;
            if(!db.transaction())return result;
            const auto abort=[&]{db.rollback();if(result.value("state")==QJsonValue("protocol_completed")){result["state"]="rejected";result["reasonCode"]="CONTROL_STORAGE_UNAVAILABLE";}return result;};
            auto command=request.value("command").toObject();
            // Session envelopes vary on reconnection; durable identity binds the complete immutable command request.
            const auto digest=command.value("requestSha256").toString().toLatin1();
            if (digest.size()!=64) return abort();
            q.prepare("SELECT digest,result_json FROM simulation_commands WHERE project_id=? AND command_id=?");q.addBindValue(request.value("projectId").toString());q.addBindValue(request.value("commandId").toString());
            if(!q.exec())return abort();
            if(q.next()) {
                if(q.value(0).toByteArray()!=digest){result["reasonCode"]="CONTROL_COMMAND_CONFLICT";return abort();}
                const auto old=QJsonDocument::fromJson(q.value(1).toByteArray()).object();
                result["state"]=old.value("state");result["reasonCode"]=old.value("reasonCode"); db.rollback();return result;
            }
            q.finish();
            if(!q.exec("SELECT COUNT(*) FROM simulation_commands")||!q.next()||q.value(0).toLongLong()>=100000){result["reasonCode"]="CONTROL_STORAGE_LIMIT";return abort();}
            q.finish();
            if(expires<=QDateTime::currentDateTimeUtc()){result["reasonCode"]="CONTROL_GRANT_EXPIRED";return abort();}
            if(!authorize||!authorize()){result["reasonCode"]="CONTROL_FINAL_AUTHORIZATION_REJECTED";return abort();}
            const auto target=command.value("target").toObject();
            result["state"]="protocol_completed"; result["reasonCode"]="CONTROL_SIMULATION_COMPLETED";
            QJsonObject device{{"action",target.value("action")},{"parameter",command.value("parameter")},{"commandId",request.value("commandId")}};
            q.prepare("INSERT INTO simulation_devices(project_id,target_id,state_json) VALUES(?,?,?) ON CONFLICT(project_id,target_id) DO UPDATE SET state_json=excluded.state_json");q.addBindValue(request.value("projectId").toString());q.addBindValue(target.value("targetId").toString());q.addBindValue(QJsonDocument(device).toJson(QJsonDocument::Compact));
            if(!q.exec())return abort();
            q.prepare("INSERT INTO simulation_commands(project_id,command_id,digest,result_json) VALUES(?,?,?,?)");q.addBindValue(request.value("projectId").toString());q.addBindValue(request.value("commandId").toString());q.addBindValue(digest);q.addBindValue(QJsonDocument(result).toJson(QJsonDocument::Compact));
            if(!q.exec())return abort();
            if (!authorize()) {result["state"]="rejected";result["reasonCode"]="CONTROL_FINAL_AUTHORIZATION_REJECTED";return abort();}
            if(!db.commit()){result["state"]="result_unknown";result["reasonCode"]="CONTROL_COMMIT_UNKNOWN";}
            return result;
        };
        result=work();db.close();
    }
    QSqlDatabase::removeDatabase(name);return result;
}
}
