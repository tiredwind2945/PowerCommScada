import {ipValid} from '../../shared/validation/host.mjs';

// Increment only a complete IPv4 literal. IPv6 and overflow have no suggestion.
export function nextIpv4(value){
  if(!ipValid(value)||value.includes(':'))return '';
  const parts=value.split('.').map(Number);
  for(let i=3;i>=0;i--){if(parts[i]<255){parts[i]++;return parts.join('.');}parts[i]=0;}
  return '';
}

// A suggestion may follow its source until the user edits it. Existing manual
// addresses remain untouched even when a previous row is edited again.
export function updateBatchIp(rows,id,value,{manual=true}={}){
  const index=rows.findIndex(row=>row.id===id);
  if(index<0)return rows;
  const next=rows.slice(),row=rows[index];
  next[index]={...row,ip:value,...(manual?{autoFrom:null}:{})};
  for(let i=index+1;i<rows.length;i++){
    const previous=next[i-1],following=rows[i];
    if(following.autoFrom!==previous.id&&(i!==index+1||following.ip))break;
    const suggested=nextIpv4(previous.ip);
    next[i]={...following,ip:suggested,autoFrom:previous.id};
  }
  return next;
}
