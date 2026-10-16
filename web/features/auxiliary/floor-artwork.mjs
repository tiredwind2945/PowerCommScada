import firstFloor from '../../prototypes/aux-control-review/assets/station-floor-1.svg?raw';
import secondFloor from '../../prototypes/aux-control-review/assets/station-floor-2.svg?raw';
import {floorBackgroundKey,floorElementsFromSvg} from './floor-geometry.mjs';
import {prototypeAsset} from './native-assets.mjs';

const artwork=new Map([firstFloor,secondFloor].map((svg,index)=>[
  floorBackgroundKey({width:960,height:560,background:'#ffffff',elements:floorElementsFromSvg(svg),resources:[]}),
  {src:prototypeAsset(`station-floor-${index+1}.svg`),label:`控制楼 · ${index===0?'一层':'二层'}`,badge:`F${index+1}`,scope:`floor${index+1}`,tabLabel:`控制楼 ${index+1}F`}
]));
export const floorArtwork=entry=>artwork.get(entry?.backgroundKey)||null;
