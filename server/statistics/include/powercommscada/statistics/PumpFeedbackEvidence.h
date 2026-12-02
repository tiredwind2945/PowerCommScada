#pragma once
#include "StatisticsConsumer.h"

namespace powercommscada::statistics {
// The caller supplies a slice of an authenticated, durably accepted native V2
// frame. Unclocked capture markers before the first sample have no duration.
bool projectPumpFeedback(const Plan &, qint64 enabledFromNanos, const QJsonObject &frame,
                         const QJsonArray &rows, const QJsonObject &position,
                         EvidenceBatch *out, QString *error);
}
