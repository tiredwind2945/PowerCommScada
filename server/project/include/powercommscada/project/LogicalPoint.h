#pragma once

#include "powercommscada/history/HistoryRecordSelector.h"

#include <QDateTime>
#include <QByteArray>
#include <QByteArrayView>
#include <QString>
#include <QStringView>
#include <QVector>
#include <optional>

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

// Display meanings for the two raw single-point values. Defaults carry their
// rule and remain distinguishable from an operator-confirmed mapping.
struct SinglePointStateSemantics
{
    QString falseText;
    QString trueText;
    QString origin = QStringLiteral("manual");
    QString ruleVersion;
    QString category;
    // Non-empty pair records the explicitly confirmed raw codes of a double
    // point or enumeration. Empty means the original single-point text form.
    QString openValue;
    QString closedValue;
    bool operator==(const SinglePointStateSemantics &other) const
    { return falseText == other.falseText && trueText == other.trueText
        && origin == other.origin && ruleVersion == other.ruleVersion && category == other.category
        && openValue == other.openValue && closedValue == other.closedValue; }
    bool operator!=(const SinglePointStateSemantics &other) const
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
    // 缺省不记录历史；纳入草稿/发布修订，运行侧只读取已生效版本。
    std::optional<history::HistoryRecordPolicy> historyPolicy;
    std::optional<SinglePointStateSemantics> stateSemantics;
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
QByteArray encodeHistoryRecordPolicy(const history::HistoryRecordPolicy &policy);
bool decodeHistoryRecordPolicy(QByteArrayView payload,
                               history::HistoryRecordPolicy *policy,
                               QString *error = nullptr);
QByteArray encodeSinglePointStateSemantics(const SinglePointStateSemantics &mapping);
bool decodeSinglePointStateSemantics(QByteArrayView payload,
                                    SinglePointStateSemantics *mapping,
                                    QString *error = nullptr);
bool validateLogicalPoint(const LogicalPoint &point, QString *error = nullptr);

}  // namespace powercommscada::project
