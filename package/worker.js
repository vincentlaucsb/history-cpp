const ready = createZIP({
  wasmBinary: Uint8Array.from(atob('BASE64_PAYLOAD'), (c) => c.charCodeAt(0)),
});
self.onmessage = async ({ data: { id, job } }) => {
  try {
    const value = (await ready).processZip(job);
    if (typeof value === 'number') throw Error('ZIP rejected (' + value + ')');
    self.postMessage({ id, value }, value instanceof Uint8Array ? [value.buffer] : []);
  } catch (e) {
    self.postMessage({ id, error: String(e) });
  }
};
