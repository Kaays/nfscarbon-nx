// Builds the package off the main thread and streams the zip to the download service worker.
// The structure follows nfsmw-nx-installer by StevensND (GPL-3.0).
import { listIsoFiles } from './lib/iso.js';
import { chunkSources, createPackage, identifyGame, releasePath, sha256 } from './lib/installer.js';
import { formatSize, setLanguage, t } from './lib/i18n.js';

const log = (text) => postMessage({ type: 'log', text });
const progress = (fraction) => postMessage({ type: 'progress', fraction });

// Downloads a file, moving the progress bar and reporting the megabytes received.
async function fetchBytes(url, size = 0) {
  const response = await fetch(url);
  if (!response.ok) {
    throw new Error(t('downloadFailed', { url, status: response.status }));
  }
  const total = size || Number(response.headers.get('content-length')) || 0;
  if (!response.body || !total) {
    return new Uint8Array(await response.arrayBuffer());
  }
  const bytes = new Uint8Array(total);
  const reader = response.body.getReader();
  let done = 0;
  let shown = 0;
  for (;;) {
    const { value, done: finished } = await reader.read();
    if (finished) {
      break;
    }
    if (done + value.length > total) {
      throw new Error(t('downloadFailed', { url, status: 'size' }));
    }
    bytes.set(value, done);
    done += value.length;
    progress(done / total);
    if (done - shown >= 2 * 1024 * 1024 || done === total) {
      shown = done;
      postMessage({ type: 'status', text: t('downloaded', { done: formatSize(done), total: formatSize(total) }) });
    }
  }
  return done === total ? bytes : bytes.subarray(0, done);
}

// A release file, checked against the SHA-256 the manifest lists for it.
async function fetchChecked(file, hash, size) {
  const bytes = await fetchBytes(releasePath(file, hash), size);
  if ((await sha256(bytes)) !== hash) {
    throw new Error(t('buildMismatch', { file }));
  }
  return bytes;
}

// Sends every write as one chunk, and only when the download has asked for more ("pull").
function portSink(port) {
  let credits = 0;
  let cancelled = false;
  let waiting = null;
  let started = false;
  port.onmessage = ({ data }) => {
    if (data.type === 'pull') {
      if (!started) {
        started = true;
        postMessage({ type: 'started' });
      }
      credits++;
    } else if (data.type === 'cancel') {
      cancelled = true;
    }
    if (waiting) {
      const wake = waiting;
      waiting = null;
      wake();
    }
  };
  return {
    async write(bytes) {
      while (!credits) {
        if (cancelled) {
          throw new Error(t('cancelled'));
        }
        await new Promise((resolve) => (waiting = resolve));
      }
      if (cancelled) {
        throw new Error(t('cancelled'));
      }
      credits--;
      const copy = bytes.slice();
      port.postMessage({ type: 'chunk', buffer: copy.buffer }, [copy.buffer]);
    },
    async close() {
      port.postMessage({ type: 'end' });
    },
    fail(message) {
      port.postMessage({ type: 'error', message });
    },
  };
}

// The zip as a Blob: small parts (headers, the program, the shaders) as bytes, game file data as references to
// the chosen files, so nothing large is held in memory. Saved from a blob: address, which download manager
// extensions leave to the browser.
function blobSink() {
  const parts = [];
  return {
    async write(bytes) {
      parts.push(chunkSources.get(bytes) || bytes.slice());
    },
    async close() {
      postMessage({ type: 'blob', blob: new Blob(parts, { type: 'application/zip' }) });
    },
    fail() {},
  };
}

async function gameFiles(data) {
  return data.kind === 'iso'
    ? await listIsoFiles(data.file)
    : data.entries.map(({ path, file }) => ({
        path,
        size: file.size,
        read: async (offset, length) => new Uint8Array(await file.slice(offset, offset + length).arrayBuffer()),
        blob: (offset, length) => file.slice(offset, offset + length),
      }));
}

self.onmessage = async ({ data }) => {
  setLanguage(data.lang);
  const sink = data.mode === 'blob' ? blobSink() : portSink(data.port);
  try {
    log(t('readingFiles'));
    const files = await gameFiles(data);
    const manifest = await (await fetch('./release/manifest.json', { cache: 'no-cache' })).json();
    const { build, xexHash } = await identifyGame(files, manifest);
    if (!build) {
      throw new Error(t('notSupported', { hash: xexHash }));
    }
    log(t('downloadingBuild', { edition: build.edition }));
    const archive = await fetchChecked(build.zip, build.zip_sha256, build.zip_size);
    let shaders = null;
    if (manifest.shaders) {
      log(t('downloadingShaders'));
      shaders = await fetchChecked(manifest.shaders.file, manifest.shaders.sha256, manifest.shaders.size);
    }
    progress(0);
    const result = await createPackage(files, { manifest, archive, shaders }, sink, log, progress,
      (size) => postMessage({ type: 'size', size }), { update: Boolean(data.update) });
    postMessage({ type: 'done', result });
  } catch (error) {
    const message = error.message || String(error);
    sink.fail(message);
    postMessage({ type: 'error', message });
  }
};
