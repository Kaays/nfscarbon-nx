// Builds the nfscarbon-nx.zip package from the player's own game files: the Switch build of their edition,
// its settings, the shader pack (when the release has one) and, for a first installation, the game files.
// The structure follows nfsmw-nx-installer by StevensND (GPL-3.0).

import { ZipWriter, zipSize } from './zip.js';
import { extractFromZip, listZip } from './unzip.js';
import { t } from './i18n.js';

const CHUNK = 16 * 1024 * 1024;
export const ROOT = 'nfscarbon-nx';

function hex(bytes) {
  return [...new Uint8Array(bytes)].map((b) => b.toString(16).padStart(2, '0')).join('');
}

export async function sha1(bytes) {
  return hex(await crypto.subtle.digest('SHA-1', bytes));
}

export async function sha256(bytes) {
  return hex(await crypto.subtle.digest('SHA-256', bytes));
}

// The part of a game file each chunk was read from, for a sink that keeps references instead of bytes
// (blobSink in worker.js): the zip then holds 5 GB of game files without copying them into memory.
export const chunkSources = new WeakMap();

async function* chunksOf(file) {
  for (let offset = 0; offset < file.size; offset += CHUNK) {
    const length = Math.min(CHUNK, file.size - offset);
    const bytes = await file.read(offset, length);
    if (file.blob) {
      chunkSources.set(bytes, file.blob(offset, length));
    }
    yield bytes;
  }
}

// Files of the disc that do not belong to the game (dump tool leftovers).
function isGameFile(path) {
  return !path.startsWith('$') && !/\.(nfo|txt|db)$/i.test(path) && !/(^|\/)desktop\.ini$/i.test(path);
}

// Where a release file is downloaded from. Its SHA-256 is part of the address, so a copy kept by the browser is
// never mistaken for a newer version.
export function releasePath(file, hash) {
  return `./release/${file}?sha256=${hash}`;
}

// Checks that the files are a complete game and finds the edition from the SHA-1 of default.xex (every edition
// is a different program with its own build). executableOnly also accepts default.xex alone, to name the edition.
// Returns { xexHash, build (null when unknown), complete }.
export async function identifyGame(files, manifest, { executableOnly = false } = {}) {
  const xexFile = files.find((f) => f.path.toLowerCase() === 'default.xex');
  const complete = Boolean(xexFile) && files.some((f) => /^nfs\//i.test(f.path));
  if (!xexFile || (!complete && !executableOnly)) {
    const error = new Error(t('incomplete'));
    error.code = 'incomplete';
    throw error;
  }
  const xexHash = await sha1(await xexFile.read(0, xexFile.size));
  const build = manifest.builds.find((b) => b.xex_sha1 === xexHash) || null;
  return { xexHash, build, complete };
}

// files: [{ path, size, read(offset, length) }]
// release: { manifest, archive (the release zip of this edition), shaders (the shader pack zip, or null) }
// sink: { write(Uint8Array), close() } receiving the zip file
// onSize(bytes) is called with the exact size of the zip before the first byte is written.
// update: only the program, its settings and the shaders, for a folder that is already on the SD card.
export async function createPackage(files, release, sink, log = () => {}, progress = () => {}, onSize = () => {},
  { update = false } = {}) {
  const { xexHash, build } = await identifyGame(files, release.manifest);
  if (!build) {
    throw new Error(t('notSupported', { hash: xexHash }));
  }
  log(t('logEdition', { edition: build.edition }));
  if (update) {
    log(t('logUpdate'));
  }
  const nro = await extractFromZip(release.archive, 'nfscarbon.nro');
  const toml = await extractFromZip(release.archive, 'nfscarbon.toml');

  // The shader pack holds its own paths (shaders/...), copied as they are into the game folder.
  const shaderEntries = release.shaders ? listZip(release.shaders).filter((e) => !e.name.endsWith('/')) : [];

  const game = update ? [] : files.filter((f) => isGameFile(f.path))
    .sort((a, b) => a.path.toLowerCase().localeCompare(b.path.toLowerCase()));
  onSize(zipSize([
    { path: `${ROOT}/nfscarbon.nro`, size: nro.length },
    { path: `${ROOT}/nfscarbon.toml`, size: toml.length },
    ...shaderEntries.map((e) => ({ path: `${ROOT}/${e.name}`, size: e.size })),
    ...game.map((f) => ({ path: `${ROOT}/game_root/${f.path}`, size: f.size })),
  ]));
  const zip = new ZipWriter(sink);
  await zip.addBytes(`${ROOT}/nfscarbon.nro`, nro);
  await zip.addBytes(`${ROOT}/nfscarbon.toml`, toml);
  for (const e of shaderEntries) {
    await zip.addBytes(`${ROOT}/${e.name}`, await extractFromZip(release.shaders, e.name));
  }
  if (shaderEntries.length) {
    log(t('logShaders', { count: shaderEntries.length }));
  }

  const total = game.reduce((sum, f) => sum + f.size, 0);
  let done = 0;
  for (const f of game) {
    await zip.addFile(`${ROOT}/game_root/${f.path}`, f.size, chunksOf(f), (chunk) => {
      done += chunk.length;
      progress(done / total);
    });
    log(t('copied', { path: f.path }));
  }
  await zip.finish();
  log(t('done'));
  return { edition: build.edition };
}
