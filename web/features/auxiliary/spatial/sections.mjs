import {sectionForModule} from '../v2/navigation.mjs';
import {spatialSceneForModule} from '../../equipment/auxiliary-spatial.mjs';

const tabs={environment:'三维环境',monitoring:'三维监测',fire:'三维消防',security:'三维安防',lighting:'三维照明',water:'三维泵房'};
export const spatialTabLabel=kind=>tabs[kind];
export function spatialEnabled(kind,modules){
  return !!spatialSceneForModule(kind)&&modules.some(id=>id!=='general'&&sectionForModule(id)===kind);
}
