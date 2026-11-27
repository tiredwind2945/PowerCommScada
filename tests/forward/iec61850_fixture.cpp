#include "iec61850_fixture_support.h"
#include <powercomm/iec61850/iec61850client.h>
#include <powercomm/iec61850/iec61850server.h>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QLoggingCategory>
#include <QTcpServer>
#include <QTextStream>
#include <QTimer>

#ifndef FORWARDER_IEC61850_SCD
#define FORWARDER_IEC61850_SCD ""
#endif

using namespace PowerComm::Iec61850;
using namespace Iec61850Fixture;

static void output(const QJsonObject &value) {
    QTextStream(stdout) << QJsonDocument(value).toJson(QJsonDocument::Compact) << Qt::endl;
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QLoggingCategory::setFilterRules(QStringLiteral("powercomm.comm.packet.*=false"));
    QCommandLineParser options;
    options.setApplicationDescription(QStringLiteral("Test-only real MMS source / observer; no business persistence acknowledgement."));
    options.addHelpOption();
    options.addOptions({
        {"mode", "source or observer", "mode", "source"},
        {"address", "MMS listen / remote address", "address", "127.0.0.1"},
        {"port", "MMS TCP port (source allows 0 to select a free port)", "port", "0"},
        {"scd", "SCD model path", "path", QString::fromUtf8(FORWARDER_IEC61850_SCD)},
        {"interval-ms", "Source update / observer read cycle interval", "ms", "1000"},
        {"double-status", "Cycle through the four Dbpos states"},
        {"integer-status", "Emit signed INT64 status samples around 2^53; requires matching SCD"},
        {"quality", "Source quality: good, suspect or bad", "quality", "good"},
        {"seconds", "Exit after this many seconds; 0 runs until stopped", "seconds", "0"}});
    options.process(app);
    bool ok = false;
    int selectedPort = options.value("port").toInt(&ok);
    if (!ok || selectedPort < 0 || selectedPort > 65535) return 2;
    const int interval = options.value("interval-ms").toInt(&ok);
    if (!ok || interval < 100 || interval > 86400000) return 2;
    const int seconds = options.value("seconds").toInt(&ok);
    if (!ok || seconds < 0 || seconds > 86400) return 2;
    if (seconds) QTimer::singleShot(seconds * 1000, &app, &QCoreApplication::quit);
    const QString mode = options.value("mode");
    if (mode != "source" && mode != "observer") return 2;
    if (!selectedPort && mode == "source") {
        QTcpServer probe;
        if (!probe.listen(QHostAddress::LocalHost, 0)) return 3;
        selectedPort = probe.serverPort();
    }
    if (!selectedPort) return 2;
    const QString selectedAddress = options.value("address");
    if (mode == "source") {
        const QString modelPath = options.value("scd");
        if (content(modelPath).isEmpty()) return 4;
        Quality quality;
        const auto qualityName = options.value("quality");
        if (qualityName == "suspect") quality.validity = QualityValidity::Questionable;
        else if (qualityName == "bad") quality.validity = QualityValidity::Invalid;
        else if (qualityName != "good") return 2;
        Iec61850Server server;
        server.setScdFile(modelPath);
        server.setIedFilter({ied});
        QTimer updates;
        updates.setInterval(interval);
        quint64 sequence = 0;
        const auto update = [&] {
            ++sequence;
            const auto time = utcTimeFromDateTime(QDateTime::currentDateTimeUtc());
            for (bool measurement : {false, true}) {
                const auto reference = measurement ? measurementReference : statusReference;
                const QVariant value = measurement ? QVariant(float(sequence) / 4.0f)
                    : options.isSet("double-status") ? QVariant(int(sequence % 4))
                    : options.isSet("integer-status") ? QVariant::fromValue(qint64{9007199254740992LL} + (sequence % 2 ? 1 : -1))
                    : QVariant(bool(sequence % 2));
                const auto requestId = server.requestDataUpdateAtAccessPoint(ied, accessPoint,
                    domain + '/' + reference, value, quality, time);
                output({{"event", "update"}, {"sequence", QString::number(sequence)},
                        {"requestId", QString::number(requestId)}, {"reference", reference},
                        {"value", QJsonValue::fromVariant(value)}, {"quality", qualityName},
                        {"sourceTime", time.absoluteUtc.toString(Qt::ISODateWithMs)}});
            }
        };
        QObject::connect(&server, &Iec61850Server::stateChanged, &app, [&](auto state) {
            if (state == Iec61850Server::Running) {
                output({{"event", "ready"}, {"mode", mode}, {"address", selectedAddress},
                        {"port", selectedPort}, {"scd", modelPath}, {"resourceId", id(content(modelPath))}});
                update(); updates.start();
            }
        });
        QObject::connect(&updates, &QTimer::timeout, &app, update);
        QObject::connect(&server, &Iec61850Server::dataUpdateFinished, &app,
            [&](quint64 requestId, auto result) {
                output({{"event", "updateFinished"}, {"requestId", QString::number(requestId)},
                        {"result", int(result)}});
            });
        QObject::connect(&server, &Iec61850Server::errorOccurred, &app,
            [&](const PowerComm::Error &error) {
                output({{"event", "error"}, {"message", error.message}}); app.exit(5);
            });
        if (!server.startServer(selectedAddress, selectedPort)) return 5;
        const int result = app.exec();
        return server.shutdownAndWait(5000) ? result : 6;
    }

    Iec61850Client client;
    client.setAssociationTimeoutMs(5000);
    client.setRequestTimeoutMs(5000);
    QTimer reads;
    reads.setInterval(interval);
    const QStringList references{statusReference, statusQuality, statusTime,
                                 measurementReference, measurementQuality, measurementTime};
    int nextReference = 0;
    bool pending = false;
    const auto readNext = [&] {
        if (!client.isAssociated() || pending) return;
        pending = client.readVariable(domain, references.at(nextReference));
        if (pending) nextReference = (nextReference + 1) % references.size();
    };
    QObject::connect(&client, &Iec61850Client::stateChanged, &app, [&](auto state) {
        if (state == Iec61850Client::Associated) {
            output({{"event", "ready"}, {"mode", mode}, {"address", selectedAddress}, {"port", selectedPort}});
            pending = client.setReportEnabled(domain, report, true);
        }
    });
    QObject::connect(&client, &Iec61850Client::reportControlFinished, &app,
        [&](const QString &, const QString &, auto action, const PowerComm::Error &error) {
            pending = false;
            output({{"event", "reportControl"}, {"action", int(action)}, {"ok", !bool(error)}, {"message", error.message}});
            if (!error && action == Iec61850Client::ReportControlAction::Enable) {
                pending = client.triggerGeneralInterrogation(domain, report);
            } else { reads.start(); readNext(); }
        });
    QObject::connect(&client, &Iec61850Client::valueRead, &app,
        [&](const QString &, const QString &reference, const QVariant &value, const PowerComm::Error &error) {
            pending = false;
            QJsonObject result{{"event", "read"}, {"reference", reference}, {"ok", !bool(error)},
                               {"value", QJsonValue::fromVariant(value)}, {"message", error.message}};
            if (reference.endsWith("$q")) {
                const auto quality = readQuality(value);
                if (quality) result.insert("qualityBits", int(encodeQuality(*quality)));
            }
            if (reference.endsWith("$t")) result.insert("sourceTime", value.toDateTime().toUTC().toString(Qt::ISODateWithMs));
            output(result);
            if (nextReference) QTimer::singleShot(0, &app, readNext);
        });
    QObject::connect(&reads, &QTimer::timeout, &app, readNext);
    QObject::connect(&client, &Iec61850Client::reportReceived, &app,
        [&](const QString &dataset, const QVector<ReportItem> &items, const ReportMetadata &metadata) {
            QJsonArray values;
            for (const auto &item : items) {
                QJsonObject value{{"reference", item.ref}, {"value", QJsonValue::fromVariant(item.value)}, {"ok", item.ok}};
                if (item.quality) value.insert("qualityBits", int(encodeQuality(*item.quality)));
                if (item.utcTime) value.insert("sourceTime", item.utcTime->absoluteUtc.toString(Qt::ISODateWithMs));
                values.append(value);
            }
            output({{"event", "report"}, {"dataset", dataset}, {"reportId", metadata.reportId},
                    {"confRev", int(metadata.configurationRevision)}, {"items", values}});
        });
    QObject::connect(&client, &Iec61850Client::errorOccurred, &app,
        [&](const PowerComm::Error &error) { output({{"event", "error"}, {"message", error.message}}); });
    client.connectTo(selectedAddress, selectedPort);
    const int result = app.exec();
    client.disconnect();
    return result;
}
