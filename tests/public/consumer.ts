import {HistoryContext, ZipStorage, keepLast} from 'history-cpp';
import {adapter as obsidianAdapter} from './disk.ts';
const path = 'Workouts/2027-01.csv', contents = 'weight\r\n185', workout = '1850';
function appendWorkout(s:string|undefined,w:string){return (s??'')+'\r\n'+w;}
const history = new HistoryContext({
    filesystem: obsidianAdapter,
    storage: new ZipStorage(),
    retention: keepLast(30),
    trackRenames: false
});

await history.save(path, contents);

await history.update(path, contents => {
    return appendWorkout(contents, workout);
});

const doc = await history.open(path);
await doc.save(contents);

if(new TextDecoder().decode(await doc.read((await doc.list()).at(-1)!.id))!==contents)throw Error('round trip');
await history.dispose();
