#include "powercommscada/auxiliary/PatrolWire.h"

#include <QRegularExpression>
#include <QStringList>

#include <cmath>
#include <string>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <iconv.h>
#endif

namespace powercommscada::auxiliary {
namespace {

constexpr qsizetype MaxReportBytes = 1024 * 1024;
constexpr qsizetype MaxLineCharacters = 4096;
constexpr qsizetype MaxReportRows = 4096;

enum class ReportSection { Measurement, Result };

void append16(QByteArray &bytes, quint16 value)
{
    bytes.append(static_cast<char>(value & 0xff));
    bytes.append(static_cast<char>(value >> 8));
}

std::optional<QString> decodeGbk(const QByteArray &bytes)
{
#ifdef Q_OS_WIN
    constexpr UINT GbkCodePage = 936;
    const auto inputSize = static_cast<int>(bytes.size());
    const int length = MultiByteToWideChar(GbkCodePage, MB_ERR_INVALID_CHARS, bytes.constData(), inputSize, nullptr, 0);
    if (length <= 0) return std::nullopt;
    std::wstring decoded(length, L'\0');
    if (MultiByteToWideChar(GbkCodePage, MB_ERR_INVALID_CHARS, bytes.constData(), inputSize, decoded.data(), length) != length)
        return std::nullopt;
    return QString::fromWCharArray(decoded.data(), length);
#else
    const auto codec = iconv_open("UTF-8", "GBK");
    if (codec == reinterpret_cast<iconv_t>(-1)) return std::nullopt;
    auto *input = const_cast<char *>(bytes.constData());
    size_t remainingInput = bytes.size();
    QByteArray utf8(bytes.size() * 3, Qt::Uninitialized);
    auto *output = utf8.data();
    size_t remainingOutput = utf8.size();
    const auto converted = iconv(codec, &input, &remainingInput, &output, &remainingOutput);
    iconv_close(codec);
    if (converted != 0 || remainingInput != 0) return std::nullopt;
    return QString::fromUtf8(utf8.constData(), output - utf8.data());
#endif
}

std::optional<quint16> parseIndex(const QString &text)
{
    if (text.isEmpty() || text.size() > 5) return std::nullopt;
    for (const QChar character : text) {
        if (character < u'0' || character > u'9') return std::nullopt;
    }
    bool valid = false;
    const auto index = text.toUShort(&valid);
    if (!valid) return std::nullopt;
    return index;
}

bool validColumns(const QStringList &columns, ReportSection section)
{
    if (columns.size() != (section == ReportSection::Measurement ? 6 : 4)) return false;
    if (columns[0] != QStringLiteral("@序号") && columns[0].compare(QStringLiteral("@Num"), Qt::CaseInsensitive) != 0)
        return false;
    if (columns[1] != QStringLiteral("站序号") || columns[2] != QStringLiteral("监控索引号")) return false;
    if (section == ReportSection::Result) {
        return columns[3] == QStringLiteral("结果") || columns[3] == QStringLiteral("联动结果")
            || columns[3].compare(QStringLiteral("result"), Qt::CaseInsensitive) == 0;
    }
    return columns[3] == QStringLiteral("设备名称")
        && (columns[4] == QStringLiteral("巡视值") || columns[4].compare(QStringLiteral("value"), Qt::CaseInsensitive) == 0)
        && (columns[5] == QStringLiteral("巡视时间") || columns[5].compare(QStringLiteral("time"), Qt::CaseInsensitive) == 0);
}

std::optional<PatrolReport> parseRow(const QStringList &fields, ReportSection section, const QTimeZone &timeZone)
{
    if (fields.size() != (section == ReportSection::Measurement ? 6 : 4) || !fields[0].startsWith(u'#'))
        return std::nullopt;
    const auto ordinal = parseIndex(fields[0].mid(1));
    const auto station = parseIndex(fields[1]);
    const auto monitor = parseIndex(fields[2]);
    if (!ordinal || *ordinal == 0 || !station || !monitor) return std::nullopt;

    PatrolReport report;
    report.station = *station;
    report.monitor = *monitor;
    if (section == ReportSection::Result) {
        if (fields[3] != QStringLiteral("0") && fields[3] != QStringLiteral("1")) return std::nullopt;
        report.success = fields[3] == QStringLiteral("1");
        return report;
    }

    static const QRegularExpression decimal(QStringLiteral(
        "\\A[+-]?(?:[0-9]+(?:\\.[0-9]*)?|\\.[0-9]+)(?:[eE][+-]?[0-9]+)?\\z"));
    if (fields[3].isEmpty() || !decimal.match(fields[4]).hasMatch()) return std::nullopt;
    bool valid = false;
    const double value = fields[4].toDouble(&valid);
    if (!valid || !std::isfinite(value)) return std::nullopt;

    const auto date = QDate::fromString(fields[5].left(10), QStringLiteral("yyyy-MM-dd"));
    const auto time = QTime::fromString(fields[5].mid(11), QStringLiteral("HH:mm:ss"));
    const auto observed = QDateTime(date, time, timeZone, QDateTime::TransitionResolution::Reject);
    if (!observed.isValid() || observed.toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) != fields[5])
        return std::nullopt;
    report.value = value;
    report.observedAt = observed;
    return report;
}

} // namespace

