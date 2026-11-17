#include "powercomm/forwardwire/LocalMemoryLog.h"
#include <QDateTime>
#include <QJsonArray>
#include <QMutex>
#include <QMutexLocker>
#include <QQueue>
#include <limits>

namespace PowerComm::ForwardWire {
namespace {
QMutex mutex;
QQueue<QJsonObject> entries;
quint64 dropped=0;
void capture(QtMsgType type,const QMessageLogContext &context,const QString &message) {
    QMutexLocker lock(&mutex);
    if (entries.size()>=1024) { entries.dequeue(); if (dropped<std::numeric_limits<quint64>::max()) ++dropped; }
    const char *level=type==QtDebugMsg ? "debug" : type==QtInfoMsg ? "info" : type==QtWarningMsg ? "warning" : type==QtCriticalMsg ? "error" : "fatal";
    entries.enqueue({{"time",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
        {"level",QString::fromLatin1(level)},{"category",QString::fromUtf8(context.category ? context.category : "").left(128)},
        {"message",message.left(2048)}});
}
}
void LocalMemoryLog::install() { qInstallMessageHandler(capture); }
QJsonObject LocalMemoryLog::snapshot() {
    QMutexLocker lock(&mutex); QJsonArray values;
    for (const auto &entry : entries) values.append(entry);
    return {{"entries",values},{"dropped",QString::number(dropped)}};
}
}
