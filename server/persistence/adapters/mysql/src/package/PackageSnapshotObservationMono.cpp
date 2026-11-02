#include "PackageSnapshotPrivate.h"
#include "../infrastructure/ObservationMonoPrivate.h"
#include "powercommscada/project/ObservationMonoPackageCodec.h"
namespace powercommscada::persistence::mysql::package_snapshot {
void captureObservationMono(Context &c){
 c.scan(observation_mono::selectBoundary+"ORDER BY boundary_id",[&](QSqlQuery &q){alarm::ObservationMonoBoundary b;require(observation_mono::boundaryRow(q,&b),"PACKAGE_SNAPSHOT_MONO_BOUNDARY_INVALID");c.write(project::ObservationMonoBoundaryPackageCodec::descriptor().participantId,project::ObservationMonoBoundaryPackageCodec::encode(b));});
 c.scan(observation_mono::selectHead+"ORDER BY stream_id",[&](QSqlQuery &q){alarm::ObservationMonoCheckpoint head;require(observation_mono::headRow(q,&head),"PACKAGE_SNAPSHOT_MONO_HEAD_INVALID");c.write(project::ObservationMonoHeadPackageCodec::descriptor().participantId,project::ObservationMonoHeadPackageCodec::encode(head));});
}
}
