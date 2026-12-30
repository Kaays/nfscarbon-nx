// The installer page: choosing the game, naming its edition, and starting the package build in worker.js.
// The download path (service worker, hidden frame, MessagePort) follows nfsmw-nx-installer by StevensND (GPL-3.0).
import { listIsoFiles } from './lib/iso.js';
import { identifyGame, releasePath } from './lib/installer.js';
import { prepareLsfg } from './lib/lsfg.js';
import { ZipWriter } from './lib/zip.js';
import { LANGUAGES, formatSize, getLanguage, preferredLanguage, setLanguage, t } from './lib/i18n.js';

const chosen = document.getElementById('chosen');
const create = document.getElementById('create');
const update = document.getElementById('update');
const bar = document.getElementById('bar');
const logBox = document.getElementById('log');
const detected = document.getElementById('detected');
const languages = document.getElementById('languages');
const saveRow = document.getElementById('save-row');
const saveLink = document.getElementById('save');
const otherRow = document.getElementById('other-row');
const otherWay = document.getElementById('other-way');
let blobUrl = null;
const manifest = fetch('./release/manifest.json', { cache: 'no-cache' }).then((r) => r.json());
const LANGUAGE_KEY = 'nfscarbon-nx.language';
let source = null;
let check = 0;
// What the page shows about the chosen game, kept as data so it can be drawn again in another language.
let chosenView = null;
let detectedView = null;
let downloadFrame = null;

// One line that is rewritten in place (download progress), kept at the end of the log.
let statusLine = null;
function status(text) {
  if (!statusLine) {
    statusLine = document.createElement('div');
    logBox.appendChild(statusLine);
  }
  logBox.hidden = false;
  statusLine.textContent = text;
  logBox.scrollTop = logBox.scrollHeight;
}

function log(text, error = false) {
  statusLine = null;
  const line = document.createElement('div');
  line.textContent = text;
  if (error) {
    line.className = 'error';
  }
  logBox.hidden = false;
  logBox.appendChild(line);
  logBox.scrollTop = logBox.scrollHeight;
}

function renderChosen() {
  if (!chosenView) {
    chosen.textContent = t('nothingChosen');
  } else if (chosenView.count === undefined) {
    chosen.textContent = t('chosenFile', { name: chosenView.name, size: formatSize(chosenView.size) });
  } else {
    chosen.textContent = t('chosenFolder', { name: chosenView.name, count: chosenView.count, size: formatSize(chosenView.size) });
  }
}

function renderDetected() {
  const v = detectedView;
  detected.hidden = !v;
  if (!v) {
    return;
  }
  const texts = {
    checking: [t('checking'), ''],
    supported: [t('supported', { edition: v.edition }), 'good'],
    executableOnly: [t('executableOnly', { edition: v.edition }), 'bad'],
    unsupported: [t('notSupported', { hash: v.hash }), 'bad'],
    notComplete: [v.message, 'bad'],
    notIso: [`${t('notIso')}: ${v.message}`, 'bad'],
  };
  const [text, state] = texts[v.kind];
  detected.textContent = text;
  detected.className = `detected ${state}`;
}

// Step 4: the shaders of the optional frame generation, made here from the player's Lossless.dll (lib/lsfg.js) and saved in a
// zip of their own. After nfsmw-nx-installer's step 4.
const dllInput = document.getElementById('dll');
const lsfgState = document.getElementById('lsfg-state');
let lsfgView = null;
function renderLsfg(view = lsfgView) {
  lsfgView = view;
  lsfgState.hidden = !view;
  lsfgState.textContent = view ? t(view.key, view) : '';
  lsfgState.className = `detected ${view?.state || ''}`;
  document.getElementById('lsfg-choose').classList.toggle('off', dllInput.disabled);
}
dllInput.addEventListener('change', async () => {
  const file = dllInput.files[0];
  if (!file || dllInput.disabled) {
    return;
  }
  dllInput.disabled = true;
  renderLsfg({ key: 'lsfgMaking', step: 1 });
  let view;
  try {
    const shaders = await prepareLsfg(file, (mode) => renderLsfg({ key: 'lsfgMaking', step: mode === 'performance' ? 1 : 2 }));
    const parts = [];
    const zip = new ZipWriter({ write: async (bytes) => { parts.push(bytes); }, close: async () => {} });
    for (const shader of shaders) {
      await zip.addBytes(`nfscarbon-nx/${shader.path}`, shader.data);
    }
    await zip.finish();
    const url = URL.createObjectURL(new Blob(parts, { type: 'application/zip' }));
    const link = document.createElement('a');
    link.href = url;
    link.download = 'nfscarbon-nx-lsfg.zip';
    document.body.appendChild(link);
    link.click();
    link.remove();
    setTimeout(() => URL.revokeObjectURL(url), 60000);
    view = { key: 'lsfgDone', state: 'good' };
  } catch (error) {
    const key = error.message === 'notDll' ? 'lsfgNotDll'
      : /^lossless_version|shader_set_unknown/.test(error.message) ? 'lsfgVersion' : 'lsfgFailed';
    view = { key, state: 'bad', name: file.name, message: error.message };
  }
  // the same file can be chosen again
  dllInput.value = '';
  dllInput.disabled = false;
  renderLsfg(view);
});

