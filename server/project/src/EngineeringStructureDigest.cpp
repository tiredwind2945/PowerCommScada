#include "powercommscada/project/EngineeringSetup.h"

namespace powercommscada::project {

// Preserve the versioned package fingerprint when rewriting imported references.
QByteArray engineeringStructureDigest(const QJsonObject &input) {
    auto structural=engineeringEditableSetup(input);
    auto options=structural.value("auxiliaryDraft").toObject();options.remove("runtime");
    structural["auxiliaryDraft"]=options;structural.remove("resolutions");
    auto files=[](QJsonArray values){for(int i=0;i<values.size();++i){auto f=values[i].toObject();f.remove("contentBase64");f.remove("size");f.remove("uploadId");
        auto defaults=f.value("defaults").toObject();for(const auto &key:{"nodeId","remoteAddress","port","commonAddress"})defaults.remove(key);f["defaults"]=defaults;values[i]=f;}return values;};
    auto sources=structural.value("sources").toArray();
    for(int i=0;i<sources.size();++i){auto s=sources[i].toObject();for(const auto &key:{"nodeId","remoteAddress","port","commonAddress","stationTimeZone"})s.remove(key);s["files"]=files(s.value("files").toArray());sources[i]=s;}
    structural["sources"]=sources;structural["drawings"]=files(structural.value("drawings").toArray());
    return engineeringDigest(structural);
}

} // namespace powercommscada::project
