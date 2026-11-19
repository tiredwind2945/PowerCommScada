import test from 'node:test';
import assert from 'node:assert/strict';
import {webcrypto,createHash} from 'node:crypto';
import {randomUuid,sha256Hex} from '../shared/crypto/browser-crypto.mjs';

test('HTTP browser uses secure random values and produces the same SHA-256', async () => {
  const previous=Object.getOwnPropertyDescriptor(globalThis,'crypto');
  try {
    Object.defineProperty(globalThis,'crypto',{configurable:true,value:{getRandomValues:a=>webcrypto.getRandomValues(a)}});
    assert.match(randomUuid(),/^[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$/);
    for (const value of ['', 'abc', '采集通道', 'a'.repeat(4097)]) {
      const bytes=new TextEncoder().encode(value);
      assert.equal(await sha256Hex(bytes),createHash('sha256').update(bytes).digest('hex'));
    }
    Object.defineProperty(globalThis,'crypto',{configurable:true,value:{}});
    assert.throws(()=>randomUuid(),/安全随机数/);
  } finally { if(previous) Object.defineProperty(globalThis,'crypto',previous); else delete globalThis.crypto; }
});
