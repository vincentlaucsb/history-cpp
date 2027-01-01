// All values crossing an await are copies, never views into a growable WASM heap.
export const envelope = fn => async request => {
  try { return { ok:true, ...await fn(request) }; }
  catch { return { ok:false }; }
};

export async function indexed(name) {
  const db = await new Promise((resolve,reject) => {
    const req = indexedDB.open(name,1);
    req.onupgradeneeded = () => req.result.createObjectStore('objects');
    req.onerror = () => reject(req.error);
    req.onsuccess = () => resolve(req.result);
  });
  const host = envelope(request => new Promise((resolve,reject) => {
    const write = request.expected !== undefined;
    const tx = db.transaction('objects',write ? 'readwrite' : 'readonly');
    const table = tx.objectStore('objects');
    let result;
    tx.oncomplete = () => resolve(result);
    tx.onabort = () => reject(tx.error);
    const state = table.get('$token');
    state.onsuccess = () => {
      const token = state.result ?? '0';
      if (!write) {
        const value = table.get(request.key);
        value.onsuccess = () => { result = {token,value:value.result}; };
      } else if (token !== request.expected) {
        result = {ok:false,conflict:true};
      } else {
        for (const key of request.deletes) table.delete(key);
        for (const [key,value] of Object.entries(request.puts)) table.put(value,key);
        table.put(String(BigInt(token)+1n),'$token');
        result = {};
      }
    };
  }));
  return {host, close:() => db.close()};
}

export async function recover(vault, bytes, confirmed) {
  if (!confirmed || await vault.exists('workouts.csv')) return false;
  // Host must implement atomic create-if-absent even if the file races the check.
  return vault.createExclusive('workouts.csv',bytes);
}
