// Native modal shared by standalone and managed publication reviews.
let dialogSequence=0;

export function openPublicationReview(document,{title,intro,renderBody,cancelValue='cancel'}){
  const dialog=document.createElement('dialog');
  dialog.className='eg-dialog publication-impact-dialog';
  const id='publication-review-'+(++dialogSequence);
  const append=(tag,value,parent)=>{
    const node=document.createElement(tag);
    node.textContent=value;
    parent.append(node);
    return node;
  };

  const header=append('header','',dialog);
  header.className='eg-dialog-header';
  append('h2',title,header).id=id+'-title';
  dialog.setAttribute('aria-labelledby',id+'-title');

  const body=append('div','',dialog);
  body.className='eg-dialog-body';
  append('p',intro,body).id=id+'-intro';
  dialog.setAttribute('aria-describedby',id+'-intro');
  renderBody((tag,value,parent=body)=>append(tag,value,parent));

  const footer=append('form','',dialog);
  footer.method='dialog';
  footer.className='eg-dialog-footer';
  const cancel=append('button','返回编辑',footer);
  cancel.type='submit';cancel.value=cancelValue;cancel.className='eg-button';cancel.autofocus=true;
  const confirm=append('button','确认并生效',footer);
  confirm.type='submit';confirm.value='apply';confirm.className='eg-button primary';

  return new Promise((resolve,reject)=>{
    dialog.addEventListener('close',()=>{
      const accepted=dialog.returnValue==='apply';
      dialog.remove();
      resolve(accepted);
    },{once:true});
    // A dialog in the top layer still inherits styles from its DOM parent.
    const shell=document.activeElement?.closest('.pc-app-shell')||document.querySelector('.pc-app-shell');
    (shell||document.body).append(dialog);
    try{dialog.showModal();}catch(error){dialog.remove();reject(error);}
  });
}
