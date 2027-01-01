import {createServer} from 'node:http';
import {readFile} from 'node:fs/promises';
import {join} from 'node:path';
import {createRequire} from 'node:module';
import assert from 'node:assert/strict';
const {chromium}=createRequire(import.meta.url)('playwright-core');
const server=createServer(async (req,res)=>{
  const name=req.url.slice(1)||'index.html';
  if (!['index.html','host.mjs','worker.mjs','vault.mjs','vault.wasm'].includes(name)) return res.writeHead(404).end();
  const file=name.startsWith('vault.') ? join(process.argv[2],name) : new URL(name,import.meta.url);
  res.setHeader('Content-Type',name.endsWith('wasm')?'application/wasm':name.endsWith('html')?'text/html':'text/javascript');
  res.end(await readFile(file));
});
await new Promise(r=>server.listen(0,'127.0.0.1',r));
let browser;
try {
  browser=await chromium.launch({channel:process.env.BROWSER_CHANNEL || 'chrome'});
  const page=await browser.newPage();
  page.on('pageerror',console.error);
  await page.goto('http://127.0.0.1:'+server.address().port);
  const ready=()=>page.waitForFunction(()=>document.querySelector('output').textContent.startsWith('['),null,{timeout:10000});
  await ready();
  const ids=await page.evaluate(async()=>[
    await run('commit',new Uint8Array([0,255,1])),
    await run('commit',new Uint8Array([2,3,0]))]);
  await page.reload();
  await ready();
  assert.deepEqual(await page.evaluate(()=>run('list')),ids);
  assert.deepEqual(await page.evaluate(async id=>[...await run('restore',id)],ids[0]),[0,255,1]);
  assert.equal(await page.evaluate(()=>run('prune',1)),true);
  await page.reload();
  await ready();
  assert.deepEqual(await page.evaluate(()=>run('list')),[ids[1]]);
  assert.deepEqual(await page.evaluate(async id=>[...await run('restore',id)],ids[1]),[2,3,0]);
  console.log('IndexedDB passed',browser.version(),'heap bytes',await page.evaluate(()=>window.heap));
}finally{await browser?.close();server.close();}
