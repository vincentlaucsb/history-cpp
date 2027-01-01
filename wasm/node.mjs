import assert from 'node:assert/strict';
import {mkdtemp,readFile,writeFile,rename,access,unlink,rm} from 'node:fs/promises';
import {execFileSync} from 'node:child_process';
import {tmpdir} from 'node:os';
import {join,resolve} from 'node:path';
import {pathToFileURL} from 'node:url';
import {envelope,recover} from './host.mjs';
const create = (await import(pathToFileURL(resolve(process.argv[2])))).default;
let module = await create(), token = '0';
const map = new Map();
const host = envelope(async req => {
  await new Promise(r => setTimeout(r,4));
  if (req.key) return {token,value:map.get(req.key)};
  if (req.expected !== token) return {ok:false,conflict:true};
  for (const k of req.deletes) map.delete(k);
  for (const [k,v] of Object.entries(req.puts)) map.set(k,v);
  token = String(BigInt(token)+1n);
  return {};
});
const run = (op,arg) => module.run(host,op,arg);
assert.equal(Buffer.from(module.vectorHash()).toString('hex'),'99aa06d3014798d86001c324468d497f');
const dir=await mkdtemp(join(tmpdir(),'vault-'));
const file=join(dir,'workouts.csv');
const vault={
  exists:k=>access(join(dir,k)).then(()=>true,()=>false),
  createExclusive:(k,v)=>writeFile(join(dir,k),v,{flag:'wx'}).then(()=>true,e=>{if(e.code==='EEXIST')return false;throw e;})
};
try {
  if (process.argv[3]) {
    const native=resolve(process.argv[3]);
    execFileSync(native,['write',dir]);
    for(const key of ['catalog','p2']) map.set(key,await readFile(join(dir,key)));
    assert.deepEqual(Buffer.from(await run('restore','1')),Buffer.from([49,56,53,0,255]));
    await run('commit',Buffer.from([49,56,53,48,0,255]));
    for(const [key,v] of map) await writeFile(join(dir,key),v);
    execFileSync(native,['read',dir]);
    map.clear(); token='0';
    console.log('Native to WASM to native passed');
  }
  const a=Buffer.from([49,56,53,0,255]), b=Buffer.from('1850');
  await writeFile(file,a);
  let tick=false;
  const mutable = Buffer.from(a);
  const save=run('commit',mutable);
  mutable.fill(0);
  setTimeout(()=>tick=true,0);
  const first=await save;
  assert(tick);
  const last=await run('commit',b);
  await rename(file,join(dir,'renamed.csv'));
  module=await create();
  assert.deepEqual(Buffer.from(await run('restore',first)),a);
  const bytes=await run('restore',last);
  assert.deepEqual(Buffer.from(bytes),b);
  assert.equal(await recover(vault,bytes,false),false);
  assert(!await vault.exists('workouts.csv'));
  assert(await recover(vault,bytes,true));
  assert(!await recover(vault,a,true));
  assert.deepEqual(await readFile(file),b);
  await unlink(file);
  assert((await run('cancel',1)).error!==undefined);
  assert.deepEqual(await run('list'),[first,last]);
  assert.equal(await run('prune',1),true);
  assert.deepEqual(await run('list'),[last]);
  assert.deepEqual(Buffer.from(await run('restore',last)),b);
  const rejected=envelope(()=>Promise.reject(Error('offline')));
  assert((await module.run(rejected,'list',null)).error!==undefined);
  const race=await Promise.all([run('commit',a),run('commit',b)]);
  assert.equal(race.filter(x=>x.error!==undefined).length,1);
  assert(!await vault.exists('workouts.csv'));
  assert.deepEqual(await readFile(join(dir,'renamed.csv')),a);
  const large = new Uint8Array(20_000_000).fill(7);
  const grown = await run('commit',large);
  assert.deepEqual(await run('restore',grown),large);
  assert.deepEqual(Buffer.from(bytes),b);
  console.log('Node mock vault passed. Heap bytes',module.heap());
}finally{await rm(dir,{recursive:true,force:true});}
