import { Coordinator } from './coordinator.mjs';
import type { Data, SaveOptions, BoundDocument, Outcome } from './index.mjs';

export { keepLast } from './coordinator.mjs';

export class Context extends Coordinator {}
let instance: Context | undefined;
function defaults(): Context {
  return (instance ??= new Context());
}
export async function open(path: string): Promise<BoundDocument> {
  return defaults().open(path);
}
export async function save(path: string, contents: Data, options?: SaveOptions): Promise<Outcome> {
  return defaults().save(path, contents, options);
}
