#include "powercommscada/app/AppConfig.h"
#include "powercommscada/app/SecretProvider.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>

namespace powercommscada::app {
namespace {

constexpr int kMinPort = 1;
constexpr int kMaxPort = 65535;

QString normalizedAllowedOrigin(QStringView value)
{
    const QUrl url(value.trimmed().toString(), QUrl::StrictMode);
    if (!url.isValid() || url.scheme().isEmpty() || url.host().isEmpty()
        || !url.userInfo().isEmpty() || !url.query().isEmpty()
        || !url.fragment().isEmpty()
        || (!url.path().isEmpty() && url.path() != QStringLiteral("/"))) {
        return {};
    }
    const QString scheme = url.scheme().toLower();
    if (scheme != QStringLiteral("https") && scheme != QStringLiteral("http"))
        return {};
    if (scheme == QStringLiteral("http")) {
        QHostAddress address;
        if (!address.setAddress(url.host()))
            return {};
        const bool privateLan = address.protocol() == QAbstractSocket::IPv4Protocol
            && (address.isInSubnet(QHostAddress(QStringLiteral("10.0.0.0")), 8)
                || address.isInSubnet(QHostAddress(QStringLiteral("172.16.0.0")), 12)
                || address.isInSubnet(QHostAddress(QStringLiteral("192.168.0.0")), 16));
        const bool localPreview = qEnvironmentVariable(
            "POWERCOMMSCADA_INSECURE_LAN_HTTP") == QStringLiteral("1");
        if (!address.isLoopback() && !(localPreview && privateLan))
            return {};
    }
    QUrl normalized;
    normalized.setScheme(scheme);
    normalized.setHost(url.host().toLower());
    if (url.port() != -1)
        normalized.setPort(url.port());
    return normalized.toString(QUrl::FullyEncoded | QUrl::StripTrailingSlash);
}

void readSchemaVersion(const QJsonObject &root, AppConfig *config, QStringList *errors)
{
    const QJsonValue value = root.value(QStringLiteral("schemaVersion"));

    if (value.isUndefined()) {
        errors->append(QStringLiteral("缺少必填字段 schemaVersion"));
        return;
    }
    if (!value.isDouble()) {
        errors->append(QStringLiteral("schemaVersion 必须是整数"));
        return;
    }

    const int version = value.toInt();
    if (version != AppConfig::kSupportedSchemaVersion) {
        errors->append(QStringLiteral("不支持的 schemaVersion=%1（本版本支持 %2）")
                           .arg(version)
                           .arg(AppConfig::kSupportedSchemaVersion));
        return;
    }

    config->schemaVersion = version;
}

void readHttpSettings(const QJsonObject &root, AppConfig *config, QStringList *errors)
{
    const QJsonValue value = root.value(QStringLiteral("http"));
    if (value.isUndefined())
        return;
    if (!value.isObject()) {
        errors->append(QStringLiteral("http 必须是对象"));
        return;
    }

    const QJsonObject http = value.toObject();

    const QJsonValue addressValue = http.value(QStringLiteral("listenAddress"));
    if (addressValue.isString()) {
        const QString address = addressValue.toString();
        if (QHostAddress(address).isNull()) {
            errors->append(
                QStringLiteral("http.listenAddress 不是可解析的 IP 地址：%1").arg(address));
        } else {
            config->http.listenAddress = address;
        }
    } else if (!addressValue.isUndefined()) {
        errors->append(QStringLiteral("http.listenAddress 必须是字符串"));
    }

    const QJsonValue portValue = http.value(QStringLiteral("port"));
    if (portValue.isDouble()) {
        const int port = portValue.toInt();
        if (port < kMinPort || port > kMaxPort) {
            errors->append(QStringLiteral("http.port 超出范围 %1-%2：%3")
                               .arg(kMinPort)
                               .arg(kMaxPort)
                               .arg(port));
        } else {
            config->http.port = static_cast<quint16>(port);
        }
    } else if (!portValue.isUndefined()) {
        errors->append(QStringLiteral("http.port 必须是整数"));
    }
}

void rejectUnknownFields(const QJsonObject &object, const QSet<QString> &allowed,
                         QStringView path, QStringList *errors)
{
    for (auto iterator = object.constBegin(); iterator != object.constEnd(); ++iterator) {
        if (!allowed.contains(iterator.key())) {
            errors->append(QStringLiteral("%1 包含不支持的字段：%2")
                               .arg(path.toString(), iterator.key()));
        }
    }
}

void readOptionalString(const QJsonObject &object, QStringView key,
                        QStringView path, QString *target, QStringList *errors)
{
    const QJsonValue value = object.value(key.toString());
    if (value.isUndefined())
        return;
    if (!value.isString()) {
        errors->append(QStringLiteral("%1.%2 必须是字符串")
                           .arg(path.toString(), key.toString()));
        return;
    }
    *target = value.toString().trimmed();
}

void readBoundedInteger(const QJsonObject &object, QStringView key,
                        QStringView path, int minimum, int maximum,
                        int *target, QStringList *errors)
{
    const QJsonValue value = object.value(key.toString());
    if (value.isUndefined())
        return;
    if (!value.isDouble() || value.toDouble() != value.toInt()) {
        errors->append(QStringLiteral("%1.%2 必须是整数")
                           .arg(path.toString(), key.toString()));
        return;
    }
    const int parsed = value.toInt();
    if (parsed < minimum || parsed > maximum) {
        errors->append(QStringLiteral("%1.%2 超出范围 %3-%4")
                           .arg(path.toString(), key.toString())
                           .arg(minimum)
                           .arg(maximum));
        return;
    }
    *target = parsed;
}

void readIdentitySettings(const QJsonObject &root, AppConfig *config,
                          QStringList *errors)
{
    const QJsonValue value = root.value(QStringLiteral("identity"));
    if (value.isUndefined())
        return;
    if (!value.isObject()) {
        errors->append(QStringLiteral("identity 必须是对象"));
        return;
    }

    const QJsonObject identity = value.toObject();
    rejectUnknownFields(
        identity,
        {QStringLiteral("enabled"), QStringLiteral("mysql"),
         QStringLiteral("bootstrapDefaultAdministrator"),
         QStringLiteral("bootstrapInitialPasswordSecretRef"),
         QStringLiteral("minimumPasswordCharacters"),
         QStringLiteral("passwordPepperSecretRefs"),
         QStringLiteral("allowedOrigins"),
         QStringLiteral("authenticationQueueCapacity"),
         QStringLiteral("passwordWorkerCount"),
         QStringLiteral("passwordMaximumInFlight")},
        QStringLiteral("identity"), errors);

    const QJsonValue enabled = identity.value(QStringLiteral("enabled"));
    if (enabled.isBool())
        config->identity.enabled = enabled.toBool();
    else if (!enabled.isUndefined())
        errors->append(QStringLiteral("identity.enabled 必须是布尔值"));

    const QJsonValue bootstrapDefaultAdministrator =
        identity.value(QStringLiteral("bootstrapDefaultAdministrator"));
    if (bootstrapDefaultAdministrator.isBool()) {
        config->identity.bootstrapDefaultAdministrator =
            bootstrapDefaultAdministrator.toBool();
    } else if (!bootstrapDefaultAdministrator.isUndefined()) {
        errors->append(QStringLiteral(
            "identity.bootstrapDefaultAdministrator 必须是布尔值"));
    }

    const QJsonValue mysqlValue = identity.value(QStringLiteral("mysql"));
    const auto initialPasswordRef = identity.value(QStringLiteral("bootstrapInitialPasswordSecretRef"));
    if (initialPasswordRef.isString())
        config->identity.bootstrapInitialPasswordSecretRef = initialPasswordRef.toString();
    else if (!initialPasswordRef.isUndefined())
        errors->append(QStringLiteral("identity.bootstrapInitialPasswordSecretRef 必须是 SecretRef 字符串"));
    const auto minimumPassword = identity.value(QStringLiteral("minimumPasswordCharacters"));
    if (!minimumPassword.isUndefined()) {
        if (!minimumPassword.isDouble() || minimumPassword.toDouble() != minimumPassword.toInt()
            || minimumPassword.toInt() < 15 || minimumPassword.toInt() > 128)
            errors->append(QStringLiteral("identity.minimumPasswordCharacters 必须为15至128的整数"));
        else config->identity.passwordPolicy.minimumCharacters = minimumPassword.toInt();
    }
    if (mysqlValue.isObject()) {
        const QJsonObject mysql = mysqlValue.toObject();
        if (mysql.contains(QStringLiteral("password"))) {
            errors->append(QStringLiteral(
                "identity.mysql 不得包含明文 password，只允许 passwordSecretRef"));
        }
        rejectUnknownFields(
            mysql,
            {QStringLiteral("host"), QStringLiteral("port"),
             QStringLiteral("databaseName"), QStringLiteral("username"),
             QStringLiteral("passwordSecretRef"),
             QStringLiteral("allowEmptyPassword"),
             QStringLiteral("connectOptions")},
            QStringLiteral("identity.mysql"), errors);
        readOptionalString(mysql, QStringLiteral("host"),
                           QStringLiteral("identity.mysql"),
                           &config->identity.mysql.host, errors);
        readOptionalString(mysql, QStringLiteral("databaseName"),
                           QStringLiteral("identity.mysql"),
                           &config->identity.mysql.databaseName, errors);
        readOptionalString(mysql, QStringLiteral("username"),
                           QStringLiteral("identity.mysql"),
                           &config->identity.mysql.username, errors);
        readOptionalString(mysql, QStringLiteral("passwordSecretRef"),
                           QStringLiteral("identity.mysql"),
                           &config->identity.mysql.passwordSecretRef, errors);
        const QJsonValue allowEmptyPassword =
            mysql.value(QStringLiteral("allowEmptyPassword"));
        if (allowEmptyPassword.isBool()) {
            config->identity.mysql.allowEmptyPassword =
                allowEmptyPassword.toBool();
        } else if (!allowEmptyPassword.isUndefined()) {
            errors->append(QStringLiteral(
                "identity.mysql.allowEmptyPassword 必须是布尔值"));
        }
        readOptionalString(mysql, QStringLiteral("connectOptions"),
                           QStringLiteral("identity.mysql"),
                           &config->identity.mysql.connectOptions, errors);
        config->identity.mysql.connectOptionsExplicit =
            mysql.value(QStringLiteral("connectOptions")).isString();
        int port = config->identity.mysql.port;
        readBoundedInteger(mysql, QStringLiteral("port"),
                           QStringLiteral("identity.mysql"), 1, 65535,
                           &port, errors);
        config->identity.mysql.port = static_cast<quint16>(port);
    } else if (!mysqlValue.isUndefined()) {
        errors->append(QStringLiteral("identity.mysql 必须是对象"));
    }

    const QJsonValue pepperRefs =
        identity.value(QStringLiteral("passwordPepperSecretRefs"));
    if (pepperRefs.isObject()) {
        static const QRegularExpression logicalRefPattern(
            QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$"));
        const QJsonObject mappings = pepperRefs.toObject();
        for (auto iterator = mappings.constBegin(); iterator != mappings.constEnd();
             ++iterator) {
            if (!logicalRefPattern.match(iterator.key()).hasMatch()
                || !iterator.value().isString()
                || !EnvironmentSecretProvider::isValidReference(
                    iterator.value().toString())) {
                errors->append(QStringLiteral(
                    "identity.passwordPepperSecretRefs 包含无效引用：%1")
                                   .arg(iterator.key()));
                continue;
            }
            config->identity.passwordPepperSecretRefs.insert(
                iterator.key(), iterator.value().toString());
        }
    } else if (!pepperRefs.isUndefined()) {
        errors->append(QStringLiteral(
            "identity.passwordPepperSecretRefs 必须是对象"));
    }

    const QJsonValue allowedOrigins =
        identity.value(QStringLiteral("allowedOrigins"));
    if (allowedOrigins.isArray()) {
        const QJsonArray origins = allowedOrigins.toArray();
        if (origins.size() > 32) {
            errors->append(QStringLiteral(
                "identity.allowedOrigins 最多允许 32 项"));
        }
        QSet<QString> uniqueOrigins;
        for (const QJsonValue &originValue : origins) {
            const QString normalized = originValue.isString()
                ? normalizedAllowedOrigin(originValue.toString()) : QString{};
            if (normalized.isEmpty()) {
                errors->append(QStringLiteral(
                    "identity.allowedOrigins 包含无效 Origin"));
                continue;
            }
            if (uniqueOrigins.contains(normalized)) {
                errors->append(QStringLiteral(
                    "identity.allowedOrigins 包含重复 Origin：%1")
                                   .arg(normalized));
                continue;
            }
            uniqueOrigins.insert(normalized);
            config->identity.allowedOrigins.push_back(normalized);
        }
    } else if (!allowedOrigins.isUndefined()) {
        errors->append(QStringLiteral("identity.allowedOrigins 必须是数组"));
    }

    int authenticationCapacity =
        static_cast<int>(config->identity.authenticationQueueCapacity);
    readBoundedInteger(identity, QStringLiteral("authenticationQueueCapacity"),
                       QStringLiteral("identity"), 1, 100000,
                       &authenticationCapacity, errors);
    config->identity.authenticationQueueCapacity = authenticationCapacity;
    readBoundedInteger(identity, QStringLiteral("passwordWorkerCount"),
                       QStringLiteral("identity"), 1, 64,
                       &config->identity.passwordWorkerCount, errors);
    int passwordCapacity =
        static_cast<int>(config->identity.passwordMaximumInFlight);
    readBoundedInteger(identity, QStringLiteral("passwordMaximumInFlight"),
                       QStringLiteral("identity"), 1, 100000,
                       &passwordCapacity, errors);
    config->identity.passwordMaximumInFlight = passwordCapacity;

    if (!config->identity.enabled)
        return;
    QHostAddress listenAddress;
    if (!listenAddress.setAddress(config->http.listenAddress)
        || !listenAddress.isLoopback()) {
        errors->append(QStringLiteral(
            "启用 identity 时 HTTP 入口必须监听回环地址并由同机 HTTPS 入口代理"));
    }
    if (config->identity.allowedOrigins.isEmpty()) {
        errors->append(QStringLiteral(
            "启用 identity 时必须配置 identity.allowedOrigins"));
    }
    if (!config->identity.bootstrapInitialPasswordSecretRef.isEmpty()
        && !EnvironmentSecretProvider::isValidReference(config->identity.bootstrapInitialPasswordSecretRef))
        errors->append(QStringLiteral("identity.bootstrapInitialPasswordSecretRef 必须是有效的 SecretRef"));
    if (!mysqlValue.isObject())
        errors->append(QStringLiteral("启用 identity 时必须配置 identity.mysql"));
    if (config->identity.mysql.host.isEmpty()
        || config->identity.mysql.databaseName.isEmpty()
        || config->identity.mysql.username.isEmpty()) {
        errors->append(QStringLiteral("identity.mysql 连接参数不完整"));
    }
    const bool validPasswordRef = EnvironmentSecretProvider::isValidReference(
        config->identity.mysql.passwordSecretRef);
    if (config->identity.mysql.allowEmptyPassword && validPasswordRef) {
        errors->append(QStringLiteral(
            "identity.mysql.allowEmptyPassword 与 passwordSecretRef 只能选择一个"));
    } else if (!config->identity.mysql.allowEmptyPassword && !validPasswordRef) {
        errors->append(QStringLiteral(
            "identity.mysql.passwordSecretRef 必须是有效的 env: 引用，或显式启用 allowEmptyPassword"));
    }
    const QString defaultPepperRef =
        QStringLiteral("identity.password.pepper.v1");
    if (!config->identity.passwordPepperSecretRefs.contains(defaultPepperRef)) {
        errors->append(QStringLiteral(
            "identity.passwordPepperSecretRefs 缺少 identity.password.pepper.v1"));
    }
    if (config->identity.passwordMaximumInFlight
        < config->identity.passwordWorkerCount) {
        errors->append(QStringLiteral(
            "identity.passwordMaximumInFlight 不能小于 passwordWorkerCount"));
    }
}

void readForwardIngressSettings(const QJsonObject &root, AppConfig *config,
                                QStringList *errors)
{
    const QJsonValue value = root.value(QStringLiteral("forwardIngress"));
    if (value.isUndefined()) return;
    if (!value.isObject()) {
        errors->append(QStringLiteral("forwardIngress 必须是对象"));
        return;
    }
    const QJsonObject object = value.toObject();
    rejectUnknownFields(object,
        {QStringLiteral("enabled"), QStringLiteral("listenAddress"),
         QStringLiteral("port"), QStringLiteral("serverCertificatePath"),
         QStringLiteral("serverPrivateKeyPath"), QStringLiteral("caCertificatePath"),
         QStringLiteral("registrations"), QStringLiteral("nodeTrustMode"),QStringLiteral("partitionedPublication")}, QStringLiteral("forwardIngress"), errors);
    const QJsonValue enabled = object.value(QStringLiteral("enabled"));
    if (enabled.isBool()) config->forwardIngress.enabled = enabled.toBool();
    else if (!enabled.isUndefined())
        errors->append(QStringLiteral("forwardIngress.enabled 必须是布尔值"));
    readOptionalString(object, QStringLiteral("listenAddress"),
                       QStringLiteral("forwardIngress"),
                       &config->forwardIngress.listenAddress, errors);
    readOptionalString(object, QStringLiteral("serverCertificatePath"),
                       QStringLiteral("forwardIngress"),
                       &config->forwardIngress.serverCertificatePath, errors);
    readOptionalString(object, QStringLiteral("serverPrivateKeyPath"),
                       QStringLiteral("forwardIngress"),
                       &config->forwardIngress.serverPrivateKeyPath, errors);
    readOptionalString(object, QStringLiteral("caCertificatePath"),
                       QStringLiteral("forwardIngress"),
                       &config->forwardIngress.caCertificatePath, errors);
    int port = config->forwardIngress.port;
    readBoundedInteger(object, QStringLiteral("port"),
                       QStringLiteral("forwardIngress"), 1, 65535, &port, errors);
    config->forwardIngress.port = quint16(port);
    readOptionalString(object, QStringLiteral("nodeTrustMode"), QStringLiteral("forwardIngress"),
                       &config->forwardIngress.nodeTrustMode, errors);
    if (!QStringList{"static_v1", "database_v1"}.contains(config->forwardIngress.nodeTrustMode)
        || (config->forwardIngress.nodeTrustMode == "database_v1" && !config->identity.enabled))
        errors->append(QStringLiteral("节点信任模式无效；database_v1 需要身份数据库"));
    const auto partitioned=object.value(QStringLiteral("partitionedPublication"));
    if(partitioned.isBool())config->forwardIngress.partitionedPublication=partitioned.toBool();
    else if(!partitioned.isUndefined())errors->append(QStringLiteral("forwardIngress.partitionedPublication 必须是布尔值"));
    if(config->forwardIngress.partitionedPublication&&(!config->forwardIngress.enabled||config->forwardIngress.nodeTrustMode!="database_v1"||!config->identity.enabled))
        errors->append(QStringLiteral("分区发布需要启用 Forward 监听及数据库节点信任"));
    const QJsonValue registrations = object.value(QStringLiteral("registrations"));
    if (registrations.isArray()) {
        const QJsonArray array = registrations.toArray();
        if (array.isEmpty() || array.size() > 16)
            errors->append(QStringLiteral("forwardIngress.registrations 必须有 1-16 项"));
        static const QRegularExpression fingerprintPattern(
            QStringLiteral("^[0-9a-f]{64}$"));
        static const QRegularExpression idPattern(
            QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
        QSet<QString> fingerprints;
        QSet<QString> nodes;
        for (const QJsonValue &entry : array) {
            if (!entry.isObject()) {
                errors->append(QStringLiteral("forwardIngress 登记项必须是对象"));
                continue;
            }
            const QJsonObject item = entry.toObject();
            rejectUnknownFields(item,
                {QStringLiteral("certificateSha256"), QStringLiteral("nodeId"),
                 QStringLiteral("machineIdentityId"), QStringLiteral("projectIds")},
                QStringLiteral("forwardIngress.registrations"), errors);
            const QString fingerprint = item.value(QStringLiteral("certificateSha256")).toString();
            const QString nodeId = item.value(QStringLiteral("nodeId")).toString();
            const QString machineId = item.value(QStringLiteral("machineIdentityId")).toString();
            const QJsonValue projects = item.value(QStringLiteral("projectIds"));
            if (!fingerprintPattern.match(fingerprint).hasMatch()
                || !idPattern.match(nodeId).hasMatch()
                || !idPattern.match(machineId).hasMatch()
                || fingerprints.contains(fingerprint) || nodes.contains(nodeId)
                || !projects.isArray() || projects.toArray().isEmpty()
                || projects.toArray().size() > 1024) {
                errors->append(QStringLiteral("forwardIngress 登记项身份或工程范围无效"));
                continue;
            }
            QStringList projectIds;
            QSet<QString> uniqueProjects;
            for (const QJsonValue &project : projects.toArray()) {
                const QString id = project.toString();
                if (!idPattern.match(id).hasMatch() || uniqueProjects.contains(id)) {
                    errors->append(QStringLiteral("forwardIngress 工程标识无效或重复"));
                    continue;
                }
                uniqueProjects.insert(id);
                projectIds.append(id);
            }
            fingerprints.insert(fingerprint);
            nodes.insert(nodeId);
            config->forwardIngress.registrations.append(
                {fingerprint.toLatin1(), nodeId, machineId, projectIds});
        }
    } else if (!registrations.isUndefined()) {
        errors->append(QStringLiteral("forwardIngress.registrations 必须是数组"));
    }
    if (!config->forwardIngress.enabled) return;
    QHostAddress address;
    if (!address.setAddress(config->forwardIngress.listenAddress))
        errors->append(QStringLiteral("forwardIngress.listenAddress 不是有效 IP 地址"));
    if (config->forwardIngress.serverCertificatePath.isEmpty()
        || config->forwardIngress.serverPrivateKeyPath.isEmpty()
        || config->forwardIngress.caCertificatePath.isEmpty()
        || config->forwardIngress.registrations.isEmpty())
        errors->append(QStringLiteral("启用 forwardIngress 时证书路径与节点登记不能为空"));
}

}  // namespace

QString AppConfig::defaultPath()
{
    return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("server.json"));
}

AppConfigLoadResult loadAppConfig(const QString &path)
{
    AppConfigLoadResult result;

    QFile file(path);
    if (!file.exists()) {
        result.errors.append(
            QStringLiteral("配置文件不存在：%1").arg(QFileInfo(path).absoluteFilePath()));
        return result;
    }
    if (!file.open(QIODevice::ReadOnly)) {
        result.errors.append(
            QStringLiteral("无法读取配置文件 %1：%2").arg(path, file.errorString()));
        return result;
    }

    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        result.errors.append(QStringLiteral("配置文件 JSON 解析失败（偏移 %1）：%2")
                                 .arg(parseError.offset)
                                 .arg(parseError.errorString()));
        return result;
    }
    if (!document.isObject()) {
        result.errors.append(QStringLiteral("配置文件根节点必须是 JSON 对象"));
        return result;
    }

