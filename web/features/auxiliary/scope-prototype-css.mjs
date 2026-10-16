// Share the original styles without copying a second design or leaking generic
// prototype selectors into login, engineering, diagnostics or graphic screens.
export function scopeAuxiliaryPrototype(){return {
  postcssPlugin:'powercomm-scope-auxiliary-prototype',
  Once(root){
    root.walkRules(rule=>{
      const source=rule.source?.input?.file?.replaceAll('\\','/')||'';
      if(!source.includes('/prototypes/aux-control-review/'))return;
      if(rule.parent?.type==='atrule'&&/keyframes$/i.test(rule.parent.name))return;
      rule.selectors=rule.selectors.map(selector=>{
        const scoped=selector.replace(/:root|(?<![\w-])(?:html|body)(?![\w-])|#app\b/g,'.aux-app').replace(/\.aux-app\s+\.aux-app/g,'.aux-app');
        return scoped.startsWith('.aux-app')?scoped:`.aux-app ${scoped}`;
      });
    });
  }
};}
