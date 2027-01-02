import { adapter as obsidianAdapter } from './disk.ts';
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
const contents = '185', workout = '1850', path = 'Workouts/2027-01.csv';
function appendWorkout(s:string|undefined,w:string){return (s??'')+'\r\n'+w;}
import { save } from "@revision-history/zip";

await save("workouts.csv", contents);
import { open } from "@revision-history/zip";

const doc = await open("workouts.csv");
await doc.save(contents);

const revisions = await doc.list();
const previous = await doc.restore(revisions[0].id);
const data: Uint8Array = previous;
assert.equal(new TextDecoder().decode(data), contents);
assert.equal(revisions.length, 1);
await doc.save('1850');
assert.deepEqual(await doc.restore(revisions[0].id), data);
assert.equal(await readFile('workouts.csv','utf8'), '1850');
assert.equal((await doc.list()).length, 2);
assert.equal((await doc.restore(revisions[0].id,true)).saved,true);
import { Context, keepLast } from "@revision-history/zip";

const ctx = new Context({
    retention: keepLast(100),
    trackRenames: false
});

await ctx.save("workouts.csv", contents);

const history = new Context({
    filesystem: obsidianAdapter,
    retention: keepLast(30),
    trackRenames: false
});

await history.update(path, contents =>
    appendWorkout(contents, workout)
);
const month = await history.open(path);
await month.save(contents);
assert.equal(new TextDecoder().decode(await month.read((await month.list()).at(-1)!.id)), contents);
await Promise.all([history.dispose(),ctx.dispose()]);
assert.equal((await readFile(path,'utf8')),contents);
