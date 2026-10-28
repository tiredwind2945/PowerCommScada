// Presentation filter only: all requests still use the central authorized API.
export function equipmentControlTargets(targets=[],equipmentId=''){
  return equipmentId?targets.filter(target=>target.equipmentId===equipmentId):targets;
}
