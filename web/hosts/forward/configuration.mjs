import {configurationResult} from '../../features/common/configuration-results.mjs';

export function forwardConfigurationResult({modified, revision}) {
  return configurationResult(modified ? 'buffered' : 'draftPersisted', {revision});
}

export async function saveForwardConfiguration(client, {text, expectedRevision}) {
  // Keep the full DTO, including extensions this editor does not interpret.
  const project = JSON.parse(text);
  const snapshot = await client.saveDraft(expectedRevision, project);
  return {snapshot, result: configurationResult('draftPersisted', {revision: snapshot.draftRevision,
    message: `草稿 ${snapshot.draftRevision} 已保存，尚未应用。`})};
}
