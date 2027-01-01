import {readFile,writeFile,mkdir,rename,unlink} from 'node:fs/promises';
import {dirname} from 'node:path';
export const adapter={
 async read(p:string){try{return new Uint8Array(await readFile(p));}catch(e){if(e instanceof Error&&'code' in e&&e.code==='ENOENT')return undefined;throw e;}},
 async write(p:string,b:Uint8Array){await mkdir(dirname(p),{recursive:true});await writeFile(p,b);},
 async rename(a:string,b:string){await rename(a,b);},
 async remove(p:string){await unlink(p);}
};
