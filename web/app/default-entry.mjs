import {quickSetupWorkspace} from './business-context.mjs';
import {createScadaRequester} from '../shared/http/scada-http.mjs';
import {createLocalForwardClient} from '../features/project/local-forward-client.mjs';
export async function defaultWorkspace(registry, context, business, transport, {localForward=false}={}) {
  const setup = quickSetupWorkspace(registry, context, business);
  const ops = context?.workspaces?.find(item => item.id === 'ops' && item.entryPath === '/ops');
  if (localForward) {
    if (business !== 'forward') throw Error('本机采集转发服务的业务配置无效。');
    if (setup) {
      const {configuration}=await createLocalForwardClient({fetchImpl:transport}).directory();
      if (ops && (configuration.channels.length || configuration.destinations.length)) return ops;
    }
    return setup;
  }
  if (!setup || !ops) return setup;
  try {
    const body = await createScadaRequester(transport)('/api/v1/projects?limit=2');
    if (body.schemaVersion === '1' && body.projects?.length === 1 && !body.nextAfterProjectId && body.projects[0].activeRevisionId)
      return ops;
  } catch (error) {if(error.status === 401) throw error;}
  return setup;
}
