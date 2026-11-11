/** One React effect owns one business surface, including StrictMode replays. */
export function mountOwnedScadaSurface({host, template, getProps, createViews, mountController,
  onMounted = () => {}, onUnmounted = () => {}, schedule = queueMicrotask}) {
  const surface = host.ownerDocument.createElement('div');
  surface.className = 'scada-native-surface';
  surface.innerHTML = template;
  host.replaceChildren(surface);
  let active = true;
  let mounted;
  let unregister;
  schedule(() => {
    // A superseded effect cannot attach roots to a new effect's DOM.
    if (!active || surface.parentNode !== host) return;
    const props = getProps();
    const views = createViews(surface);
    mounted = mountController({container: surface, views, ...props});
    unregister = props.context?.registerNavigationGuard?.((path, retry) => mounted.canNavigate(path, retry));
    onMounted(mounted);
  });
  return () => {
    if (!active) return;
    active = false;
    unregister?.();
    mounted?.deactivate?.();
    onUnmounted(mounted);
    schedule(() => {
      // Deferred nested-root cleanup may run after another setup has replaced
      // the host. It may only remove its own (possibly detached) surface.
      try { mounted?.dispose(); }
      finally { surface.replaceChildren(); surface.remove(); }
    });
  };
}
