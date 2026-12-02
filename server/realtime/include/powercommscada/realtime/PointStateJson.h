#pragma once
#include "powercommscada/realtime/PointPartitionStore.h"
#include <QJsonObject>
namespace powercommscada::realtime {
QJsonObject pointValueJson(const TypedValue &value);
QJsonObject pointStateJson(const PointState &point);
}
