import create from './vault.mjs';
import {indexed} from './host.mjs';
const ready = Promise.all([create(),indexed('workouts-demo')]);
self.onmessage = async ({data:{id,op,arg}}) => {
  const [module,{host}] = await ready;
  const value = await module.run(host,op,arg);
  self.postMessage({id,value,heap:module.heap()});
};
