// Vite resolves the exact assets used by the standalone prototype.
const files=import.meta.glob('../../prototypes/aux-control-review/assets/*',{eager:true,query:'?url',import:'default'});
export const prototypeAsset=name=>files[`../../prototypes/aux-control-review/assets/${name}`]||'';
