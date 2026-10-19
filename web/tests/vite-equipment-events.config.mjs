import {readFile} from 'node:fs/promises';
import config from '../vite.config.mjs';

// AuxiliaryView loads the same declared CSS URL as the embedded Qt resource.
// Serve the production build at that URL without copying artifacts into source.
export default {...config,plugins:[...config.plugins,{
  name:'equipment-events-fixture-css',
  configureServer(server){
    server.middlewares.use('/assets/channel-ui.css',async(_request,response)=>{
      try{const css=await readFile(new URL('../dist/channels/channel-ui.css',import.meta.url));response.setHeader('Content-Type','text/css');response.setHeader('Cache-Control','no-store');response.end(css);}
      catch{response.statusCode=404;response.end('Run npm run build before this isolated fixture.');}
    });
  },
}]};
