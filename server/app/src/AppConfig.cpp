#include "powercommscada/app/AppConfig.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>

namespace powercommscada::app {
namespace {

constexpr int kMinPort = 1;
constexpr int kMaxPort = 65535;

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
    readHttpSettings(root, &result.config, &result.errors);

    if (!result.errors.isEmpty())
        result.config = AppConfig{};  // 失败不返回部分生效的配置

    return result;
}

}  // namespace powercommscada::app
