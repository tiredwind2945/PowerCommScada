#pragma once

#include <powercomm/app/error.h>
#include <powercomm/app/model/projectmodel.h>
#include <QJsonObject>
#include <QTemporaryDir>
#include <memory>

namespace PowerComm::ForwardModel {

class Iec61850Resources final {
public:
    static constexpr qsizetype MaximumResourceBytes = 2 * 1024 * 1024;
    static constexpr qsizetype MaximumBundleBytes = 4 * 1024 * 1024;
    static constexpr int MaximumResources = 4;
    static constexpr int MaximumXmlDepth = 64;
    static constexpr int MaximumXmlNodes = 100000;
    static constexpr int MaximumExpandedNodes = 100000;
    static constexpr int MaximumExpandedLeaves = 10000;
    static constexpr qsizetype MaximumExpandedTextBytes = 16 * 1024 * 1024;
    static constexpr int MaximumCatalogItems = 1000;

    struct Resolution {
        PowerComm::App::ResolvedProjectResources resources;
        std::shared_ptr<QTemporaryDir> directory;
    };

    static PowerComm::App::AppResult<QJsonObject> inspect(const QJsonObject &body);
    static PowerComm::App::AppResult<Resolution> resolve(const QJsonObject &project,bool partitioned=false);
};

} // namespace PowerComm::ForwardModel
