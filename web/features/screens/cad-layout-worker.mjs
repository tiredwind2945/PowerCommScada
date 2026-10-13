import {listCadDxfLayers, parseCadDxf} from './cad-layout.mjs';

const maxFileBytes = 80 * 1024 * 1024;
let source = '';

self.onmessage = async event => {
  const {requestId, command, file, options} = event.data || {};
  try {
    let result;
    if (command === 'load') {
      source = '';
      if (!file || typeof file.text !== 'function' || !Number.isFinite(file.size) || file.size > maxFileBytes)
        throw new Error('DXF 文件不能超过 80 MiB。');
      const text = await file.text();
      result = listCadDxfLayers(text);
      source = text;
    } else if (command === 'parse') {
      if (!source) throw new Error('请先读取 ASCII DXF 文件。');
      result = parseCadDxf(source, options || {});
    } else throw new Error('未知 CAD 读取请求。');
    self.postMessage({requestId, ok: true, result});
  } catch (error) {
    self.postMessage({requestId, ok: false, error: {
      message: error?.message || 'CAD 文件读取失败。', code: error?.code,
      details: Array.isArray(error?.details) ? error.details : []
    }});
  }
};