function applyLanguage(code) {
  setLanguage(code);
  document.documentElement.lang = getLanguage();
  for (const el of document.querySelectorAll('[data-i18n]')) {
    el.textContent = t(el.dataset.i18n);
  }
  for (const el of document.querySelectorAll('[data-i18n-html]')) {
    el.innerHTML = t(el.dataset.i18nHtml);
  }
  languages.setAttribute('aria-label', t('language'));
  for (const button of languages.querySelectorAll('button')) {
    button.setAttribute('aria-pressed', String(button.dataset.lang === getLanguage()));
  }
  otherWay.textContent = t('otherWay');
  renderChosen();
  renderDetected();
  renderLsfg();
}

for (const { code, name } of LANGUAGES) {
  const button = document.createElement('button');
  button.type = 'button';
  button.dataset.lang = code;
  button.textContent = name;
  button.addEventListener('click', () => {
    applyLanguage(code);
    try {
      localStorage.setItem(LANGUAGE_KEY, code);
    } catch {
      // private windows and blocked storage: the choice just lasts for this visit
    }
  });
  languages.appendChild(button);
}
let saved = null;
try {
  saved = localStorage.getItem(LANGUAGE_KEY);
} catch {
  saved = null;
}
applyLanguage(preferredLanguage(saved));

function setButtons(enabled) {
  create.disabled = !enabled;
  update.disabled = !enabled;
}

// Names the edition as soon as the game is chosen.
async function identify(files) {
  const id = ++check;
  setButtons(false);
  detectedView = { kind: 'checking' };
  renderDetected();
  try {
    const list = await manifest;
    const game = await identifyGame(files, list, { executableOnly: true });
    if (id !== check) {
      return;
    }
    if (!game.build) {
      detectedView = { kind: 'unsupported', hash: game.xexHash };
    } else if (!game.complete) {
      detectedView = { kind: 'executableOnly', edition: game.build.edition };
    } else {
      detectedView = { kind: 'supported', edition: game.build.edition };
      setButtons(true);
      // the release file of this edition is kept by the browser now, so the package can be made even if the
      // connection drops before it is
      const url = new URL(releasePath(game.build.zip, game.build.zip_sha256), location.href).href;
      helper.then((controller) => controller.postMessage({ type: 'keep-program', url }), () => {});
    }
  } catch (error) {
    if (id !== check) {
      return;
    }
    detectedView = { kind: 'notComplete', message: error.message };
  }
  renderDetected();
}

document.getElementById('iso').addEventListener('change', async (event) => {
  const file = event.target.files[0];
  if (!file) {
    return;
  }
  source = { kind: 'iso', file };
  chosenView = { name: file.name, size: file.size };
  renderChosen();
  try {
    await identify(await listIsoFiles(file));
  } catch (error) {
    detectedView = { kind: 'notIso', message: error.message };
    renderDetected();
  }
});

document.getElementById('folder').addEventListener('change', async (event) => {
  const list = [...event.target.files];
  if (!list.length) {
    return;
  }
  const top = list[0].webkitRelativePath.split('/')[0] + '/';
  const entries = list.map((file) => ({
    path: file.webkitRelativePath.startsWith(top) ? file.webkitRelativePath.slice(top.length) : file.webkitRelativePath,
    file,
  }));
  source = { kind: 'folder', entries };
  chosenView = { name: top.slice(0, -1), count: list.length, size: list.reduce((sum, f) => sum + f.size, 0) };
  renderChosen();
  await identify(entries.map(({ path, file }) => ({
    path,
    size: file.size,
    read: async (offset, length) => new Uint8Array(await file.slice(offset, offset + length).arrayBuffer()),
  })));
});

// The zip is served by sw.js as a normal browser download, streamed while it is being generated.
let reloading = false;
async function downloadHelper() {
  if (!('serviceWorker' in navigator)) {
    throw new Error('noStreaming');
  }
  await navigator.serviceWorker.register('./sw.js', { updateViaCache: 'none' });
  const registration = await navigator.serviceWorker.ready;
  if (navigator.serviceWorker.controller) {
    // a new version of the page takes over while it is open: reload once, unless a game is already chosen
    navigator.serviceWorker.addEventListener('controllerchange', () => {
      if (!detectedView && !reloading) {
        reloading = true;
        location.reload();
      }
    });
  }
  if (!navigator.serviceWorker.controller) {
    const claimed = new Promise((resolve) => navigator.serviceWorker.addEventListener('controllerchange', resolve, { once: true }));
    // a forced reload (Ctrl+F5) opens the page without its service worker, which then has to take it back
    registration.active.postMessage({ type: 'claim' });
    await claimed;
  }
  navigator.serviceWorker.controller.postMessage({ type: 'keep-page' });
  return navigator.serviceWorker.controller;
}
if ('serviceWorker' in navigator) {
  // sw.js asks every open page which version it is when a new version takes over: this one answers
  navigator.serviceWorker.addEventListener('message', (event) => {
    if (event.data?.type === 'version' && event.ports[0]) {
      event.ports[0].postMessage('current');
    }
  });
  navigator.serviceWorker.startMessages();
}
const helper = downloadHelper();
helper.catch(() => {});

