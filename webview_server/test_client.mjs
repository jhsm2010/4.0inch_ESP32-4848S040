// 联调测试客户端：模拟面板连 WS 收帧，可注入一次点击验证触摸链路
// 用法: node test_client.mjs [ws地址] [点击x 点击y] [输出jpg]
import { WebSocket } from 'ws';
import fs from 'node:fs';
const url = process.argv[2] || 'ws://127.0.0.1:8099';
const tx = Number(process.argv[3]), ty = Number(process.argv[4]);
const out = process.argv[5] || 'test_frame.jpg';
const ws = new WebSocket(url);
let frames = 0, last = null, tapped = false;
ws.on('open', () => console.log('已连接', url));
ws.on('message', (data, isBinary) => {
  if (isBinary) {
    frames++; last = data;
    if (frames === 1 && !tapped && Number.isFinite(tx)) {
      tapped = true;
      setTimeout(() => {
        console.log(`点击 (${tx},${ty})`);
        ws.send(JSON.stringify({ t: 'd', x: tx, y: ty }));
        setTimeout(() => ws.send(JSON.stringify({ t: 'u', x: tx, y: ty })), 80);
      }, 500);
    }
  } else {
    console.log('文本:', data.toString().slice(0, 120));
  }
});
ws.on('error', (e) => { console.log('WS错误', e.message); process.exit(1); });
setTimeout(() => {
  if (last) { fs.writeFileSync(out, last); console.log(`共收 ${frames} 帧，末帧 → ${out}`); }
  else console.log('未收到帧');
  process.exit(0);
}, 6000);