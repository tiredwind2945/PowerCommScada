import {validateCadPlan} from './cad-layout.mjs';
const object = value => value && typeof value === 'object' && !Array.isArray(value);
const exact = (value, fields) => object(value) && Object.keys(value).length === fields.length && fields.every(key => Object.hasOwn(value,key));
const id = value => typeof value === 'string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
export const isPdfOutlineBackground = background => !!background?.plan.layers.some(layer=>layer.name==='pdf:wall');
export function validateCadBackground(value) {
  if (!exact(value,['schemaVersion','sourceFileId','sourceSha256','sourceName','stationId','areaId','unitsConfirmed','transform','plan'])) return ['CAD 底图字段不完整或含未知字段。'];
  const errors=[];
  if(value.schemaVersion!==1 || !id(value.sourceFileId) || !id(value.stationId) || value.areaId!==''&&!id(value.areaId)
      || typeof value.sourceSha256!=='string' || !/^[a-f0-9]{64}$/.test(value.sourceSha256)
      || typeof value.sourceName!=='string' || !value.sourceName.trim() || value.sourceName.length>256 || value.unitsConfirmed!==true) errors.push('CAD 来源、位置或单位确认无效。');
  const t=value.transform;
  if(!exact(t,['scale','offsetX','offsetY']) || !Number.isFinite(t.scale) || t.scale<=0 || t.scale>1e12
      || !Number.isFinite(t.offsetX) || Math.abs(t.offsetX)>1e15 || !Number.isFinite(t.offsetY) || Math.abs(t.offsetY)>1e15) errors.push('CAD 比例或原点无效。');
  return [...errors,...validateCadPlan(value.plan)];
}
export const cadToScene = (point,t) => ({x:point[0]*t.scale+t.offsetX,y:t.offsetY-point[1]*t.scale});
export const sceneToCad = (point,t) => [(point.x-t.offsetX)/t.scale,(t.offsetY-point.y)/t.scale];
export function fitCadTransform(bounds,width=1600,height=1000,padding=48) {
  const spanX=bounds[2]-bounds[0],spanY=bounds[3]-bounds[1];
  const scale=Math.min((width-2*padding)/Math.max(spanX,1e-12),(height-2*padding)/Math.max(spanY,1e-12));
  return {scale,offsetX:(width-spanX*scale)/2-bounds[0]*scale,offsetY:(height-spanY*scale)/2+bounds[3]*scale};
}
export function refitCadScene(scene,transform) {
  const next=structuredClone(scene),old=scene.cadBackground.transform;
  // All elements are overlays; preserve their CAD anchor, size and identity.
  for(const element of next.elements){Object.assign(element,cadToScene(sceneToCad(element,old),transform));}
  next.cadBackground.transform=transform;
  return next;
}
