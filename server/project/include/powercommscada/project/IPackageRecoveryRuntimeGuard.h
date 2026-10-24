#pragma once
#include "powercommscada/persistence/DbContracts.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>

namespace powercommscada::project {
// Opaque deployment locator evidence, not a credential or a SQL handle.
inline QByteArray packageRecoveryStorageLocator(QString host,quint16 port,const QString &database){
    if(host.trimmed().isEmpty()||!port||database.isEmpty())return {};
    return QCryptographicHash::hash(QJsonDocument(QJsonArray{QStringLiteral("mysql"),host.trimmed().toLower(),int(port),database}).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex();
}
// Supplied by trusted runtime composition, never decoded from a package or
// request's approved field. This evidence alone never authorizes restoration.
class IPackageRecoveryRuntimeGuard {
public:
    virtual ~IPackageRecoveryRuntimeGuard()=default;
    virtual persistence::DbResult<void> check(QByteArrayView expectedStorageLocator)const=0;
};
}
