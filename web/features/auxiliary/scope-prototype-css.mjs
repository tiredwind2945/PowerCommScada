// Share the original styles without copying a second design or leaking generic
// prototype selectors into login, engineering, diagnostics or graphic screens.
export function scopeAuxiliaryPrototype(){return {
  postcssPlugin:'powercomm-scope-auxiliary-prototype',
  Once(root){
    root.walkRules(rule=>{
      const source=rule.source?.input?.file?.replaceAll('\\','/')||'';
      const cards=/\/prototypes\/aux-device-cards-review\/(?:card-styles|device-visuals)\.css$/.test(source);
      if(!source.includes('/prototypes/aux-control-review/')&&!cards)return;
      if(rule.parent?.type==='atrule'&&/keyframes$/i.test(rule.parent.name))return;
      rule.selectors=rule.selectors.map(selector=>{
        const scoped=selector.replace(/:root|(?<![\w-])(?:html|body)(?![\w-])|#app\b/g,'.aux-app').replace(/\.aux-app\s+\.aux-app/g,'.aux-app');
        if(cards)return scoped.startsWith('.aux-app')?scoped.replace(/^\.aux-app/,'.aux-app.aux-native'):`.aux-app.aux-native[data-theme] ${scoped}`;
        return scoped.startsWith('.aux-app')?scoped:`.aux-app ${scoped}`;
      });
    });
  }
};}
