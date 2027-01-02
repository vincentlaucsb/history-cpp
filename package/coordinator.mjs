import { Engine } from './runtime.mjs';

const utf8 = new TextEncoder();
const decode = new TextDecoder('utf-8', { fatal: true, ignoreBOM: true });
const copy = (value) => (typeof value === 'string' ? utf8.encode(value) : new Uint8Array(value));
const equal = (a, b) =>
  a === b ||
  (a?.length === b?.length && (a?.equals ? a.equals(b) : a?.every((x, i) => b[i] === x)));
const fail = (message, code = 'storage') => {
  throw Object.assign(Error(message), { code });
};
const conflict = () => fail('File changed while saving. Refresh and try again.', 'conflict');
const abort = (signal) => {
  if (signal?.aborted) fail('Save cancelled', 'cancelled');
};
const tails = new Map();
const names = { live: '', backup: '.bak', staged: '.next', previous: '.old' };

export function keepLast(count) {
  if (!Number.isInteger(count) || count < 1 || count > 4096)
    throw RangeError('Retention must be 1–4096');
  return count;
}
import { nodeHost } from './host.mjs';
import { catalog } from './engine.mjs';

export class Coordinator {
  engine = new Engine();
  constructor({
    filesystem,
    database,
    directory,
    retention = 30,
    trackRenames = catalog,
    strict = false,
  } = {}) {
    if (!catalog && trackRenames) fail('Portable ZIP keys are fixed paths');
    if (catalog ? directory !== undefined : database !== undefined) fail('Invalid backend option');
    if (!filesystem) {
      filesystem = nodeHost();
      this.paths = filesystem.path;
    }
    if (database === '' || directory === '') fail('Empty history location');
    this.database = database && this.paths ? this.paths.resolve(database) : database;
    this.directory = directory ?? '.history';
    this.trackRenames = trackRenames;
    if (strict && (!filesystem.lock || !filesystem.replace || !filesystem.create))
      fail('Strict saves require locking, conditional replace and exclusive create');
    this.fs = filesystem;
    this.keep = keepLast(retention);
  }
  normalize(path) {
    if (typeof path !== 'string' || !path || path.includes('\0')) fail('Invalid path');
    if (this.paths) path = this.paths.resolve(path);
    else if (path.includes('\\') || path.split('/').some((x) => !x || x === '.' || x === '..'))
      fail('Expected a normalized relative path');
    if (path.split(/[\\/]/).includes('.history') || path.includes('.history-'))
      fail('Cannot track history artifacts', 'incompatible');
    return path;
  }
  location(path) {
    const p = this.paths;
    const i = path.lastIndexOf('/');
    const store = p
      ? catalog
        ? (this.database ?? p.join(p.dirname(path), '.history', 'history.db'))
        : p.resolve(p.dirname(path), this.directory, p.basename(path) + '.zip')
      : catalog
        ? (this.database ?? path.slice(0, i + 1) + '.history/history.db')
        : path.slice(0, i + 1) + this.directory + '/' + path.slice(i + 1) + '.zip';
    if (path === store || path.startsWith(store + '.') || path.startsWith(store + '-'))
      fail('Storage path collision', 'incompatible');
    return store;
  }
  call(path, op, image, extra) {
    if (image?.length === 0) fail('Empty history file', 'corrupt');
    return this.engine.call(op, image, { path: this.normalize(path), ...extra });
  }
  async dispose() {
    this.engine.stop();
  }
  async run(path, fn) {
    const key = this.location(path);
    const pending = (tails.get(key) ?? Promise.resolve())
      .catch(() => {})
      .then(() => {
        if (this.engine.closed) fail('History context disposed');
        return this.fs.lock ? this.fs.lock(this.paths ? key : path, fn) : fn();
      });
    tails.set(key, pending);
    try {
      return await pending;
    } finally {
      if (tails.get(key) === pending) tails.delete(key);
    }
  }
  async relink(previous, path, confirmed) {
    if (!catalog || confirmed !== true) fail('Confirm SQLite relink', 'declined');
    previous = this.normalize(previous);
    path = this.normalize(path);
    return this.run(path, async () => {
      const store = this.location(path),
        old = await this.fs.read(store);
      if (!old || !(await this.fs.read(path))) fail('Missing file or catalog');
      const moved = await this.call(path, 'move', old, { previous });
      await this.put(store, moved, old);
    });
  }
  // Only copy a verified archive on explicit request. Preserve the original.
  async importArchive(path, source, confirmed) {
    if (catalog || confirmed !== true) fail('Confirm ZIP import', 'declined');
    path = this.normalize(path);
    return this.run(path, async () => {
      const archive = this.location(path);
      if ((await this.inspect(path)).length) fail('Existing history requires review', 'review');
      const bytes = await this.fs.read(source);
      if (!bytes) fail('Missing original archive');
      await this.call(path, 'verify', bytes);
      await this.put(archive, bytes);
    });
  }
  async inspect(path) {
    path = this.normalize(path);
    const archive = this.location(path),
      results = [];
    for (const [source, suffix] of Object.entries(names)) {
      const value = await this.fs.read(archive + suffix);
      if (value === undefined) continue;
      let valid = true;
      try {
        await this.call(path, 'verify', value);
      } catch {
        valid = false;
      }
      results.push({ source, size: value.length, valid });
    }
    return results;
  }
  async image(path, source) {
    path = this.normalize(path);
    const archive = this.location(path);
    if (source !== undefined) {
      if (!Object.hasOwn(names, source)) fail('Invalid recovery source');
      return this.fs.read(archive + names[source]);
    }
    const live = await this.fs.read(archive);
    if (live !== undefined) {
      try {
        await this.call(path, 'list', live);
        return live;
      } catch (e) {
        if (!(await this.fs.read(archive + '.bak'))) throw e;
      }
    }
    return (await this.fs.read(archive + '.bak')) ?? (await this.fs.read(archive + '.old'));
  }
  async list(path, source) {
    const image = await this.image(path, source);
    return image === undefined ? [] : this.call(path, 'list', image);
  }
  async read(path, id, source) {
    const image = await this.image(path, source);
    if (image === undefined || !Number.isSafeInteger(id) || id < 1) fail('Missing revision');
    return this.call(path, 'read', image, { id });
  }
  async recover(path, source, confirmed) {
    path = this.normalize(path);
    if (confirmed !== true) fail('Recovery requires confirmation');
    return this.run(path, async () => {
      const archive = this.location(path);
      const image = await this.image(path, source);
      if (!image) fail('Missing candidate');
      await this.call(path, 'verify', image);
      const current = await this.fs.read(archive);
      if (!equal(current, image)) {
        if (current) await this.put(archive + '.rejected-' + Date.now(), current);
        await this.put(archive, image, current);
      }
      for (const suffix of ['.next', '.old']) {
        const file = archive + suffix,
          bytes = await this.fs.read(file);
        if (bytes) await this.fs.rename(file, file + '.review-' + Date.now());
      }
    });
  }
  async put(path, bytes, before, working = false) {
    const fs = this.fs;
    if (!equal(await fs.read(path), before)) conflict();
    if (before === undefined && fs.create) await fs.create(path, bytes);
    else if (working && fs.replaceWorking) await fs.replaceWorking(path, before, bytes);
    else if (fs.replace) await fs.replace(path, before, bytes);
    else await fs.write(path, bytes);
    if (!equal(await fs.read(path), bytes)) fail('Verification failed for ' + path, 'uncertain');
  }
  async stage(path, old, input, origin) {
    const archive = this.location(path);
    const ext = path.match(/\.[a-zA-Z0-9]{1,11}$/)?.[0] ?? '.bin';
    const image = await this.call(path, 'append', old, { input, origin, ext, keep: this.keep });
    await this.call(path, 'verify', image);
    if (!equal(await this.fs.read(archive), old)) conflict();
    if (old) await this.put(archive + '.bak', old, await this.fs.read(archive + '.bak'));
    await this.put(archive + '.next', image);
    return { archive, image, old };
  }
  async install({ archive, image, old }, path) {
    const fs = this.fs,
      next = archive + '.next',
      previous = archive + '.old';
    if (!equal(await fs.read(next), image) || !equal(await fs.read(archive), old)) conflict();
    if (catalog && this.paths && this.trackRenames) {
      const identity = await fs.identity(path);
      if (identity) {
        const identified = await this.call(path, 'identify', image, { identity });
        await this.put(next, identified, image);
        image = identified;
      }
    }
    if (fs.publishArchive) {
      await fs.publishArchive(next, archive, old);
      if (!equal(await fs.read(archive), image)) fail('Archive publication uncertain', 'uncertain');
    } else if (fs.replace) {
      await this.put(archive, image, old);
      await fs.remove(next);
    } else {
      if (old) await fs.rename(archive, previous);
      try {
        await fs.rename(next, archive);
      } catch (e) {
        if (old && (await fs.read(archive)) === undefined) await fs.rename(previous, archive);
        throw e;
      }
      if (!equal(await fs.read(archive), image)) fail('Archive publication uncertain', 'uncertain');
      if (old) await fs.remove(previous);
    }
    return image;
  }
  async baseline(path) {
    const fs = this.fs,
      archive = this.location(path);
    if (catalog && ((await fs.read(archive + '-wal')) || (await fs.read(archive + '-journal'))))
      fail('Close the database and checkpoint it before importing', 'busy');
    const before = await fs.read(path);
    let old = await fs.read(archive);
    if (
      (await fs.read(archive + '.next')) ||
      (await fs.read(archive + '.old')) ||
      (!old && (await fs.read(archive + '.bak')))
    )
      fail('Interrupted history write. Inspect recovery candidates before saving.', 'review');
    if (old && before && catalog && this.paths && this.trackRenames) {
      const identity = await fs.identity(path);
      const previous =
        identity && (await this.call(path, 'candidate', old, { identity, input: before }));
      if (previous) {
        if (
          (await fs.identity(previous)) !== undefined ||
          (await fs.identity(path)) !== identity ||
          !equal(await fs.read(path), before)
        )
          fail('Ambiguous move', 'review');
        const moved = await this.call(path, 'move', old, { previous });
        await this.put(archive, moved, old);
        old = moved;
      }
    }
    let same = false;
    if (old) {
      const rows = await this.call(path, 'verify', old);
      if (before && rows.at(-1)?.size === before.length)
        same = equal(before, await this.call(path, 'read', old, { id: rows.at(-1).id }));
    }
    if (!equal(await fs.read(path), before)) conflict();
    if (before === undefined || same) return { before, old };
    const stage = await this.stage(path, old, before, old ? 2 : 0);
    return { before, old: await this.install(stage, path) };
  }
  async write(path, make, opts = {}, bound, origin = 1) {
    path = this.normalize(path);
    return this.run(path, async () => {
      abort(opts.signal);
      if (bound?.archive && !equal(await this.fs.read(this.location(path)), bound.archive))
        conflict();
      const { before, old } = await this.baseline(path);
      if (bound && !equal(bound.bytes, before)) conflict();
      if (opts.protectMissing && before === undefined && old)
        fail('Month missing. Wait for sync or restore it in File history.', 'review');
      const input = make(before);
      if (input === undefined) return { saved: false };
      if (input && typeof input.then === 'function') fail('Transforms must be synchronous');
      const desired = copy(input);
      if (equal(before, desired)) return { saved: false };
      abort(opts.signal);
      const stage = await this.stage(path, old, desired, origin);
      let attempted = false;
      try {
        abort(opts.signal);
        if (
          !equal(await this.fs.read(path), before) ||
          !equal(await this.fs.read(stage.archive), old)
        )
          conflict();
        abort(opts.signal);
        attempted = true;
        await this.put(path, desired, before, true);
      } catch (e) {
        let disk;
        try {
          disk = await this.fs.read(path);
        } catch {
          fail('Save outcome unknown. Inspect the working file.', 'uncertain');
        }
        if (!attempted || !equal(disk, desired)) {
          if (!attempted || equal(disk, before) || e.code === 'conflict') {
            const temp = stage.archive + '.next';
            if (equal(await this.fs.read(temp), stage.image)) await this.fs.remove(temp);
            throw e;
          }
          fail('Save outcome unknown. Inspect the working file.', 'uncertain');
        }
      }
      if (bound) bound.bytes = desired;
      try {
        await this.install(stage, path);
        return { saved: true };
      } catch (e) {
        return { saved: true, attention: 'File saved. History needs attention. ' + String(e) };
      }
    });
  }
  async preview(path, id, source = 'live') {
    path = this.normalize(path);
    return this.run(path, async () => {
      const bytes = await this.fs.read(path);
      const image = await this.image(path, source);
      if (!image || !Number.isSafeInteger(id) || id < 1) fail('Missing revision');
      const data = await this.call(path, 'read', image, { id });
      if (!equal(await this.fs.read(path), bytes)) conflict();
      const bound = { bytes, archive: image };
      return {
        data: copy(data),
        missing: bytes === undefined,
        restore: async (confirmed) => {
          if (confirmed !== true || source !== 'live')
            fail('Confirm restore from a committed archive');
          return this.write(path, () => data, {}, bound, 3);
        },
      };
    });
  }
  async open(path) {
    path = this.normalize(path);
    const state = await this.run(path, () => this.baseline(path));
    const bound = { bytes: state.before };
    return {
      save: (data, options) => {
        const b = copy(data);
        return this.write(path, () => b, options, bound);
      },
      list: () => this.list(path),
      read: (id) => this.read(path, id),
      restore: async (id, confirmed) => {
        if (confirmed === undefined) return this.read(path, id);
        if (confirmed !== true) fail('Restore requires confirmation');
        const b = await this.read(path, id);
        return this.write(path, () => b, {}, bound, 3);
      },
    };
  }
  save(path, data, opts) {
    const b = copy(data);
    return this.write(path, () => b, opts);
  }
  update(path, fn, opts) {
    return this.write(
      path,
      (b) => fn(b === undefined ? undefined : opts?.binary ? copy(b) : decode.decode(b)),
      opts,
    );
  }
  async restore(path, id, confirmed) {
    if (confirmed !== true) fail('Restore requires confirmation');
    return (await this.open(path)).restore(id, true);
  }
}
