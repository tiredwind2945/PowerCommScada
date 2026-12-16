#pragma once

#include "powercommscada/integration/forward/ForwardControlAdmission.h"
#include <memory>
#include <QJsonArray>
#include <QJsonObject>

namespace PowerCommForwarder::Infrastructure {

// Wire addressing is publication metadata, never the identity of a target or peer.
struct ForwardControlRouteEntry {
    powercommscada::integration::forward_::ForwardControlRoute route;
    quint16 commonAddress=0;
    quint32 informationAddress=0;
    bool directExecute=false; // Only the native loopback IEC104 ingress may use this mode.
};

class ForwardControlRouteStore final {
public:
    using Entries=QVector<ForwardControlRouteEntry>;
    using Targets=powercommscada::control::ControlTargetSet;
    // Caller binds this to a verified actor and current publication permission.
    using Authorize=std::function<bool(QStringView project,const Entries &previous,const Entries &proposed)>;
    using PublishAuthorize=std::function<bool(QStringView actor,QStringView project,
        const Entries &previous,const Entries &proposed)>;
    enum class PublicationPolicy { ConfigurationOnly, Local104OnActivation };
    enum class Status { Ok, Invalid, Conflict, Forbidden, Unavailable };
    struct Result {
        Status status=Status::Unavailable;
        qint64 generation=0;
        QByteArray draftSha256;
        Entries published;
        std::optional<Entries> draft;
        bool local104OnActivation=false;
        QJsonObject publishedModes,draftModes;
    };

    ForwardControlRouteStore(QString absolutePath,QString project);
    ~ForwardControlRouteStore();
    bool open();
    bool openReadOnly();
    std::optional<bool> targetReferenced(QStringView targetId);
    static std::optional<Entries> decodeRows(const QJsonArray &);
    static QJsonArray encodeRows(const Entries &);
    Result read(const Targets &currentTargets);
    Result saveDraft(const Entries &,const Targets &,qint64 expectedGeneration,
                     QByteArray expectedDraftSha256,const Authorize &,std::optional<QJsonObject> channelModes={});
    Result publish(const Targets &,qint64 expectedGeneration,QByteArray draftSha256,
                   QStringView authenticatedActor,const PublishAuthorize &,
                   PublicationPolicy policy=PublicationPolicy::ConfigurationOnly);
    // A route-only backup; never includes actor credentials or operations.
    std::optional<QByteArray> exportPublished(const Targets &currentTargets);
    // Restore is only an authorized draft. The package cannot set the live generation.
    Result stageImport(QByteArrayView,const Targets &,qint64 expectedGeneration,
                       QByteArray expectedDraftSha256,const Authorize &);
    // Re-stage the previous release after revalidation. Never enables control.
    Result stageRollback(const Targets &,qint64 expectedGeneration,QByteArray expectedDraftSha256,const Authorize &);
private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
}