    const QJsonObject root = document.object();
    readSchemaVersion(root, &result.config, &result.errors);
    const auto business = root.value(QStringLiteral("businessPresentation"));
    if (!business.isUndefined()) {
        if (!business.isString() || !QSet<QString>{"forward", "auxiliary", "central"}.contains(business.toString()))
            result.errors.append(QStringLiteral("businessPresentation 必须是 forward、auxiliary 或 central"));
        else
            result.config.businessPresentation = business.toString();
    }
    if (root.contains("businessSelection")) {
        const auto selection=root.value("businessSelection").toObject();
        const auto directory=selection.value("directory").toString(), instanceId=selection.value("instanceId").toString();
        if(selection.size()!=2||!QFileInfo(directory).isAbsolute()||!QRegularExpression("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$").match(instanceId).hasMatch())
            result.errors.append(QStringLiteral("businessSelection 必须指定绝对 directory 和有效 instanceId"));
        else result.config.businessSelection={directory,instanceId};
    }
    if(root.contains("instanceControl")){
        const auto control=root.value("instanceControl").toObject();
        const auto directory=control.value("directory").toString(),id=control.value("instanceId").toString(),version=control.value("version").toString();
        const auto rebuild=control.value("projectRebuild");
        bool valid=false;const auto number=version.toLongLong(&valid);
        if((control.size()!=3+(rebuild.isUndefined()?0:1))||(!rebuild.isUndefined()&&!rebuild.isBool())
            ||(rebuild.toBool()&&result.config.businessPresentation!=u"auxiliary")
            ||!QFileInfo(directory).isAbsolute()||QDir::cleanPath(directory)!=directory
            ||!QRegularExpression("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$").match(id).hasMatch()
            ||!valid||number<=0||QString::number(number)!=version||result.config.businessPresentation.isEmpty()||root.contains("businessSelection"))
            result.errors.append(QStringLiteral("instanceControl 必须绑定实例目录、标识、业务及有效版本"));
        else result.config.instanceControl={directory,id,version,rebuild.toBool()};
    }
    readHttpSettings(root, &result.config, &result.errors);
    if(root.contains("auditJournal")){
        const auto value=root["auditJournal"];const auto j=value.toObject();
        rejectUnknownFields(j,{"directory","instanceId","maximumBytes"},u"auditJournal",&result.errors);
        const auto directory=j["directory"].toString(),instance=j["instanceId"].toString();
        const QRegularExpression id(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9_.:-]{0,63}\\z"));
        int bytes=64*1024*1024;
        readBoundedInteger(j,QStringLiteral("maximumBytes"),QStringLiteral("auditJournal"),65536,1024*1024*1024,&bytes,&result.errors);
        if(!value.isObject()||!QFileInfo(directory).isAbsolute()||directory.contains(QChar::Null)||!id.match(instance).hasMatch())
            result.errors.append(QStringLiteral("auditJournal 必须指定绝对 directory 和有效 instanceId"));
        else result.config.auditJournal={directory,instance,quint64(bytes)};
#ifndef Q_OS_LINUX
        result.errors.append(QStringLiteral("当前平台未装配审计缓冲的文件持久化"));
#endif
        if(!result.config.businessSelection.instanceId.isEmpty()&&instance!=result.config.businessSelection.instanceId)
            result.errors.append(QStringLiteral("auditJournal 与业务授权必须属于同一实例"));
    }
    if(root.contains("auditArchiveRead")){
        const auto j=root["auditArchiveRead"].toObject();const auto path=j["manifestFile"].toString(),pin=j["manifestSha256"].toString();
        if(j.size()!=2||!j.contains("manifestFile")||!j.contains("manifestSha256")||!QDir::isAbsolutePath(path)||QDir::cleanPath(path)!=path
            ||path.contains(QChar::Null)||!QRegularExpression(QStringLiteral("\\A[a-f0-9]{64}\\z")).match(pin).hasMatch())result.errors.append(QStringLiteral("auditArchiveRead 必须指定私有绝对清单路径和独立固定摘要"));
        else result.config.auditArchiveRead={path,pin.toLatin1()};
#ifndef Q_OS_LINUX
        result.errors.append(QStringLiteral("当前平台未装配归档原文读取"));
#endif
    }
    readIdentitySettings(root, &result.config, &result.errors);
    readForwardIngressSettings(root, &result.config, &result.errors);
    const auto simulation = root.value(QStringLiteral("patrolUdpSimulation"));
    if (!simulation.isUndefined()) {
        const auto obj = simulation.toObject();
        const QRegularExpression idPattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$"));
        const auto port = obj.value("remotePort");
        const auto inputDeclaration = obj.value("simulatedInputDeclared");
        const QSet<QString> allowedFields{"projectId", "nodeId", "remotePort", "simulatedInputDeclared"};
        bool unknownField = false;
        for (auto it = obj.begin(); it != obj.end(); ++it) unknownField |= !allowedFields.contains(it.key());
        if (!simulation.isObject() || unknownField || !obj.value("projectId").isString()
            || !obj.value("nodeId").isString() || !idPattern.match(obj.value("projectId").toString()).hasMatch()
            || !idPattern.match(obj.value("nodeId").toString()).hasMatch()
            || (!port.isUndefined() && (!port.isDouble() || port.toDouble() != port.toInt() || port.toInt() < 1 || port.toInt() > 65535))
            || (!inputDeclaration.isUndefined() && !inputDeclaration.isBool())) {
            result.errors.append(QStringLiteral("patrolUdpSimulation 须指定合法 projectId、nodeId、可选模拟端口及布尔型采集模拟声明"));
        } else {
            result.config.patrolUdpSimulation.projectId = obj.value("projectId").toString();
            result.config.patrolUdpSimulation.nodeId = obj.value("nodeId").toString();
            if (!port.isUndefined()) result.config.patrolUdpSimulation.remotePort = quint16(port.toInt());
            if (!inputDeclaration.isUndefined()) result.config.patrolUdpSimulation.simulatedInputDeclared = inputDeclaration.toBool();
            bool registered = false;
            for (const auto &r : result.config.forwardIngress.registrations)
                registered |= r.nodeId == result.config.patrolUdpSimulation.nodeId
                    && r.projectIds.contains(result.config.patrolUdpSimulation.projectId);
            if (!result.config.identity.enabled || !result.config.forwardIngress.enabled || !registered
                || result.config.http.listenAddress != u"127.0.0.1"
                || result.config.forwardIngress.listenAddress != u"127.0.0.1")
                result.errors.append(QStringLiteral("巡视模拟须使用本机回环监听和已登记到工程的受信节点"));
        }
    }
    if (root.contains("auxiliaryPatrol")) {
        const auto patrol = root.value("auxiliaryPatrol").toObject();
        auto &settings = result.config.auxiliaryPatrol;
        const QRegularExpression identifier(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._:-]{0,63}\\z"));
        const auto valid = [&](const QString &value) { return identifier.match(value).hasMatch(); };
        const auto port = patrol.value("udpPort").toInt(-1);
        const auto rows = patrol.value("mappings").toArray();
        rejectUnknownFields(patrol, {"schemaVersion", "projectId", "udpPort", "reverseDirectory", "mappings"},
                            QStringLiteral("auxiliaryPatrol"), &result.errors);
        settings.projectId = patrol.value("projectId").toString();
        settings.reverseDirectory = patrol.value("reverseDirectory").toString();
        if (patrol.value("schemaVersion") != 1 || !valid(settings.projectId) || port < 1 || port > 65535
            || !QFileInfo(settings.reverseDirectory).isAbsolute() || settings.reverseDirectory.contains(QChar::Null)
            || QDir::cleanPath(settings.reverseDirectory) != settings.reverseDirectory || rows.isEmpty() || rows.size() > 32
            || result.config.businessPresentation != u"auxiliary" || !result.config.identity.enabled
            || result.config.http.listenAddress != u"127.0.0.1" || root.contains("recoveryReview")) {
            result.errors.append(QStringLiteral("auxiliaryPatrol 仅支持显式配置的本机回环辅控巡视"));
        } else {
            settings.udpPort = quint16(port);
            QSet<QString> equipmentIds, rules;
            QSet<quint32> destinations;
            for (const auto &entry : rows) {
                const auto row = entry.toObject();
                rejectUnknownFields(row, {"equipmentId", "station", "monitor", "pointType", "alarm"},
                                    QStringLiteral("auxiliaryPatrol.mappings"), &result.errors);
                AppConfig::AuxiliaryPatrolSettings::Mapping mapping;
                mapping.equipmentId = row.value("equipmentId").toString();
                const auto station = row.value("station").toInt(-1), monitor = row.value("monitor").toInt(-1);
                const auto type = row.value("pointType").toString();
                if (!valid(mapping.equipmentId) || equipmentIds.contains(mapping.equipmentId)
                    || station < 0 || station > 65535 || monitor < 0 || monitor > 65535
                    || (type != u"singlePoint" && type != u"analog")) {
                    result.errors.append(QStringLiteral("巡视设备、厂站序号、监控索引或点型无效"));
                    break;
                }
                mapping.station = quint16(station);
                mapping.monitor = quint16(monitor);
                mapping.analog = type == u"analog";
                const auto destination = (quint32(station) << 16) | quint32(monitor);
                if (destinations.contains(destination)) {
                    result.errors.append(QStringLiteral("巡视厂站序号和监控索引重复"));
                    break;
                }
                if (row.contains("alarm")) {
                    const auto alarm = row.value("alarm").toObject();
                    rejectUnknownFields(alarm, {"ruleId", "pointId", "bindingId", "limit"},
                                        QStringLiteral("auxiliaryPatrol.mappings.alarm"), &result.errors);
                    mapping.ruleId = alarm.value("ruleId").toString();
                    mapping.pointId = alarm.value("pointId").toString();
                    mapping.bindingId = alarm.value("bindingId").toString();
                    mapping.limit = alarm.value("limit").toString();
                    if (!valid(mapping.ruleId) || !valid(mapping.pointId) || !valid(mapping.bindingId)
                        || (mapping.analog ? (mapping.limit != u"high" && mapping.limit != u"low") : alarm.contains("limit"))
                        || rules.contains(mapping.ruleId)) {
                        result.errors.append(QStringLiteral("巡视告警映射无效或规则重复"));
                        break;
                    }
                    rules.insert(mapping.ruleId);
                }
                equipmentIds.insert(mapping.equipmentId);
                destinations.insert(destination);
                settings.mappings.append(mapping);
            }
        }
    }
    const auto cad = root.value(QStringLiteral("cadConversion"));
    if (!cad.isUndefined()) {
        if (!cad.isObject()) result.errors.append(QStringLiteral("cadConversion 必须是对象"));
        else {
            const auto object=cad.toObject();
            rejectUnknownFields(object,{"enabled","converterPath","xvfbRunPath","bubblewrapPath"},u"cadConversion",&result.errors);
            if (!object.value("enabled").isBool()) result.errors.append(QStringLiteral("cadConversion.enabled 必须是布尔值"));
            else result.config.cadConversion.enabled=object.value("enabled").toBool();
            readOptionalString(object,u"converterPath",u"cadConversion",&result.config.cadConversion.converterPath,&result.errors);
            readOptionalString(object,u"xvfbRunPath",u"cadConversion",&result.config.cadConversion.xvfbRunPath,&result.errors);
            readOptionalString(object,u"bubblewrapPath",u"cadConversion",&result.config.cadConversion.bubblewrapPath,&result.errors);
            for (const auto &program:{result.config.cadConversion.converterPath,result.config.cadConversion.xvfbRunPath,result.config.cadConversion.bubblewrapPath})
                if (!program.isEmpty()&&(!QFileInfo(program).isAbsolute()||!QFileInfo(program).isFile()||!QFileInfo(program).isExecutable()))
                    result.errors.append(QStringLiteral("CAD 转换程序须为已有可执行文件的绝对路径"));
            if(result.config.cadConversion.enabled&&result.config.cadConversion.converterPath.isEmpty())
                result.errors.append(QStringLiteral("启用 CAD 转换须指定 converterPath"));
#ifdef Q_OS_LINUX
            if(result.config.cadConversion.enabled&&result.config.cadConversion.bubblewrapPath.isEmpty())
                result.errors.append(QStringLiteral("Linux CAD 转换须指定 bubblewrapPath 以隔离文件和网络"));
#else
            if(result.config.cadConversion.enabled) result.errors.append(QStringLiteral("当前平台尚未装配 DWG 转换隔离宿主"));
#endif
        }
    }
    const auto pdf = root.value(QStringLiteral("pdfImport"));
    if(!pdf.isUndefined()) {
        if(!pdf.isObject())result.errors.append(QStringLiteral("pdfImport 必须是对象"));
        else {
            const auto object=pdf.toObject();rejectUnknownFields(object,{"enabled","pythonEnvironmentPath","workerPath","bubblewrapPath"},u"pdfImport",&result.errors);
            if(!object.value("enabled").isBool())result.errors.append(QStringLiteral("pdfImport.enabled 必须是布尔值"));
            else result.config.pdfImport.enabled=object.value("enabled").toBool();
            readOptionalString(object,u"pythonEnvironmentPath",u"pdfImport",&result.config.pdfImport.pythonEnvironmentPath,&result.errors);
            readOptionalString(object,u"workerPath",u"pdfImport",&result.config.pdfImport.workerPath,&result.errors);
            readOptionalString(object,u"bubblewrapPath",u"pdfImport",&result.config.pdfImport.bubblewrapPath,&result.errors);
            if(result.config.pdfImport.enabled) {
                const QFileInfo environment(result.config.pdfImport.pythonEnvironmentPath),worker(result.config.pdfImport.workerPath),sandbox(result.config.pdfImport.bubblewrapPath);
                if(!environment.isAbsolute()||!environment.isDir()||!QFileInfo(environment.filePath()+"/bin/python").isExecutable()
                    ||!worker.isAbsolute()||!worker.isFile()||!sandbox.isAbsolute()||!sandbox.isExecutable())result.errors.append(QStringLiteral("PDF导入须指定Python隔离环境、解析脚本和bubblewrap的有效绝对路径"));
#ifndef Q_OS_LINUX
                result.errors.append(QStringLiteral("当前平台尚未装配PDF导入隔离宿主"));
#endif
            }
        }
    }
    const auto control = root.value(QStringLiteral("control"));
    if (!control.isUndefined()) {
        const auto fields=control.toObject();
        const QSet<QString> allowed{"enabled","protocolEnabled","automaticProtocolEnabled","protocolReleaseEnabled","typedProtocolEnabled","managedDirectEnabled"};
        bool valid=control.isObject()&&fields.value("enabled").isBool();
        for(auto it=fields.begin();it!=fields.end();++it)valid=valid&&allowed.contains(it.key())&&it.value().isBool();
        if(!valid)result.errors.append(QStringLiteral("control仅接受enabled/protocolEnabled/automaticProtocolEnabled/protocolReleaseEnabled/typedProtocolEnabled/managedDirectEnabled布尔字段"));
        else {result.config.controlEnabled=fields.value("enabled").toBool();result.config.protocolControlEnabled=fields.value("protocolEnabled").toBool();
            result.config.automaticProtocolControlEnabled=fields.value("automaticProtocolEnabled").toBool();result.config.protocolControlReleaseEnabled=fields.value("protocolReleaseEnabled").toBool();
            result.config.typedProtocolControlEnabled=fields.value("typedProtocolEnabled").toBool();
            result.config.managedDirectEnabled=fields.value("managedDirectEnabled").toBool();}
    }
    if(result.config.protocolControlEnabled&&!result.config.controlEnabled)
        result.errors.append(QStringLiteral("协议控制要求同时启用 control.enabled"));
    if((result.config.automaticProtocolControlEnabled||result.config.protocolControlReleaseEnabled)&&!result.config.protocolControlEnabled)
        result.errors.append(QStringLiteral("自动协议或解除要求显式启用协议控制"));
    if(result.config.managedDirectEnabled&&!result.config.protocolControlEnabled)
        result.errors.append(QStringLiteral("纳管直控要求显式启用协议控制"));
    if(result.config.typedProtocolControlEnabled&&!result.config.protocolControlEnabled)
        result.errors.append(QStringLiteral("人工遥调要求显式启用协议控制"));
    if (result.config.controlEnabled && (!result.config.identity.enabled || !result.config.forwardIngress.enabled))
        result.errors.append(QStringLiteral("启用控制需要身份服务和受管 Forward 入口"));

    if (root.contains("recoveryReview")) {
        const auto value=root.value("recoveryReview");const auto review=value.toObject();
        const QRegularExpression id(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9_-]{0,127}\\z"));
        if(!value.isObject()||review.size()!=2||!review.value("generationId").isString()
            ||!review.value("requestId").isString()||!id.match(review.value("generationId").toString()).hasMatch()
            ||!id.match(review.value("requestId").toString()).hasMatch()
            ||!result.config.identity.enabled||result.config.identity.bootstrapDefaultAdministrator
            ||result.config.forwardIngress.enabled||result.config.controlEnabled
            ||result.config.businessPresentation.isEmpty())
            result.errors.append(QStringLiteral("待启用模式须指定代次与原任务、已选业务和无引导身份服务，禁止采集入口或控制"));
        else result.config.recoveryReview={review.value("generationId").toString(),review.value("requestId").toString()};
    }

    if (!result.errors.isEmpty())
        result.config = AppConfig{};  // 失败不返回部分生效的配置

    return result;
}

}  // namespace powercommscada::app
