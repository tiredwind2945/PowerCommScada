#pragma once

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <chrono>

// A common monotonic time base for the test and its local Forward subprocess.
// Each bounded record is appended in a single write to a file in the isolated run.
namespace formal_restart_timing {
inline const QByteArray &path() {
    static const auto value = qgetenv("POWERCOMMSCADA_TEST_RESTART_TIMELINE");
    return value;
}
inline void record(const char *event, QJsonObject fields = {}) {
    if (path().isEmpty()) return;
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    fields.insert("monoUs", qint64(std::chrono::duration_cast<std::chrono::microseconds>(now).count()));
    fields.insert("event", QString::fromLatin1(event));
    fields.insert("pid", QCoreApplication::applicationPid());
    QFile output(QString::fromLocal8Bit(path()));
    if (!output.open(QIODevice::WriteOnly | QIODevice::Append)) qFatal("Cannot open formal restart timeline");
    const auto row = QJsonDocument(fields).toJson(QJsonDocument::Compact) + '\n';
    if (output.write(row) != row.size() || !output.flush()) qFatal("Cannot write formal restart timeline");
}
}
