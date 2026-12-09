// Builds the package off the main thread and streams the zip to the download service worker.
// The structure follows nfsmw-nx-installer by StevensND (GPL-3.0).
import { listIsoFiles } from './lib/iso.js';
import { createPackage, identifyGame, releasePath, sha256 } from './lib/installer.js';
import { setLanguage, t } from './lib/i18n.js';

const log = (text) => postMessage({ type: 'log', text });
const progress = (fraction) => postMessage({ type: 'progress', fraction });

async function fetchBytes(url) {
  const response = await fetch(url);
  if (!response.ok) {
    throw new Error(t('downloadFailed', { url, status: response.status }));
  }
  return new Uint8Array(await response.arrayBuffer());
}

// A release file, checked against the SHA-256 the manifest lists for it.
async function fetchChecked(file, hash) {
  const bytes = await fetchBytes(releasePath(file, hash));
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
  port.onmessage = ({ data }) => {
    if (data.type === 'pull') {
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

async function gameFiles(data) {
  return data.kind === 'iso'
    ? await listIsoFiles(data.file)
    : data.entries.map(({ path, file }) => ({
        path,
        size: file.size,
        read: async (offset, length) => new Uint8Array(await file.slice(offset, offset + length).arrayBuffer()),
      }));
}

self.onmessage = async ({ data }) => {
  setLanguage(data.lang);
  const sink = portSink(data.port);
  try {
    log(t('readingFiles'));
    const files = await gameFiles(data);
    const manifest = await (await fetch('./release/manifest.json', { cache: 'no-cache' })).json();
    const { build, xexHash } = await identifyGame(files, manifest);
    if (!build) {
      throw new Error(t('notSupported', { hash: xexHash }));
    }
    log(t('downloadingBuild', { edition: build.edition }));
    const archive = await fetchChecked(build.zip, build.zip_sha256);
    let shaders = null;
    if (manifest.shaders) {
      log(t('downloadingShaders'));
      shaders = await fetchChecked(manifest.shaders.file, manifest.shaders.sha256);
    }
    const result = await createPackage(files, { manifest, archive, shaders }, sink, log, progress,
      (size) => postMessage({ type: 'size', size }), { update: Boolean(data.update) });
    postMessage({ type: 'done', result });
  } catch (error) {
    const message = error.message || String(error);
    sink.fail(message);
    postMessage({ type: 'error', message });
  }
};
