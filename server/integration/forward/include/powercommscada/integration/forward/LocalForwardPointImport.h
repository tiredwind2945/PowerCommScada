#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QString>

namespace powercommscada::integration::forward_ {

// Parse one bounded point table into an in-memory configuration candidate.
// The caller may select columns explicitly or use the original automatic rules.
// Nothing is persisted by this function.
struct LocalForwardPointImportRequest {
    QJsonObject file; // shared engineering file contract; mutually exclusive with legacy fields
    bool reimport = false; // merge against the saved acquisition source baseline
    QJsonObject resolutions;
    QJsonObject preview;
    QByteArray content;
    QString format; // csv, tsv, txt, xls, xlsx
    QString sheetName;
    int headerRow = 1;
    QString channelId;
    QJsonObject configuration;
    QJsonObject columns; // name, address; id/typeId unless supplied below; optional unit
    bool autoRecognize = false; // use original bounded automatic worksheet/header rules
    int ioaStart = 1;
    int dataEndRow = 0; // zero reads to the end of the selected worksheet
    bool generateIds = false;
    int defaultTypeId = 0; // explicit IEC 104 type when there is no type column
};
struct LocalForwardPointImportResult {
    QJsonObject configuration;
    QString code, message;
    int row = 0;
    int count = 0;
    QJsonObject check; // bounded shared file diagnostics, including invalid input
    QJsonObject reimportReport;
    bool ok() const { return code.isEmpty() && count > 0; }
};
LocalForwardPointImportResult importLocalForwardPoints(const LocalForwardPointImportRequest &request);
LocalForwardPointImportResult reimportLocalForwardPoints(const LocalForwardPointImportRequest &request);
bool validateLocalForwardPointTable(QStringView channelId, const QJsonObject &, QString *error = nullptr);
}
