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
    const pending = new Map();
    const fallback = new Map();
    const io = new AbortController();
    const maxPendingPages = 16;
    let writable = Boolean(database);
    let cleanup;
    let writes = Promise.resolve();

    function requestPage(mode, action) {
        return new Promise((resolve, reject) => {
            const transaction = database.transaction('pages', mode);
            const request = action(transaction.objectStore('pages'));
            transaction.oncomplete = () => resolve(request.result);
            transaction.onabort = () => reject(transaction.error ?? new Error('RVT 缓存操作已中止'));
        });
    }

    function queueWrite(id, bytes) {
        pending.set(id, bytes);
        writes = writes.then(async () => {
            if (io.signal.aborted || pending.get(id) !== bytes) return;
            if (!writable) {
                fallback.set(id, bytes);
                pending.delete(id);
                return;
            }
            try {
                await requestPage('readwrite', pages => pages.put(bytes, [session, id]));
            } catch {
                if (io.signal.aborted) return;
                writable = false;
                fallback.set(id, bytes);
            } finally {
                if (pending.get(id) === bytes) pending.delete(id);
            }
        });
    }

    async function write(id, bytes) {
        io.signal.throwIfAborted();
        if (!database || !writable) {
            fallback.set(id, bytes);
            return;
        }
        queueWrite(id, bytes);
        if (pending.size >= maxPendingPages) await writes;
    }

    async function read(id) {
        io.signal.throwIfAborted();
        const queued = pending.get(id);
        if (queued) return queued;
        const stored = fallback.get(id);
        if (stored) return stored;
        if (!database) throw new Error('RVT 回放缓存页缺失');
        const page = await requestPage('readonly', pages => pages.get([session, id]));
        io.signal.throwIfAborted();
        if (!page) throw new Error('RVT 回放缓存页缺失');
        return page instanceof Uint8Array ? page : new Uint8Array(page);
    }

    function pageHidden(event) {
        if (!event.persisted) void close();
    }

    function close() {
        if (cleanup) return cleanup;
        io.abort();
        pending.clear();
        fallback.clear();
        signal?.removeEventListener('abort', close);
        globalThis.removeEventListener?.('pagehide', pageHidden);
        cleanup = (async () => {
            await writes;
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
