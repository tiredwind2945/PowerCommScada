// A data-only XML subset shared by the three importers. No original markup,
// resource URL or stylesheet is handed to an HTML/SVG document, even for preview.
export const maxLegacyBytes = 2 * 1024 * 1024;
function reject(reason) {throw new Error(reason);}

export function decodeLegacy(input) {
  const bytes = typeof input === 'string' ? new TextEncoder().encode(input) : new Uint8Array(input);
  if (!bytes.length || bytes.length > maxLegacyBytes) reject('旧图不能为空，且不能超过 2 MiB。');
  const prefix = new TextDecoder().decode(bytes.subarray(0,512));
  const declaration = /^\s*<\?xml\s+([^?]*)\?>/i.exec(prefix)?.[1] || '';
  const name = /\bencoding\s*=\s*["']([^"']+)["']/i.exec(declaration)?.[1]?.toLowerCase();
  if (name && !['utf-8','utf8','gb2312','gbk','gb18030'].includes(name)) reject('仅支持 UTF-8、GB2312、GBK 和 GB18030。');
  const encoding = name?.startsWith('gb') ? 'gb18030' : 'utf-8';
  let text;
  try {text = typeof input === 'string' ? input : new TextDecoder(encoding,{fatal:true}).decode(bytes);}
  catch {reject('旧图编码与声明不符，请检查文件编码。');}
  return {encoding,text:text.replace(/^\uFEFF/,'')};
}

const escapes = new Map([['amp','&'],['lt','<'],['gt','>'],['quot','"'],['apos',"'"]]);
function unescapeText(text) {
  return text.replace(/&(?:([A-Za-z]+|#\d{1,7}|#x[\da-fA-F]{1,6});)?/g,(_,name) => {
    if (escapes.has(name)) return escapes.get(name);
    if (name?.startsWith('#')) {
      const n = name.startsWith('#x') ? parseInt(name.slice(2),16) : Number(name.slice(1));
      if ([9,10,13].includes(n) || n >= 32 && n <= 0x10ffff && (n < 0xd800 || n > 0xdfff) && n !== 65534 && n !== 65535)
        return String.fromCodePoint(n);
    }
    reject('旧图含未识别的 XML 实体。');
  });
}

export function parseLegacyXml(text) {
  if (/[\u0000-\u0008\u000b\u000c\u000e-\u001f]/.test(text)) reject('旧图含无效控制字符。');
  const tag = /[A-Za-z_][\w.:-]{0,127}/y;
  const space = /[ \r\n\t]+/y;
  const attribute = /([A-Za-z_][\w.:-]{0,127})\s*=\s*(?:"([^"<]*)"|'([^'<]*)')/y;
  const doc = {children:[],text:''}, stack = [doc];
  let i = /^\s*<\?xml\s+[^?<>]{1,500}\?>/i.exec(text)?.[0].length || 0;
  let count = 0;
  const error = () => reject('旧图 XML 结构无效，位置 '+i+'。');
  function accept(re) {
    re.lastIndex = i;
    const match = re.exec(text);
    if (match) i = re.lastIndex;
    return match;
  }
  while (i < text.length) {
    const parent = stack.at(-1);
    if (text[i] !== '<') {
      const index = text.indexOf('<',i);
      const end = index === -1 ? text.length : index;
      const chunk = text.slice(i,end);
      if (chunk.includes(']]>') || parent === doc && chunk.trim()) error();
      if (chunk.trim()) parent.text += unescapeText(chunk);
      i = end;
      continue;
    }
    if (text.startsWith('<!--',i)) {
      const end = text.indexOf('--',i+4);
      if (end < 0 || text[end+2] !== '>') error();
      i = end+3;
      continue;
    }
    i++;
    if (text[i] === '!' || text[i] === '?') reject('不接受 DTD、实体声明、CDATA 或处理指令。');
    if (text[i] === '/') {
      i++;
      if (parent === doc || accept(tag)?.[0] !== parent.full) error();
      accept(space);
      if (text[i++] !== '>') error();
      stack.pop();
      continue;
    }
    const full = accept(tag)?.[0];
    if (!full || parent === doc && parent.children.length) error();
    if (++count > 40000 || stack.length > 32) reject('旧图最多 4 万个 XML 节点、32 层嵌套。');
    const name = full.split(':').at(-1), attrs = Object.create(null);
    if (/^(?:script|foreignObject|iframe|embed|object|animate\w*|set)$/i.test(name))
      reject('旧图包含脚本、动画或嵌入内容，已拒绝转换。');
    let total = 0;
    for (;;) {
      const gap = accept(space);
      if (text[i] === '/' || text[i] === '>') break;
      const field = gap && accept(attribute);
      if (!field || Object.hasOwn(attrs,field[1])) error();
      if (++total > 200) reject('单个节点的属性超过 200 项。');
      if (/(?:^|:)on[a-z]+$/i.test(field[1])) reject('旧图包含事件处理脚本，已拒绝转换。');
      attrs[field[1]] = unescapeText(field[2] ?? field[3]);
    }
    const node = {name,full,attrs,children:[],text:'',index:count};
    parent.children.push(node);
    if (text[i] === '/') i++;
    else stack.push(node);
    if (text[i++] !== '>') error();
  }
  if (stack.length !== 1 || doc.children.length !== 1) error();
  return doc.children[0];
}
