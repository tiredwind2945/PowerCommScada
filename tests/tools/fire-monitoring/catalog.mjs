// Reference names and RTU numbers are retained; all runtime parameters below
// are explicitly confined to the isolated loopback simulator.
import reference from '../../../config/examples/fire-monitoring/huaian-reference.json' with {type:'json'};
export function catalog(){
  if(reference.purpose!=='simulation'||reference.readOnly!==true)throw Error('Fire fixture must remain read-only simulation');
  const points=reference.points.map(source=>({
    sourcePointId:'rtu-'+source.rtu,name:source.name,type:'single_point',unit:'',
    ioa:reference.simulation.ioaBase+source.rtu,typeId:reference.simulation.typeId,
    equipmentCode:'rtu-'+source.rtu,equipmentName:source.rtu===118?'海湾消防主机':source.name.split('##').slice(1).join('##'),
    category:'fire',propertyCode:source.role,role:source.role,
    channelId:'fire-104',nodeId:'fire-monitor-node',value:source.role==='online',
    activeValue:true,sourceRow:source.row,sourceRtu:source.rtu,
  }));
  return {schemaVersion:1,scenarioProfile:'fire-monitoring',purpose:'simulation',readOnly:true,
    name:'怀安变消防只读 IEC104 参考点表验证（本机模拟）',projectId:'default-project',nodeId:'fire-monitor-node',
    modules:{fire:'消防'},source:reference.source,simulation:reference.simulation,
    updateIntervalMs:100,devices:points.map(p=>({id:p.equipmentCode,module:'fire',name:p.equipmentName,role:p.role})),points};
}
