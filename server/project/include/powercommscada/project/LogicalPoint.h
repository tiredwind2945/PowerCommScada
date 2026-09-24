#pragma once

#include <QDateTime>
#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <QStringView>
#include <QVector>

namespace powercommscada::project {

enum class LogicalPointType { SinglePoint, DoublePoint, Analog, Counter, Enumeration, Text };

struct Iec104InputBinding
{
    QString bindingId;
    QString channelId;
    quint32 ioa = 0;
    quint8 typeId = 0;
    bool enabled = false;

    bool operator==(const Iec104InputBinding &other) const;
    bool operator!=(const Iec104InputBinding &other) const
    { return !(*this == other); }
};

struct LogicalPoint
{
    QString projectId;
    QString revisionId;
    QString pointId;
    LogicalPointType type = LogicalPointType::SinglePoint;
    QString name;
    QString unit;
    QVector<Iec104InputBinding> iec104Inputs;
    quint64 rowVersion = 1;
    QDateTime createdAtUtc;
    QDateTime updatedAtUtc;

    bool operator==(const LogicalPoint &other) const;
};

QString logicalPointTypeName(LogicalPointType type);
bool parseLogicalPointType(QStringView text, LogicalPointType *type);
QByteArray encodeIec104InputBindings(const QVector<Iec104InputBinding> &bindings);
bool decodeIec104InputBindings(QByteArrayView payload,
                               QVector<Iec104InputBinding> *bindings,
                               QString *error = nullptr);
bool validateLogicalPoint(const LogicalPoint &point, QString *error = nullptr);

}  // namespace powercommscada::project