QByteArray encodePatrolNotice(quint16 station, quint16 monitor, PatrolNotice notice, const QDateTime &localTime)
{
    if (!localTime.isValid() || localTime.date().year() < 2000 || localTime.date().year() > 2099) return {};

    char type = 1;
    QByteArray attribute;
    QByteArray value;
    switch (notice) {
    case PatrolNotice::ManualAnalog:
        type = 2;
        [[fallthrough]];
    case PatrolNotice::ManualStatus:
        attribute = QByteArray::fromHex("b6afd7f7"); // 动作
        value = QByteArray::fromHex("d1b2cad3"); // 巡视
        break;
    case PatrolNotice::StatusClosed:
    case PatrolNotice::StatusOpen:
        attribute = QByteArray::fromHex("b1e4cebb"); // 变位
        value = QByteArray::fromHex(notice == PatrolNotice::StatusClosed ? "bacf" : "b7d6"); // 合 / 分
        break;
    case PatrolNotice::AnalogHigh:
    case PatrolNotice::AnalogLow:
        type = 2;
        attribute = QByteArray::fromHex("d4bdcfde"); // 越限
        value = QByteArray::fromHex(notice == PatrolNotice::AnalogHigh ? "c9cfcfde" : "cfc2cfde"); // 上限 / 下限
        break;
    default:
        return {};
    }

    auto frame = QByteArray::fromHex("eb90eb9055");
    append16(frame, station);
    append16(frame, monitor);
    frame.append(type);
    frame.append(static_cast<char>(attribute.size()));
    frame.append(attribute);
    frame.append(static_cast<char>(value.size()));
    frame.append(value);

    const auto time = localTime.time();
    const auto date = localTime.date();
    append16(frame, static_cast<quint16>(time.second() * 1000 + time.msec()));
    frame.append(static_cast<char>(time.minute()));
    frame.append(static_cast<char>(time.hour()));
    frame.append(static_cast<char>(date.day()));
    frame.append(static_cast<char>(date.month()));
    frame.append(static_cast<char>(date.year() - 2000));
    quint8 sum = 0;
    for (qsizetype offset = 5; offset < frame.size(); ++offset)
        sum = static_cast<quint8>(sum + static_cast<quint8>(frame.at(offset)));
    frame.append(static_cast<char>(sum));
    return frame;
}

std::optional<QVector<PatrolReport>> decodePatrolReport(const QByteArray &bytes, const QTimeZone &timeZone)
{
    if (bytes.isEmpty() || bytes.size() > MaxReportBytes || !timeZone.isValid()) return std::nullopt;
    const auto decoded = decodeGbk(bytes);
    if (!decoded) return std::nullopt;

    static const QRegularExpression startTag(QStringLiteral(
        "\\A<([\\p{L}_][\\p{L}0-9_.-]*::(设备状态|设备联动结果信息))(?: [A-Za-z_][A-Za-z_0-9.-]*='[^<>'\\r\\n]*')*>\\z"));
    static const QRegularExpression instruction(QStringLiteral("\\A<!Entity=[^<>]+!>\\z"));
    QVector<PatrolReport> reports;
    std::optional<ReportSection> section;
    QString closingTag;
    bool sawInstruction = false;
    bool sawColumns = false;
    bool sawMeasurement = false;
    bool sawResult = false;
    qsizetype firstRowOfSection = 0;

    for (auto line : decoded->split(u'\n')) {
        if (line.endsWith(u'\r')) line.chop(1);
        if (line.size() > MaxLineCharacters) return std::nullopt;
        for (const auto character : line) {
            if (character.category() == QChar::Other_Control && character != u'\t') return std::nullopt;
        }
        const auto trimmed = line.trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith(QStringLiteral("//"))) continue;

        if (!section) {
            if (!sawInstruction && !sawMeasurement && !sawResult && instruction.match(trimmed).hasMatch()) {
                sawInstruction = true;
                continue;
            }
            const auto tag = startTag.match(trimmed);
            if (!tag.hasMatch()) return std::nullopt;
            const bool measurement = tag.captured(2) == QStringLiteral("设备状态");
            bool &sawSection = measurement ? sawMeasurement : sawResult;
            if (sawSection) return std::nullopt;
            sawSection = true;
            section = measurement ? ReportSection::Measurement : ReportSection::Result;
            closingTag = QStringLiteral("</") + tag.captured(1) + u'>';
            sawColumns = false;
            firstRowOfSection = reports.size();
            continue;
        }
        if (trimmed == closingTag) {
            if (reports.size() == firstRowOfSection) return std::nullopt;
            section.reset();
            continue;
        }

        auto fields = line.split(u'\t');
        for (auto &field : fields) field = field.trimmed();
        if (!sawColumns) {
            if (!validColumns(fields, *section)) return std::nullopt;
            sawColumns = true;
            continue;
        }
        if (reports.size() >= MaxReportRows) return std::nullopt;
        const auto report = parseRow(fields, *section, timeZone);
        if (!report) return std::nullopt;
        reports.append(*report);
    }

    if (section || reports.isEmpty()) return std::nullopt;
    return reports;
}

} // namespace powercommscada::auxiliary
