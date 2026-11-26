// Production assets are owned by the auxiliary module; previews reuse them.
const files=import.meta.glob(['./assets/*','./assets/equipment/*.svg'],{eager:true,query:'?url',import:'default'});
export const auxiliaryAsset=name=>files[`./assets/${name}`]||'';
