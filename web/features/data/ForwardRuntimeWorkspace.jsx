import React, {useEffect} from 'react';
import {DataBrowser} from './DataBrowser.jsx';
import {CurrentProjectState, useCurrentProject} from '../project/CurrentProject.jsx';

export function ForwardRuntimeWorkspace({context}) {
  const state = useCurrentProject(context);
  const project = state.project;
  useEffect(() => {if (project && project.projectId !== context.projectId) context.onProjectChanged?.(project.projectId);}, [project?.projectId, context.projectId]);
  if (state.loading || state.error || !project?.activeRevisionId) return <CurrentProjectState state={state} context={context}/>;
  return <DataBrowser key={`${project.projectId}:${project.activeRevisionId}`} context={{...context, projectId:project.projectId, projectName:project.name, activeRevisionId:project.activeRevisionId, singleProject:true}}/>;
}
