#include "powercommscada/project/ObservationMonoPackageCodec.h"
#include <powercomm/forwardwire/RecoveryObservation.h>
namespace powercommscada::project {
namespace R=PowerComm::ForwardWire::Recovery;
namespace {
QByteArray wrap(const char *type,const QByteArray &bytes){if(bytes.isEmpty())return {};return R::encode({{"schemaVersion",QJsonDocument::fromJson(bytes).object()["schemaVersion"]==QJsonValue(2)?2:1},{"recordType",type},{"record",QJsonDocument::fromJson(bytes).object()}});}
bool unwrap(QByteArrayView bytes,const char *type,QByteArray *out){if(!out||bytes.isEmpty()||bytes.size()>128*1024*1024+1024)return false;const auto o=QJsonDocument::fromJson(bytes.toByteArray()).object();if(!R::keys(o,{"schemaVersion","recordType","record"})||o["schemaVersion"]!=QJsonValue(o["record"].toObject()["schemaVersion"]==QJsonValue(2)?2:1)||o["recordType"]!=QJsonValue(type)||!o["record"].isObject()||R::encode(o)!=bytes.toByteArray())return false;*out=R::encode(o["record"].toObject());return true;}
bool fail(QString *error){if(error)*error=QStringLiteral("原始观测计时检查点或冻结边界备份无效");return false;}
}
PackageParticipantDescriptor ObservationMonoHeadPackageCodec::descriptor(){return {"alarm.observationMonoHeads","alarm",1,{"alarm.recoveryObservationStreams","alarm.rules","alarm.runtimeStates","alarm.observationMonoBoundaries"},{PackageCoverage::FullBackup},44};}
QByteArray ObservationMonoHeadPackageCodec::encode(const alarm::ObservationMonoCheckpoint &c){return wrap("observationMonoHead",alarm::encodeObservationMonoCheckpoint(c));}
bool ObservationMonoHeadPackageCodec::decode(QByteArrayView bytes,ProjectPackageImportMode mode,std::optional<alarm::ObservationMonoCheckpoint> *out,QString *error){QByteArray raw;alarm::ObservationMonoCheckpoint c;if(!out||!unwrap(bytes,"observationMonoHead",&raw)||!alarm::decodeObservationMonoCheckpoint(raw,&c))return fail(error);if(mode==ProjectPackageImportMode::BackupRestore)*out=std::move(c);else out->reset();if(error)error->clear();return true;}
PackageParticipantDescriptor ObservationMonoBoundaryPackageCodec::descriptor(){return {"alarm.observationMonoBoundaries","alarm",1,{"alarm.recoveryObservationStreams","alarm.rules"},{PackageCoverage::FullBackup},44};}
QByteArray ObservationMonoBoundaryPackageCodec::encode(const alarm::ObservationMonoBoundary &b){return wrap("observationMonoBoundary",alarm::encodeObservationMonoBoundary(b));}
bool ObservationMonoBoundaryPackageCodec::decode(QByteArrayView bytes,ProjectPackageImportMode mode,std::optional<alarm::ObservationMonoBoundary> *out,QString *error){QByteArray raw;alarm::ObservationMonoBoundary b;if(!out||!unwrap(bytes,"observationMonoBoundary",&raw)||!alarm::decodeObservationMonoBoundary(raw,&b))return fail(error);if(mode==ProjectPackageImportMode::BackupRestore)*out=std::move(b);else out->reset();if(error)error->clear();return true;}
}
