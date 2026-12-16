// Number the original option list so filtering never changes a choice's label.
export const optionNumbers=(rows,key=row=>row.id)=>new Map(rows.map((row,index)=>[key(row),index+1]));
export const numberedOption=(number,name,fallback='点位名称不可用')=>`${number?number+' · ':''}${name?.trim()||fallback}`;