// mode "stream": the zip is written to disk while it is made (service worker download).
// mode "blob": the zip is made in the browser from references to the game files and saved from a blob: address,
// for when a download manager extension takes the streamed download over.
let currentWorker = null;
async function makePackage(onlyUpdate, mode = 'stream') {
  if (!source) {
    return;
  }
  currentWorker?.terminate();
  if (blobUrl) {
    URL.revokeObjectURL(blobUrl);
    blobUrl = null;
  }
  let controller = null;
  if (mode === 'stream') {
    try {
      controller = await helper;
    } catch (error) {
      log(t('error', { message: error.message === 'noStreaming' ? t('noStreaming') : error.message }), true);
      return;
    }
  }
  const filename = onlyUpdate ? 'nfscarbon-nx-update.zip' : 'nfscarbon-nx.zip';
  setButtons(false);
  bar.hidden = false;
  bar.value = 0;
  logBox.textContent = '';
  statusLine = null;
  const started = Date.now();
  const channel = new MessageChannel();
  const keepAlive = setInterval(() => controller?.postMessage({ type: 'ping' }), 10000);
  const worker = new Worker('./worker.js', { type: 'module' });
  currentWorker = worker;
  otherRow.hidden = true;
  otherWay.onclick = () => {
    clearTimeout(notStartedTimer);
    clearInterval(keepAlive);
    makePackage(onlyUpdate, 'blob');
  };
  let saving = false;
  let notStartedTimer = null;
  saveRow.hidden = true;
  const finish = () => {
    clearTimeout(notStartedTimer);
    if (mode === 'stream') {
      saveRow.hidden = true;
    }
    otherRow.hidden = true;
    clearInterval(keepAlive);
    worker.terminate();
    setButtons(true);
  };
  worker.onmessage = async ({ data }) => {
    if (data.type === 'log') {
      log(data.text);
    } else if (data.type === 'status') {
      status(data.text);
    } else if (data.type === 'progress') {
      bar.value = data.fraction;
    } else if (data.type === 'size' && mode === 'blob') {
      log(t('blobPreparing', { size: formatSize(data.size) }));
    } else if (data.type === 'blob') {
      blobUrl = URL.createObjectURL(data.blob);
      saveLink.href = blobUrl;
      saveLink.download = filename;
      saveLink.textContent = t('saveButton', { filename });
      saveRow.hidden = false;
      log(t('blobReady'));
      saveLink.click();
    } else if (data.type === 'size') {
      saveLink.removeAttribute('download');
      const id = `${Date.now()}-${Math.random().toString(36).slice(2)}`;
      const ack = new MessageChannel();
      const registered = new Promise((resolve) => (ack.port1.onmessage = resolve));
      controller.postMessage({ type: 'download', id, filename, size: data.size }, [channel.port2, ack.port2]);
      await registered;
      // a hidden frame opens the download: its request is a navigation, which always reaches the service worker
      downloadFrame?.remove();
      downloadFrame = document.createElement('iframe');
      downloadFrame.hidden = true;
      const address = `./download/${id}/${filename}`;
      downloadFrame.src = address;
      document.body.appendChild(downloadFrame);
      log(t('downloadStarted', { size: formatSize(data.size) }));
      // Always offered while the zip streams: a download manager extension can take the download over (it then
      // reads it, so the page sees it as started) without the browser saving anything.
      otherRow.hidden = false;
      // If the browser does not start that download by itself, a click on this button does.
      saveLink.href = address;
      saveLink.textContent = t('saveButton', { filename });
      notStartedTimer = setTimeout(() => {
        if (!saving) {
          log(t('notStarted'), true);
          saveRow.hidden = false;
        }
      }, 3000);
    } else if (data.type === 'started') {
      saving = true;
      clearTimeout(notStartedTimer);
      saveRow.hidden = true;
      log(t('savingStarted'));
    } else if (data.type === 'done') {
      bar.value = 1;
      log(t('finished', { seconds: Math.round((Date.now() - started) / 1000) }));
      finish();
    } else if (data.type === 'error') {
      log(t('error', { message: data.message }), true);
      finish();
    }
  };
  worker.onerror = (event) => {
    log(t('error', { message: event.message }), true);
    finish();
  };
  if (mode === 'stream') {
    worker.postMessage({ ...source, lang: getLanguage(), update: onlyUpdate, mode, port: channel.port1 }, [channel.port1]);
  } else {
    worker.postMessage({ ...source, lang: getLanguage(), update: onlyUpdate, mode });
  }
}

// Firefox asks for a streamed download a second time after its save dialog (with "always ask where to save"), and
// a streamed zip can only be given once: there the zip is made in the browser first and saved from a blob: address.
const defaultMode = /firefox|fxios/i.test(navigator.userAgent) ? 'blob' : 'stream';
create.addEventListener('click', () => makePackage(false, defaultMode));
update.addEventListener('click', () => makePackage(true, defaultMode));
