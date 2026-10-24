#pragma once
#include "powercommscada/alarm/IRecoveryObservationRepository.h"
#include "powercommscada/alarm/ObservationRecovery.h"
#include "ProjectPackageCodec.h"
#include <optional>
namespace powercommscada::project {
class RecoveryObservationStreamPackageCodec final {
public:
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const alarm::RecoveryObservationStream &);
    static bool decode(QByteArrayView,ProjectPackageImportMode,std::optional<alarm::RecoveryObservationStream> *,QString *error=nullptr);
};
class RecoveryObservationPackageCodec final {
public:
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const QJsonObject &);
    static bool decode(QByteArrayView,ProjectPackageImportMode,std::optional<QJsonObject> *,QString *error=nullptr);
};
class RecoveryObservationBoundaryPackageCodec final {
public:
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const alarm::RecoveryObservationBoundaryRecord &);
    static bool decode(QByteArrayView,ProjectPackageImportMode,std::optional<alarm::RecoveryObservationBoundaryRecord> *,QString *error=nullptr);
};
class RecoveryObservationOperationPackageCodec final {
public:
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const alarm::ObservationRecoveryOperation &);
    static bool decode(QByteArrayView,ProjectPackageImportMode,std::optional<alarm::ObservationRecoveryOperation> *,QString *error=nullptr);
};
class RecoveryObservationInstallationPackageCodec final {
public:
    static PackageParticipantDescriptor descriptor();
    static QByteArray encode(const alarm::ObservationRecoveryInstallation &);
    static bool decode(QByteArrayView,ProjectPackageImportMode,std::optional<alarm::ObservationRecoveryInstallation> *,QString *error=nullptr);
};
}
