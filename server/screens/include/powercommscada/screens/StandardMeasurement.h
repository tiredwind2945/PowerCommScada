#pragma once
#include <QJsonObject>
#include <QString>

namespace powercommscada::screens {

// Mirrors standard-markers.mjs. Component and collector binding slots are
// template placeholders, not owner-scoped equipment slots.
inline QString standardMeasurementSlotId(const QJsonObject &element)
{
    if (!element.contains("equipmentId") || !element.contains("bindingSlot")
        || element.contains("modelRef") || element.contains("componentRef") || element.contains("panel"))
        return {};
    const auto slot = element.value("bindingSlot").toObject();
    const auto kind = element.value("kind").toString();
    if ((kind == u"breaker" || kind == u"disconnector") && slot.value("property") == "state"
        && element.value("primaryRef").toObject().value("role") == "device")
        return slot.value("key").toString();
    if (kind != u"value" || element.contains("primaryRef") || slot.value("property") != "value")
        return {};
    const auto group = element.value("groupId").toString();
    for (const auto prefix : {u"std-current-", u"std-power-", u"std-reactive-", u"std-voltage-"}) {
        if (group.startsWith(QStringView(prefix)) && group.size() > QStringView(prefix).size())
            return slot.value("key").toString();
    }
    return {};
}

}
