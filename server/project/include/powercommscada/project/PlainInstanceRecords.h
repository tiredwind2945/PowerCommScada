#pragma once

#include <QByteArrayView>
#include <QJsonObject>
#include <QString>
#include <memory>

namespace powercommscada::project {

// Private local staging only. No live installation, authorization or activation.
// Each record retains its exact bytes; the production codec validates its type.
class PlainInstanceRecordsWriter final {
public:
    static std::unique_ptr<PlainInstanceRecordsWriter> open(
        const QString &directory, quint32 sourceSchemaVersion, QString *error);
    ~PlainInstanceRecordsWriter();
    bool append(QStringView participant, QByteArrayView record, QString *error);
    bool finish(const QJsonObject &snapshot, QString *error);
private:
    class Impl;
    explicit PlainInstanceRecordsWriter(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> d;
};

// Consumes a private records directory produced by the writer or ZIP staging.
// Verifies the entire directory, every typed record and the bounded reference
// graph using the production projector; returns metadata only. No SQL install.
bool verifyPlainInstanceRecords(const QString &directory, quint32 supportedSchemaVersion,
                               QJsonObject *catalog, QString *error);
}
