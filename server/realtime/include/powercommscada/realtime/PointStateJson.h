#pragma once
#include "powercommscada/realtime/PointPartitionStore.h"
#include <QJsonObject>
namespace powercommscada::realtime {
QJsonObject pointStateJson(const PointState &point);
}
