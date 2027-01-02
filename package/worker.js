const ready = createZIP({
  wasmBinary: Uint8Array.from(atob('BASE64_PAYLOAD'), (c) => c.charCodeAt(0)),
});
self.onmessage = async ({ data: { id, job } }) => {
  try {
    const value = (await ready).execute(job);
    if (typeof value === 'number')
      return self.postMessage({
        id,
        error: 'History operation rejected (' + value + ')',
        code: [
          'missing_store',
          'missing_object',
          'missing_file',
          'conflict',
          'busy',
          'format',
          'codec',
          'corrupt',
          'storage',
          'cancelled',
          'unavailable',
          'review',
          'limit',
          'incompatible',
          'uncertain',
          'declined',
        ][value],
      });
    self.postMessage({ id, value }, value instanceof Uint8Array ? [value.buffer] : []);
  } catch (e) {
    self.postMessage({ id, error: String(e) });
  }
};
