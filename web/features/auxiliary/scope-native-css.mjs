// Contain the native business surface without affecting other workspaces.
export function scopeAuxiliaryStyles(){return {
  postcssPlugin:'powercomm-scope-auxiliary-native',
  Once(root){
    root.walkRules(rule=>{
      // Vite's CSS URL imports retain ?url in the PostCSS source identifier.
      // Adapter rules refer to the real inner #app, not the prototype root.
      const source=(rule.source?.input?.file?.replaceAll('\\','/')||'').replace(/[?#].*$/,'');
      if(['/v2/frame.css','/v2/connected.css','/v2/live-surface.css'].some(path=>source.endsWith(path)))return;
      const cards=/\/features\/auxiliary\/device-cards\/(?:card-styles|device-visuals)\.css$/.test(source);
      if(!source.includes('/features/auxiliary/native/')&&!source.includes('/features/auxiliary/v2/')&&!cards)return;
      if(rule.parent?.type==='atrule'&&/keyframes$/i.test(rule.parent.name))return;
      rule.selectors=rule.selectors.map(selector=>{
        const scoped=selector.replace(/:root|(?<![\w-])(?:html|body)(?![\w-])|#app\b/g,'.aux-app').replace(/\.aux-app\s+\.aux-app/g,'.aux-app');
        if(cards)return scoped.startsWith('.aux-app')?scoped.replace(/^\.aux-app/,'.aux-app.aux-native'):`.aux-app.aux-native[data-theme] ${scoped}`;
        return scoped.startsWith('.aux-app')?scoped:`.aux-app ${scoped}`;
      });
    });
  }
};}
