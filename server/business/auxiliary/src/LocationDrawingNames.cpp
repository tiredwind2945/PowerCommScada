#include "powercommscada/business/auxiliary/LocationDrawingNames.h"
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QtMath>
#include <optional>

namespace powercommscada::business::auxiliary {
namespace {

struct FloorEvidence {
    QString floor;
    QString area;
    std::optional<int> elevationMm;
};

int floorNumber(const QString &value)
{
    bool ok = false;
    const int number = value.toInt(&ok);
    if (ok) return number;
    const auto digits = QStringLiteral("一二三四五六七八九");
    if (value == QStringLiteral("两")) return 2;
    if (value.size() == 1 && digits.contains(value)) return int(digits.indexOf(value)) + 1;
    const auto parts = value.split(QStringLiteral("十"));
    if (parts.size() != 2) return 0;
    return 10 * (parts[0].isEmpty() ? 1 : int(digits.indexOf(parts[0])) + 1)
        + (parts[1].isEmpty() ? 0 : int(digits.indexOf(parts[1])) + 1);
}

FloorEvidence evidence(QString text)
{
    text = text.normalized(QString::NormalizationForm_KC).toUpper();
    text.replace(QStringLiteral("%%P"), QStringLiteral("±")).replace(QChar(0x2212), QLatin1Char('-'));
    static const QRegularExpression floorToken(QStringLiteral(
        "(?<![A-Z0-9])(?:B([1-9][0-9]?)F?|([1-9][0-9]?)\\s*F)(?![A-Z0-9])"
        "|(地下|负)?(?:第)?(?<![0-9.])([1-9][0-9]?|[一二两三四五六七八九十]{1,3})\\s*(?:楼(?!梯)|层)"
        "|(首层|地面层|屋面层?|屋顶层?)"));
    static const QRegularExpression elevationToken(QStringLiteral(
        "(?:标高\\s*[:：]?\\s*([+±-]?[0-9]{1,3}\\.[0-9]{1,3})\\s*M"
        "|(?<![A-Z0-9.])([+±-]?[0-9]{1,3}\\.[0-9]{1,3})\\s*M\\s*层)"));
    static const QRegularExpression sf6Area(QStringLiteral("(?<![A-Z0-9])SF\\s*6\\s*(?:设备|区域|区|平面)"));

    QSet<QString> floors;
    auto floorHits = floorToken.globalMatch(text);
    while (floorHits.hasNext()) {
        const auto match = floorHits.next();
        if (!match.captured(1).isEmpty()) floors.insert(QStringLiteral("B") + match.captured(1));
        else if (!match.captured(2).isEmpty()) floors.insert(match.captured(2) + QStringLiteral("F"));
        else if (!match.captured(4).isEmpty()) {
            const int number = floorNumber(match.captured(4));
            if (number <= 0) continue;
            floors.insert(match.captured(3).isEmpty() ? QString::number(number) + QStringLiteral("F")
                                                     : QStringLiteral("B") + QString::number(number));
        } else if (match.captured(5).startsWith(QStringLiteral("屋"))) floors.insert(QStringLiteral("屋面"));
        else floors.insert(QStringLiteral("1F"));
    }
    QSet<int> elevations;
    auto elevationHits = elevationToken.globalMatch(text);
    while (elevationHits.hasNext()) {
        const auto match = elevationHits.next();
        QString number = match.captured(1).isEmpty() ? match.captured(2) : match.captured(1);
        if (number.startsWith(QChar(0x00b1))) {
            number.remove(0, 1);
            if (number.toDouble() != 0) continue;
        }
        elevations.insert(qRound(number.toDouble() * 1000));
    }
    return {floors.size() == 1 ? *floors.cbegin() : QString{},
        sf6Area.match(text).hasMatch() ? QStringLiteral("SF6") : QString{},
        elevations.size() == 1 ? std::optional<int>(*elevations.cbegin()) : std::nullopt};
}

FloorEvidence drawingEvidence(const LocationDrawingTitle &drawing)
{
    auto result = evidence(drawing.sourceName);
    QSet<QString> pageFloors, pageAreas;
    QSet<int> pageElevations;
    for (const auto &title : drawing.pageTitles) {
        const auto parsed = evidence(title);
        if (!parsed.floor.isEmpty()) pageFloors.insert(parsed.floor);
        if (!parsed.area.isEmpty()) pageAreas.insert(parsed.area);
        if (parsed.elevationMm) pageElevations.insert(*parsed.elevationMm);
    }
    if (!pageFloors.isEmpty()) result.floor = pageFloors.size() == 1 ? *pageFloors.cbegin() : QString{};
    if (!pageAreas.isEmpty()) result.area = pageAreas.size() == 1 ? *pageAreas.cbegin() : QString{};
    if (!pageElevations.isEmpty())
        result.elevationMm = pageElevations.size() == 1 ? std::optional<int>(*pageElevations.cbegin()) : std::nullopt;
    return result;
}

QString floorAtElevation(int mm, const QMap<int, QSet<QString>> &levels)
{
    const auto known = levels.value(mm);
    if (known.size() == 1) return *known.cbegin();
    if (levels.contains(0) && known.isEmpty()) {
        int number = mm < 0 ? 0 : 1;
        for (auto level = levels.cbegin(); level != levels.cend(); ++level) {
            if ((mm < 0 && level.key() >= mm && level.key() < 0) ||
                (mm > 0 && level.key() > 0 && level.key() <= mm)) ++number;
        }
        const auto label = mm < 0 ? QStringLiteral("B%1").arg(number) : QStringLiteral("%1F").arg(number);
        // Explicit numbering elsewhere can show that the elevation series is incomplete.
        for (auto level = levels.cbegin(); level != levels.cend(); ++level) {
            if (level.key() != mm && level.value().contains(label)) return {};
        }
        return label;
    }
    return {};
}

} // namespace

QString locationFloorHint(const QString &name)
{
    const auto parsed = evidence(name);
    if (parsed.floor.isEmpty() && parsed.elevationMm == 0) return QStringLiteral("1F");
    return parsed.floor;
}

QHash<QString, QString> locationDrawingNames(const QList<LocationDrawingTitle> &drawings)
{
    QHash<QString, FloorEvidence> evidenceByScreen;
    QHash<QString, QMap<int, QSet<QString>>> levelsByStation;
    QHash<QString, QSet<QString>> used;
    for (const auto &drawing : drawings) {
        const auto parsed = drawingEvidence(drawing);
        evidenceByScreen.insert(drawing.screenId, parsed);
        if (parsed.elevationMm) {
            auto &labels = levelsByStation[drawing.stationId][*parsed.elevationMm];
            if (!parsed.floor.isEmpty()) labels.insert(parsed.floor);
        }
        if (!drawing.savedName.isEmpty()) used[drawing.stationId].insert(drawing.savedName);
    }

    QHash<QString, QString> names;
    for (const auto &drawing : drawings) {
        if (!drawing.savedName.isEmpty()) {
            names.insert(drawing.screenId, drawing.savedName);
            continue;
        }
        const auto &parsed = evidenceByScreen[drawing.screenId];
        auto floor = parsed.floor;
        if (floor.isEmpty() && parsed.elevationMm) {
            floor = floorAtElevation(*parsed.elevationMm, levelsByStation[drawing.stationId]);
            if (floor.isEmpty())
                floor = QStringLiteral("标高 %1m").arg(*parsed.elevationMm / 1000.0, 0, 'f', 3);
        }
        if (!parsed.area.isEmpty()) floor = floor.isEmpty() ? parsed.area : floor + QStringLiteral(" · ") + parsed.area;
        auto &reserved = used[drawing.stationId];
        QString name = floor;
        for (int ordinal = 1; name.isEmpty() || reserved.contains(name); ++ordinal)
            name = floor.isEmpty() ? QStringLiteral("平面图 %1").arg(ordinal)
                                   : QStringLiteral("%1 · 图%2").arg(floor).arg(ordinal + 1);
        reserved.insert(name);
        names.insert(drawing.screenId, name);
    }
    return names;
}

bool isOriginalFileLocationName(const QString &name, const QString &sourceName)
{
    if (!sourceName.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)) return false;
    const auto stem = sourceName.chopped(4);
    if (name == stem.left(128)) return true;
    if (!name.startsWith(stem + QStringLiteral(" · 第"))) return false;
    const auto maxPage = 64;
    for (int page = 1; page <= maxPage; ++page)
        if (name == (stem + QStringLiteral(" · 第%1页").arg(page)).left(128)) return true;
    return false;
}

} // namespace powercommscada::business::auxiliary
