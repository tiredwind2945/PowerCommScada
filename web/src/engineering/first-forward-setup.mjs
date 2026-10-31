// A new service's first forward project stays in setup until a collection
// draft has actually been generated. Existing published projects remain free
// to use normal navigation, and failed forwarding saves can be recovered.
export function firstForwardSetupIncomplete({business, project, generated}) {
  return business === 'forward' && !!project && project.status === 'pending_activation'
    && !project.activeRevisionId && generated !== true;
}
