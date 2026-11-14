import test from 'node:test';
import assert from 'node:assert/strict';
import {ipValid,ipInputAllowed,hostValid} from '../shared/validation/host.mjs';
test('装置地址只接受完整 IPv4 或 IPv6，保留转发主机名支持',()=>{
 for(const value of ['0.0.0.0','192.168.1.2','255.255.255.255','::1','2001:db8::1','fe80::1%eth0','::ffff:192.0.2.1'])assert.equal(ipValid(value),true,value);
 for(const value of ['', '中文', '192.168.1.中文','256.1.1.1','01.1.1.1','192.168.1','192.168.1.2:2404','192.168.1.2 ', 'http://192.168.1.2','host.example','2001:::1','::%中文'])assert.equal(ipValid(value),false,value);
 assert.equal(hostValid('host.example'),true);
});
test('允许逐步编辑和清空，拒绝整段中文或混合粘贴，不从中提取另一个地址',()=>{
 for(const value of ['', '192.', '192.168.','2001:','fe80::1%eth'])assert.equal(ipInputAllowed(value),true,value);
 for(const value of ['中文','192.168.1.2中文','中文192.168.1.2','192.168.1.2\n',' 192.168.1.2','http://192.168.1.2','g','::%中文','1'.repeat(129)])assert.equal(ipInputAllowed(value),false,value);
});
