// Resolve builtins only on Node. A host adapter never touches process or disk.
export function nodeHost() {
  const load = globalThis.process?.getBuiltinModule;
  if (!load)
    throw Object.assign(Error('A filesystem adapter is required outside Node 22+'), {
      code: 'unavailable',
    });
  const fs = load('fs/promises'),
    path = load('path');
  const conflict = () => {
    throw Object.assign(Error('File changed'), { code: 'conflict' });
  };
  const read = async (name) => {
    try {
      if (!(await fs.lstat(name)).isFile()) throw Error('Not a regular file: ' + name);
      return await fs.readFile(name);
    } catch (e) {
      if (e.code !== 'ENOENT') throw e;
    }
  };
  async function publish(name, before, value) {
    await fs.mkdir(path.dirname(name), { recursive: true });
    const tmp = name + '.history-' + globalThis.crypto.randomUUID() + '.tmp';
    await fs.writeFile(tmp, value, { flag: 'wx', flush: true });
    try {
      if (!(await read(tmp)).equals(value)) conflict();
      if (before === undefined) await fs.link(tmp, name);
      else {
        if (!(await read(name))?.equals(before)) conflict();
        await fs.rename(tmp, name);
      }
    } finally {
      await fs.unlink(tmp).catch((e) => {
        if (e.code !== 'ENOENT') throw e;
      });
    }
  }
  return {
    async identity(file) {
      try {
        const st = await fs.lstat(file, { bigint: true });
        if (!st.isFile() || st.nlink !== 1n || !st.ino) return '';
        return [st.dev, st.ino, st.birthtimeNs].join('/');
      } catch (e) {
        if (e.code !== 'ENOENT') throw e;
      }
    },
    path,
    read,
    write: fs.writeFile,
    remove: fs.unlink,
    rename: fs.rename,
    create: (p, b) => publish(p, undefined, b),
    replace: publish,
    async lock(store, work) {
      const folder = path.dirname(store),
        lock = store + '.lock';
      await fs.mkdir(folder, { recursive: true });
      if ((await fs.lstat(folder)).isSymbolicLink()) throw Error('Unexpected history symlink');
      for (let i = 0; ; i++) {
        try {
          await fs.mkdir(lock);
          break;
        } catch (e) {
          if (e.code !== 'EEXIST' || i === 500) throw e;
          await new Promise((resolve) => setTimeout(resolve, 10));
        }
      }
      try {
        return await work();
      } finally {
        await fs.rmdir(lock);
      }
    },
  };
}
