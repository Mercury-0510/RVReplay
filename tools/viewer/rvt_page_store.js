'use strict';

function openRvtPageDatabase(signal) {
    return new Promise(resolve => {
        let request;
        try {
            request = indexedDB.open('riscv-sim-rvt-pages', 1);
        } catch {
            resolve(null);
            return;
        }

        let pending = true;
        function finish(database) {
            if (!pending) {
                database?.close();
                return;
            }
            pending = false;
            signal?.removeEventListener('abort', useMemory);
            resolve(database);
        }

        function useMemory() { finish(null); }

        request.onupgradeneeded = () => request.result.createObjectStore('pages');
        request.onsuccess = () => finish(request.result);
        request.onerror = request.onblocked = useMemory;
        if (signal?.aborted) useMemory();
        else signal?.addEventListener('abort', useMemory, {once: true});
    });
}

async function createRvtPageStore({signal} = {}) {
    signal?.throwIfAborted();
    const database = await openRvtPageDatabase(signal);
    const session = crypto.randomUUID?.() ?? crypto.getRandomValues(new Uint32Array(4)).join('-');
    const fallback = new Map();
    const io = new AbortController();
    let writable = Boolean(database);
    let cleanup;

    function requestPage(mode, action) {
        return new Promise((resolve, reject) => {
            const transaction = database.transaction('pages', mode);
            const request = action(transaction.objectStore('pages'));
            transaction.oncomplete = () => resolve(request.result);
            transaction.onabort = () => reject(transaction.error ?? new Error('RVT 缓存操作已中止'));
        });
    }

    async function transcode(blob, GzipStream, resultType) {
        const stream = blob.stream().pipeThrough(new GzipStream('gzip'), {signal: io.signal});
        try {
            return await new Response(stream)[resultType]();
        } catch (error) {
            io.signal.throwIfAborted();
            throw error;
        }
    }

    async function write(id, bytes) {
        io.signal.throwIfAborted();
        const compressed = await transcode(new Blob([bytes]), CompressionStream, 'blob');
        io.signal.throwIfAborted();
        if (writable) {
            try {
                await requestPage('readwrite', pages => pages.put(compressed, [session, id]));
                io.signal.throwIfAborted();
                return;
            } catch {
                io.signal.throwIfAborted();
                writable = false;
            }
        }
        fallback.set(id, compressed);
    }

    async function read(id) {
        io.signal.throwIfAborted();
        let compressed = fallback.get(id);
        if (!compressed && database) {
            compressed = await requestPage('readonly', pages => pages.get([session, id]));
        }
        io.signal.throwIfAborted();
        if (!compressed) throw new Error('RVT 回放缓存页缺失');
        const buffer = await transcode(compressed, DecompressionStream, 'arrayBuffer');
        io.signal.throwIfAborted();
        return new Uint8Array(buffer);
    }

    function pageHidden(event) {
        if (!event.persisted) void close();
    }

    function close() {
        if (cleanup) return cleanup;
        io.abort();
        fallback.clear();
        signal?.removeEventListener('abort', close);
        globalThis.removeEventListener?.('pagehide', pageHidden);
        cleanup = (async () => {
            if (!database) return;
            try {
                await requestPage('readwrite', pages =>
                    pages.delete(IDBKeyRange.bound([session, 0], [session, Number.MAX_SAFE_INTEGER])));
            } catch {
                // A browser can close IndexedDB before pagehide cleanup finishes.
            } finally {
                database.close();
            }
        })();
        return cleanup;
    }

    if (signal?.aborted) {
        await close();
        signal.throwIfAborted();
    }
    signal?.addEventListener('abort', close, {once: true});
    globalThis.addEventListener?.('pagehide', pageHidden);
    return {write, read, close};
}
