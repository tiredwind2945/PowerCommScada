import test from 'node:test';
import assert from 'node:assert/strict';
import {mountOwnedScadaSurface} from '../hosts/scada/lifecycle.mjs';

class Element {
  constructor(ownerDocument) {this.ownerDocument=ownerDocument;this.children=[];this.parentNode=null;this.innerHTML='';}
  replaceChildren(...children) {
    for(const child of this.children)child.parentNode=null;
    this.children=children;
    for(const child of children)child.parentNode=this;
  }
  remove() {if(this.parentNode){const parent=this.parentNode;parent.replaceChildren(...parent.children.filter(child=>child!==this));}}
}
function harness() {
  const document={createElement(){return new Element(document);}};
  const host=new Element(document), jobs=[],mounted=[],guards=new Set();
  const props={workspace:'engineering',session:{user:{userId:'engineer'}},context:{registerNavigationGuard(fn){guards.add(fn);return()=>guards.delete(fn);}}};
  const setup=()=>mountOwnedScadaSurface({host,template:'<select id="project-select"></select>',getProps:()=>props,
    schedule:fn=>jobs.push(fn),createViews:surface=>({surface}),mountController:input=>{
      const controller={input,active:true,disposed:false,canNavigate:()=>true,deactivate(){this.active=false;},dispose(){this.disposed=true;}};
      mounted.push(controller);return controller;
    }});
  const flush=()=>{while(jobs.length)jobs.shift()();};
  return {host,jobs,mounted,guards,setup,flush};
}

test('StrictMode setup-cleanup-setup before queued mount leaves the second surface and mounts once',()=>{
  const app=harness();
  const cleanupFirst=app.setup(),first=app.host.children[0];
  cleanupFirst();
  const cleanupSecond=app.setup(),second=app.host.children[0];
  app.flush();
  assert.notEqual(first,second);assert.equal(app.host.children[0],second);
  assert.match(second.innerHTML,/id="project-select"/);
  assert.equal(app.mounted.length,1);assert.equal(app.mounted[0].input.container,second);
  assert.equal(app.mounted[0].input.views.surface,second);assert.equal(app.guards.size,1);
  cleanupSecond();app.flush();assert.equal(app.mounted[0].disposed,true);assert.equal(app.host.children.length,0);assert.equal(app.guards.size,0);
});

test('workspace navigation forwards the original resume action to the controller',()=>{
  const app=harness(),cleanup=app.setup();app.flush();
  const retry=()=>{};let received;
  app.mounted[0].canNavigate=(...args)=>{received=args;return false;};
  assert.equal([...app.guards][0]('/diagnostics',retry),false);
  assert.deepEqual(received,['/diagnostics',retry]);
  cleanup();app.flush();
});

test('deferred cleanup of an already mounted effect cannot clear the newer effect surface',()=>{
  const app=harness(),cleanupFirst=app.setup();app.flush();
  const first=app.mounted[0];assert.equal(first.active,true);
  cleanupFirst();assert.equal(first.active,false);assert.equal(app.guards.size,0);
  const cleanupSecond=app.setup(),secondSurface=app.host.children[0];
  app.flush();
  assert.equal(first.disposed,true);assert.equal(app.mounted.length,2);
  assert.equal(app.host.children[0],secondSurface);assert.match(secondSurface.innerHTML,/project-select/);
  assert.equal(app.mounted[1].disposed,false);assert.equal(app.guards.size,1);
  cleanupSecond();cleanupSecond();app.flush();assert.equal(app.host.children.length,0);assert.equal(app.guards.size,0);
});

test('a superseded setup cannot create business roots even if its deferred mount runs first',()=>{
  const app=harness(),cleanupFirst=app.setup();
  const cleanupSecond=app.setup(),current=app.host.children[0];
  app.flush();assert.equal(app.mounted.length,1);assert.equal(app.mounted[0].input.container,current);
  cleanupFirst();app.flush();assert.equal(app.host.children[0],current);assert.equal(app.mounted[0].disposed,false);
  cleanupSecond();app.flush();assert.equal(app.mounted[0].disposed,true);
});
