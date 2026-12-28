import {sha256} from '@noble/hashes/sha256';
import {bytesToHex} from '@noble/hashes/utils';
import {validateSiteGlb} from './site-glb.mjs';

export function inspect(bytes){
  validateSiteGlb(bytes);
  return bytesToHex(sha256(new Uint8Array(bytes)));
}
