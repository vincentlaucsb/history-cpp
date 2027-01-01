import { createServer } from 'node:http';
import { readFile } from 'node:fs/promises';
import { join } from 'node:path';
import { createRequire } from 'node:module';
import assert from 'node:assert/strict';
const { chromium } = createRequire(import.meta.url)('playwright-core');
const requests = [];
const server = createServer(async (req, res) => {
  if (req.url === '/') return res.end('<!doctype html><title>External ZIP consumer</title>');
  if (!['/index.mjs', '/runtime.mjs', '/engine.mjs'].includes(req.url))
    return res.writeHead(404).end();
  requests.push(req.url);
  res.setHeader('Content-Type', 'text/javascript');
  res.end(await readFile(join(process.argv[2], req.url.slice(1))));
});
await new Promise((r) => server.listen(0, '127.0.0.1', r));
let browser;
try {
  browser = await chromium.launch({ channel: process.env.BROWSER_CHANNEL || 'chrome' });
  const page = await browser.newPage();
  await page.goto('http://127.0.0.1:' + server.address().port);
  await page.evaluate(async () => {
    window.pkg = await import('/index.mjs');
  });
  await page.context().setOffline(true);
  const result = await page.evaluate(async () => {
    const { HistoryContext, ZipStorage, keepLast } = window.pkg;
    const files = new Map();
    const filesystem = {
      async read(p) {
        await new Promise((r) => setTimeout(r, 1));
        return files.get(p)?.slice();
      },
      async write(p, b) {
        files.set(p, b.slice());
      },
      async rename(a, b) {
        if (files.has(b)) throw Error('exists');
        files.set(b, files.get(a));
        files.delete(a);
      },
      async remove(p) {
        files.delete(p);
      },
    };
    const options = {
      filesystem,
      storage: new ZipStorage(),
      retention: keepLast(3),
      trackRenames: false,
    };
    const history = new HistoryContext(options);
    const path = 'a.csv';
    await Promise.all([history.save(path, '185'), history.update(path, (s) => s + '0')]);
    await history.dispose();
    const again = new HistoryContext(options);
    const doc = await again.open(path);
    await doc.restore(1, true);
    const result = [
      new TextDecoder().decode(files.get(path)),
      (await doc.list()).map((r) => r.origin),
    ];
    await again.dispose();
    return result;
  });
  assert.deepEqual(result, ['185', ['local', 'local', 'restore']]);
  assert.equal(requests.length, 3);
  console.log('Chrome offline reopen and restore passed');
} finally {
  await browser?.close();
  server.close();
}
