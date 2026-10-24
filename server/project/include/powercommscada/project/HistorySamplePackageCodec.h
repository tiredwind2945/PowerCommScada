#pragma once

#include "powercommscada/history/HistorySample.h"
#include "powercommscada/project/ProjectPackageCodec.h"

#include <optional>

namespace powercommscada::project {

/// 历史样本只参与完整备份；工程导入和克隆不恢复旧数据。
class HistorySamplePackageCodec final
{
public:
    static constexpr quint32 SchemaVersion = 1;
    static PackageParticipantDescriptor descriptor();
    static PackageParticipantDescriptor calculatedDescriptor();
    static QByteArray encodeCalculated(const history::HistorySample &sample);
    static bool decodeCalculated(QByteArrayView payload, ProjectPackageImportMode mode,
        std::optional<history::HistorySample> *sample, QString *error = nullptr);
    static QByteArray encode(const history::HistorySample &sample);
    static bool decode(QByteArrayView payload, ProjectPackageImportMode mode,
                       std::optional<history::HistorySample> *sample,
                       QString *error = nullptr);
};

}  // namespace powercommscada::project
