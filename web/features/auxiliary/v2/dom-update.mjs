// Native templates keep their nodes between point-value updates. React owns the
// contents of the location/picker hosts; never reconcile inside those portals.
const templateStyles=new WeakMap();
const keys=['id','data-dom-key','data-device','data-select-device','data-view','data-mode','data-action','data-point-action','data-change','data-input'];
function key(node){
  if(node.nodeType!==1)return '';
  for(const name of keys)if(node.hasAttribute(name))return name+':'+node.getAttribute(name);
  return '';
}
function compatible(current,next){return current.nodeType===next.nodeType&&current.nodeName===next.nodeName&&key(current)===key(next);}
const assetAttribute=node=>node.localName==='image'?'href':'src';
function materialize(node,resolveAsset){
  for(const image of [node,...node.querySelectorAll?.('[data-aux-asset]')||[]])if(image.nodeType===1&&image.hasAttribute('data-aux-asset'))image.setAttribute(assetAttribute(image),resolveAsset(image.getAttribute('data-aux-asset')));
}
function patchNode(current,next,resolveAsset){
  if(current.nodeType!==1){if(current.nodeValue!==next.nodeValue)current.nodeValue=next.nodeValue;return;}
  const asset=next.getAttribute('data-aux-asset'),assetChanged=asset!==current.getAttribute('data-aux-asset'),source=assetAttribute(current);
  for(const attr of [...current.attributes])if(attr.name!=='style'&&!(attr.name===source&&asset)&&!(current.nodeName==='DETAILS'&&attr.name==='open')&&!next.hasAttribute(attr.name))current.removeAttribute(attr.name);
  for(const attr of next.attributes)if(attr.name!=='style'&&current.getAttribute(attr.name)!==attr.value)current.setAttribute(attr.name,attr.value);
  const style=templateStyles.get(next);
  if(templateStyles.get(current)!==style){current.style.cssText=style||'';templateStyles.set(current,style);}
  if(asset&&assetChanged)current.setAttribute(source,resolveAsset(asset));
  if(current.hasAttribute('data-aux-spatial-root'))return;
  if(current.hasAttribute('data-aux-location-root')||current.hasAttribute('data-aux-location-controls')||current.hasAttribute('data-aux-location-alarms')||current.hasAttribute('data-aux-unlocated-root')||current.hasAttribute('data-aux-overview-root')||current.hasAttribute('data-aux-project-picker')||current.hasAttribute('data-aux-events-root')||current.hasAttribute('data-aux-linkage-root')||current.hasAttribute('data-aux-control-root')||current.hasAttribute('data-aux-lighting-root'))return;
  patchChildren(current,next,resolveAsset);
  // A focused input may contain an in-progress IME composition. Its input event
  // commits the filter; point updates must not overwrite the editor's value.
  const focused=current.getRootNode().activeElement===current;
  if(['INPUT','TEXTAREA','SELECT'].includes(current.nodeName)&&!focused&&current.value!==next.value)current.value=next.value;
  if(current.nodeName==='INPUT'&&current.checked!==next.checked)current.checked=next.checked;
}
function patchChildren(current,next,resolveAsset){
  let cursor=current.firstChild;
  for(const desired of [...next.childNodes]){
    let match=cursor;
    if(match&&!compatible(match,desired)){
      match=null;
      // Stable device/action keys allow filtering and reordering to keep the
      // same live button, row and animation rather than recycle another device.
      const wanted=key(desired);
      if(wanted)for(let candidate=cursor.nextSibling;candidate;candidate=candidate.nextSibling)if(compatible(candidate,desired)){match=candidate;break;}
    }
    if(match){if(match!==cursor)current.insertBefore(match,cursor);patchNode(match,desired,resolveAsset);cursor=match.nextSibling;}
    else {materialize(desired,resolveAsset);current.insertBefore(desired,cursor);}
  }
  while(cursor){const next=cursor.nextSibling;cursor.remove();cursor=next;}
}
export function writeAuxiliaryHTML(target,html,{patch=false,resolveAsset=name=>name}={}){
  const template=target.ownerDocument.createElement('template');template.innerHTML=html;
  // Keep the formal CSP: style attributes are removed before attachment and
  // applied through CSSOM. Remember template styles so layout-fit styles do not
  // get cleared on every data update.
  for(const node of template.content.querySelectorAll('[style]')){
    const style=node.getAttribute('style');node.removeAttribute('style');templateStyles.set(node,style);node.style.cssText=style;
  }
  // Production assets are embedded data URLs. Parse only their short names on
  // updates; resolve the multi-MiB station image once when its node is inserted.
  for(const node of template.content.querySelectorAll('[src^="aux-asset:"],image[href^="aux-asset:"]')){
    const source=assetAttribute(node),url=node.getAttribute(source);
    if(url?.startsWith('aux-asset:')){
      node.setAttribute('data-aux-asset',url.slice(10));node.removeAttribute(source);
    }
  }
  if(patch)patchChildren(target,template.content,resolveAsset);else {materialize(template.content,resolveAsset);target.replaceChildren(template.content);}
}
