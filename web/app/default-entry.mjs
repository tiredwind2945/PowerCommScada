import {quickSetupWorkspace} from './business-context.mjs';
import {createScadaRequester} from '../shared/http/scada-http.mjs';
export async function defaultWorkspace(registry, context, business, transport) {
  const setup = quickSetupWorkspace(registry, context, business);
  const ops = context?.workspaces?.find(item => item.id === 'ops' && item.entryPath === '/ops');
  if (!setup || !ops) return setup;
  try {
    const body = await createScadaRequester(transport)('/api/v1/projects?limit=2');
    if (body.schemaVersion === '1' && body.projects?.length === 1 && !body.nextAfterProjectId && body.projects[0].activeRevisionId)
      return ops;
  } catch (error) {if(error.status === 401) throw error;}
  return setup;
}
