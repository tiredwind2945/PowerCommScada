#pragma once

#include <powercomm/app/model/projectmodel.h>
#include <powercomm/app/model/projectmodeljsoncodec.h>
#include <powercomm/iec61850/iec61850types.h>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace Iec61850Fixture {
inline const QString ied = QStringLiteral("IED1");
inline const QString accessPoint = QStringLiteral("S1");
inline const QString domain = QStringLiteral("FUNCTIONAL_LD");
inline const QString report = QStringLiteral("LLN0$RP$urcb");
inline const QString statusReference = QStringLiteral("LLN0$ST$Mod$stVal");
inline const QString statusQuality = QStringLiteral("LLN0$ST$Mod$q");
inline const QString statusTime = QStringLiteral("LLN0$ST$Mod$t");
inline const QString measurementReference = QStringLiteral("LLN0$MX$AnIn$mag$f");
inline const QString measurementQuality = QStringLiteral("LLN0$MX$AnIn$q");
inline const QString measurementTime = QStringLiteral("LLN0$MX$AnIn$t");

inline QByteArray content(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
inline QString id(const QByteArray &bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}
inline QJsonObject resource(const QByteArray &bytes) {
    const auto hash = id(bytes);
    return {{"id", hash}, {"fileName", "iec61850_minimal.scd"}, {"sha256", hash},
            {"contentBase64", QString::fromLatin1(bytes.toBase64())}};
}
inline PowerComm::App::Iec61850Address address(bool measurement,
                                             PowerComm::App::Iec61850Access access) {
    return {ied, accessPoint, domain,
            measurement ? measurementReference : statusReference,
            measurement ? measurementQuality : statusQuality,
            measurement ? measurementTime : statusTime, access};
}
inline QJsonObject project(const PowerComm::App::ProjectModel &model, const QByteArray &bytes) {
    const auto encoded = PowerComm::App::ProjectModelJsonCodec::encode(model);
    if (!encoded) return {};
    auto result = QJsonDocument::fromJson(encoded.value()).object();
    result.insert("iec61850Resources", QJsonArray{resource(bytes)});
    return result;
}
inline std::optional<PowerComm::Iec61850::Quality> readQuality(const QVariant &value) {
    return PowerComm::Iec61850::decodeQuality(QByteArray::fromHex(value.toString().toLatin1()));
}
}
