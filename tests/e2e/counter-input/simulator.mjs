// Minimal test peer, not a product protocol implementation or forwarding output.
// Only STARTDT/TESTFR, general interrogation, acknowledgements and TI15/37 input.
import fs from 'node:fs';
import net from 'node:net';
import assert from 'node:assert/strict';
const [manifestFile,scenarioFile]=process.argv.slice(2),manifest=JSON.parse(fs.readFileSync(manifestFile));
assert.equal(manifest.scenarioProfile,'counter-input');assert.equal(manifest.readOnly,true);
assert.equal(manifest.channels.length,1);assert.ok(manifest.points.every(p=>[15,37].includes(p.typeId)));
const clients=new Set(),limit=12,modulo=32768;
const cp56=()=>{const date=new Date(Date.now()-manifest.sourceTimeOffsetMillis),bytes=Buffer.alloc(7);bytes.writeUInt16LE(date.getUTCSeconds()*1000+date.getUTCMilliseconds());bytes[2]=date.getUTCMinutes();bytes[3]=date.getUTCHours();bytes[4]=date.getUTCDate()|((date.getUTCDay()||7)<<5);bytes[5]=date.getUTCMonth()+1;bytes[6]=date.getUTCFullYear()%100;return bytes;};
function asdu(client,type,body,cause=3){
  if(!client.started||(client.sent-client.ack+modulo)%modulo>=limit)return;
  const header=Buffer.from([type,1,cause,0,1,0]),frame=Buffer.alloc(6+header.length+body.length);frame[0]=0x68;frame[1]=frame.length-2;frame.writeUInt16LE(client.sent*2,2);frame.writeUInt16LE(client.received*2,4);header.copy(frame,6);body.copy(frame,12);
  if(client.socket.writableLength>65536){console.error('SIMULATOR_BACKPRESSURE');client.socket.destroy();return;}
  client.socket.write(frame);client.sent=(client.sent+1)%modulo;
}
function observations(client){
  const scenario=JSON.parse(fs.readFileSync(scenarioFile));
  for(const p of manifest.points){
    const value=scenario.overrides?.[p.sourcePointId]??p.value,bits=scenario.qualityOverrides?.[p.sourcePointId]??0;
    assert.ok(Number.isInteger(value)&&value>=-2147483648&&value<=2147483647);assert.ok(Number.isInteger(bits)&&bits>=0&&bits<=255);
    const body=Buffer.alloc(8+(p.typeId===37?7:0));body.writeUIntLE(p.ioa,0,3);body.writeInt32LE(value,3);body[7]=bits;if(p.typeId===37)cp56().copy(body,8);asdu(client,p.typeId,body);
  }
}
const server=net.createServer(socket=>{
  if(clients.size>=4){socket.destroy();return;}
  const client={socket,started:false,sent:0,ack:0,received:0,buffer:Buffer.alloc(0)};clients.add(client);
  socket.on('close',()=>clients.delete(client));socket.on('error',()=>socket.destroy());
  socket.on('data',bytes=>{
    client.buffer=Buffer.concat([client.buffer,bytes]);if(client.buffer.length>4096){socket.destroy();return;}
    while(client.buffer.length>=6){
      const size=client.buffer[1]+2;if(client.buffer[0]!==0x68||size<6||size>255){socket.destroy();return;}if(client.buffer.length<size)return;
      const frame=client.buffer.subarray(0,size);client.buffer=client.buffer.subarray(size);
      if(frame[2]===7){client.started=true;socket.write(Buffer.from([0x68,4,0x0b,0,0,0]));observations(client);}
      else if(frame[2]===0x43)socket.write(Buffer.from([0x68,4,0x83,0,0,0]));
      else if(frame[2]===0x13){client.started=false;socket.write(Buffer.from([0x68,4,0x23,0,0,0]));}
      else if((frame[2]&1)===0){
        const sent=frame.readUInt16LE(2)>>1;if(sent!==client.received){socket.destroy();return;}client.received=(sent+1)%modulo;client.ack=frame.readUInt16LE(4)>>1;
        const ack=Buffer.from([0x68,4,1,0,0,0]);ack.writeUInt16LE(client.received*2,4);socket.write(ack);
        if(frame[6]===100){const body=frame.subarray(12);asdu(client,100,body,7);observations(client);asdu(client,100,body,10);}
        else{console.error('UNEXPECTED_CONTROL',frame[6]);socket.destroy();}
      }else if(frame[2]===1)client.ack=frame.readUInt16LE(4)>>1;
    }
  });
});
const timer=setInterval(()=>{for(const client of clients)observations(client);},manifest.updateIntervalMs);
server.listen(manifest.channels[0].port,'127.0.0.1',()=>console.log('READY'));
const stop=()=>{clearInterval(timer);for(const client of clients)client.socket.destroy();server.close();};process.on('SIGTERM',stop);process.on('SIGINT',stop);
