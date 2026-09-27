#pragma once
#include "powercommscada/history/EventHistorySample.h"
namespace powercommscada::integration::forward_ {
class EventHistorySampleCodec final {
public:
    static bool encode(const history::EventHistorySample &, QByteArray *bytes);
    static bool decode(QByteArrayView bytes, history::EventHistorySample *sample);
};
}
