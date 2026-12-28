import overview from './overview/scene.json';
import environment from './environment/scene.json';
import fire from './fire/scene.json';
import lighting from './lighting/scene.json';
import monitoring from './monitoring/scene.json';
import security from './security/scene.json';
import water from './water/scene.json';
import stationUrl from './overview/Scene.glb?url';
import environmentUrl from './environment/Scene.glb?url';
import fireUrl from './fire/Scene.glb?url';
import lightingUrl from './lighting/Scene.glb?url';
import monitoringUrl from './monitoring/Scene.glb?url';
import securityUrl from './security/Scene.glb?url';
import waterUrl from './water/Scene.glb?url';

// Imports resolve to local URLs. Only the mounted scene fetches its model.
export const scenes={
  overview:{manifest:overview,url:stationUrl},
  environment:{manifest:environment,url:environmentUrl},
  fire:{manifest:fire,url:fireUrl},
  lighting:{manifest:lighting,url:lightingUrl},
  monitoring:{manifest:monitoring,url:monitoringUrl},
  security:{manifest:security,url:securityUrl},
  water:{manifest:water,url:waterUrl},
};
