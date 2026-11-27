#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>

namespace powercommscada::project {

constexpr qsizetype MaximumStationSclBytes = 128 * 1024 * 1024;
struct SclAcquisitionCatalog {
    QJsonArray devices, reports, points;
    QByteArray runtimeXml;
    QString error;
};

// Empty IED requests only the station directory. Selection is always scoped to
// one MMS access point, including when two APs use identical logical names.
SclAcquisitionCatalog inspectStationScl(const QByteArray &xml, const QString &ied = {},
                                        const QString &accessPoint = {});
QString sclBindingId(const QString &pointId);
QString sclPointId(const QString &channel, const QString &ied, const QString &ap,
                   const QString &domain, const QString &valueReference);

QByteArray unpackStationScl(const QJsonObject &resource, QString *error = nullptr);
struct SclAcquisitionSelection {
    QJsonArray reports, points;
    QByteArray runtimeXml;
    QString error;
};
SclAcquisitionSelection selectSclPoints(const QJsonObject &source, const QJsonObject &originals);
}
