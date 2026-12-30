// Interface texts. Works in the page and in the worker (no DOM here). Static texts in index.html name their key
// with data-i18n (plain text) or data-i18n-html (text with markup).

export const LANGUAGES = [
  { code: 'en', name: 'English' },
  { code: 'tr', name: 'Türkçe' },
];

const TEXTS = {
  en: {
    title: 'Need for Speed: Carbon for Nintendo Switch',
    lead:
      'Makes the <strong>Nintendo Switch</strong> package of <strong>Need for Speed: Carbon</strong> from your own ' +
      '<strong>Xbox 360</strong> copy. Everything runs in <strong>this browser</strong>: your game files are never uploaded.',
    step1: '1. Choose your game',
    chooseIso: 'Disc image (.iso)',
    chooseFolder: 'Extracted disc (folder)',
    folderHint: 'For a folder, choose the one that holds <code>default.xex</code> and the <code>NFS</code> folder.',
    nothingChosen: 'Nothing chosen yet.',
    chosenFile: '{name} ({size})',
    chosenFolder: '{name}: {count} files ({size})',
    checking: 'Checking the game…',
    supported: 'Supported: {edition}',
    notSupported: 'This default.xex (SHA-1 {hash}) is not one of the supported editions.',
    executableOnly: '{edition}: choose the whole disc (the NFS folder too), not default.xex alone.',
    incomplete: 'default.xex or the NFS folder is missing: choose the whole disc.',
    notIso: 'Not an Xbox 360 disc image',
    step2: '2. Make the package',
    create: 'Full package',
    createHint: 'First installation: the program, its settings, the shaders and your game files.',
    update: 'Update only',
    updateHint:
      'The game is already on the SD card: only the new program, nfscarbon.toml and the shaders. ' +
      'nfscarbon.toml goes back to the default settings.',
    step3: '3. Put it on the SD card',
    install:
      'Extract the zip into <code>sdmc:/switch/</code> (it makes <code>nfscarbon-nx/</code>; the folders inside keep their ' +
      'names). Start <code>nfscarbon.nro</code> with <strong>title takeover</strong> (hold R while starting a game) or with ' +
      'the HOME Menu forwarder of the release. The first start prepares the shaders for about a minute, once.',
    sourceCode: 'Source code and README',
    step4: '4. Optional: frame generation',
    lsfgHelp:
      'Shows up to 60 frames a second from the game\'s 30, with <strong>Lossless Scaling</strong> (a paid program on Steam). Choose ' +
      'the <code>Lossless.dll</code> in its folder: its shaders are made here, and the file is not uploaded.',
    lsfgChoose: 'Choose Lossless.dll',
    lsfgExtract:
      'Extract <code>nfscarbon-nx-lsfg.zip</code> into <code>sdmc:/switch/</code> too, and merge the folders if you are asked. The ' +
      '<code>lsfg</code> folder has to end up beside <code>nfscarbon.nro</code>: ' +
      '<code>sdmc:/switch/nfscarbon-nx/lsfg/Cache/</code>.',
    lsfgTurnOn:
      'In the game press <strong>L + R + D-pad right</strong> and, under Picture, set <strong>Frame generation (LSFG)</strong> to ' +
      '<strong>30 x2</strong>.',
    lsfgHint:
      'Experimental: the game itself does not run faster, the controls answer a little later, and thin text over a moving ' +
      'picture comes out doubled. If <code>sdmc:/config/lsfg/</code> has files from another port, the game uses ' +
      'those first. Needs v2.0.0 or newer.',
    lsfgMaking: 'Making the shaders… ({step} of 2)',
    lsfgDone: 'nfscarbon-nx-lsfg.zip is ready.',
    lsfgNotDll: '{name} is not a Lossless.dll.',
    lsfgVersion: 'This version of {name} is not supported. Update Lossless Scaling on Steam and choose the file again.',
    lsfgFailed: 'The shaders could not be made from {name}: {message}',
    legal:
      'Need for Speed and Need for Speed: Carbon are trademarks of Electronic Arts Inc. nfscarbon-nx is an unofficial ' +
      'fan project, not affiliated with Electronic Arts, Nintendo or Microsoft. This site does not host or distribute ' +
      'disc images or game data: your disc image or folder is read only inside your browser and its files go straight ' +
      'into the zip saved on your computer. You need your own legally obtained copy of the game.',
    readingFiles: 'Reading the game files…',
    downloadingBuild: 'Downloading the build for {edition}…',
    findingShaders: 'Looking for the game\'s shaders in your files…',
    shadersFound: '{count} of {total} shaders found ({size} read)',
    shadersMissing: 'Only {count} of the game\'s {total} shaders are in these files: the copy is damaged or was changed.',
    makingShaders: 'Making the shaders for the Switch (about a minute; it depends on the computer)…',
    shadersMade: '{count} of {total} shaders made',
    shadersReady: 'Shaders ready: {count} ({size})',
    downloaded: '{done} of {total} downloaded',
    buildMismatch: 'The downloaded file is not the expected version ({file}). Reload the page and try again.',
    downloadFailed: 'Download failed: {url} (HTTP {status})',
    logEdition: 'Edition: {edition}',
    logUpdate: 'Update package: program, settings and shaders only',
    copied: 'Copied: {path}',
    done: 'Package complete.',
    downloadStarted: 'Saving the zip ({size}).',
    saveButton: 'Save {filename}',
    otherWay: 'Zip not being saved (download manager)? Make it another way',
    blobPreparing: 'Making the zip in the browser ({size}); it can be saved once it is complete.',
    blobReady: 'The zip is ready: if it was not saved by itself, press the button.',
    notStarted: 'The download did not start by itself (Firefox and some browsers need a click): press the button below. A download manager extension can also take the download over and stop it; if the button does not help either, use the other button or turn the extension off for this page.',
    savingStarted: 'The download has started: follow it in the browser\'s downloads.',
    finished: 'Finished in {seconds} s.',
    error: 'Error: {message}',
    cancelled: 'cancelled',
    noStreaming: 'this browser cannot save large files from a page (use a recent Chrome, Edge or Firefox)',
    language: 'Language',
  },
  tr: {
    title: 'Need for Speed: Carbon, Nintendo Switch için',
    lead:
      '<strong>Need for Speed: Carbon</strong> oyununun <strong>Nintendo Switch</strong> paketini kendi ' +
      '<strong>Xbox 360</strong> kopyandan hazırlar. Her şey <strong>bu tarayıcıda</strong> çalışır: oyun dosyaların hiçbir yere yüklenmez.',
    step1: '1. Oyununu seç',
    chooseIso: 'Disk kalıbı (.iso)',
    chooseFolder: 'Çıkarılmış disk (klasör)',
    folderHint: 'Klasör seçiyorsan <code>default.xex</code> dosyasını ve <code>NFS</code> klasörünü içeren klasörü seç.',
    nothingChosen: 'Henüz bir şey seçilmedi.',
    chosenFile: '{name} ({size})',
    chosenFolder: '{name}: {count} dosya ({size})',
    checking: 'Oyun kontrol ediliyor…',
    supported: 'Destekleniyor: {edition}',
    notSupported: 'Bu default.xex (SHA-1 {hash}) desteklenen sürümlerden biri değil.',
    executableOnly: '{edition}: sadece default.xex değil, diskin tamamını (NFS klasörüyle birlikte) seç.',
    incomplete: 'default.xex ya da NFS klasörü eksik: diskin tamamını seç.',
    notIso: 'Xbox 360 disk kalıbı değil',
    step2: '2. Paketi hazırla',
    create: 'Tam paket',
    createHint: 'İlk kurulum: program, ayarları, shader\'lar ve oyun dosyaların.',
    update: 'Sadece güncelleme',
    updateHint:
      'Oyun zaten SD kartta: sadece yeni program, nfscarbon.toml ve shader\'lar. ' +
      'nfscarbon.toml varsayılan ayarlara döner.',
    step3: '3. SD karta koy',
    install:
      'Zip\'i <code>sdmc:/switch/</code> içine çıkar (<code>nfscarbon-nx/</code> klasörü oluşur; içindeki klasörlerin ' +
      'adları değişmemeli). <code>nfscarbon.nro</code>\'yu <strong>title takeover</strong> ile (bir oyunu açarken R\'ye ' +
      'basılı tut) ya da sürümün ana menü kısayoluyla başlat. İlk açılış, bir kereliğine, yaklaşık bir dakika shader hazırlar.',
    sourceCode: 'Kaynak kodu ve README',
    step4: '4. İsteğe bağlı: kare üretme',
    lsfgHelp:
      '<strong>Lossless Scaling</strong> ile (Steam\'de ücretli bir program) oyunun 30 karesinden ekranda saniyede 60 kareye kadar ' +
      'gösterir. Programın klasöründeki <code>Lossless.dll</code> dosyasını seç: shader\'ları burada hazırlanır, dosya hiçbir yere yüklenmez.',
    lsfgChoose: 'Lossless.dll seç',
    lsfgExtract:
      '<code>nfscarbon-nx-lsfg.zip</code> dosyasını da <code>sdmc:/switch/</code> içine çıkar, sorulursa klasörleri birleştir. ' +
      '<code>lsfg</code> klasörü <code>nfscarbon.nro</code>\'nun yanında olmalı: <code>sdmc:/switch/nfscarbon-nx/lsfg/Cache/</code>.',
    lsfgTurnOn:
      'Oyunda <strong>L + R + sağ yön tuşu</strong>na bas ve Görüntü sekmesinde <strong>Kare üretme (LSFG)</strong> ayarını ' +
      '<strong>30 x2</strong> yap.',
    lsfgHint:
      'Deneysel: oyunun kendisi hızlanmaz, kontroller biraz daha geç tepki verir ve hareketli görüntünün üstündeki ince yazılar ' +
      'çift görünür. <code>sdmc:/config/lsfg/</code> içinde başka bir porttan kalan dosyalar varsa oyun önce onları kullanır. ' +
      'v2.0.0 ya da daha yenisi gerekir.',
    lsfgMaking: 'Shader\'lar hazırlanıyor… ({step} / 2)',
    lsfgDone: 'nfscarbon-nx-lsfg.zip hazır.',
    lsfgNotDll: '{name} bir Lossless.dll değil.',
    lsfgVersion: 'Bu {name} sürümü desteklenmiyor. Lossless Scaling\'i Steam\'den güncelleyip dosyayı yeniden seç.',
    lsfgFailed: '{name} dosyasından shader\'lar hazırlanamadı: {message}',
    legal:
      'Need for Speed ve Need for Speed: Carbon, Electronic Arts Inc.\'in ticari markalarıdır. nfscarbon-nx resmi olmayan ' +
      'bir hayran projesidir; Electronic Arts, Nintendo ya da Microsoft ile bağlantısı yoktur. Bu site disk kalıbı ya da ' +
      'oyun verisi barındırmaz ve dağıtmaz: disk kalıbın ya da klasörün sadece tarayıcında okunur ve dosyaları doğrudan ' +
      'bilgisayarına kaydedilen zip\'e gider. Oyunun yasal olarak edinilmiş kendi kopyan gerekir.',
    readingFiles: 'Oyun dosyaları okunuyor…',
    downloadingBuild: '{edition} için build indiriliyor…',
    findingShaders: 'Oyunun shader\'ları dosyalarında aranıyor…',
    shadersFound: '{total} shader\'ın {count} tanesi bulundu ({size} okundu)',
    shadersMissing: 'Oyunun {total} shader\'ından sadece {count} tanesi bu dosyalarda var: kopya bozuk ya da değiştirilmiş.',
    makingShaders: 'Shader\'lar Switch için hazırlanıyor (yaklaşık bir dakika; bilgisayara göre değişir)…',
    shadersMade: '{total} shader\'ın {count} tanesi hazır',
    shadersReady: 'Shader\'lar hazır: {count} ({size})',
    downloaded: '{done} / {total} indirildi',
    buildMismatch: 'İndirilen dosya beklenen sürüm değil ({file}). Sayfayı yenileyip tekrar dene.',
    downloadFailed: 'İndirme başarısız: {url} (HTTP {status})',
    logEdition: 'Sürüm: {edition}',
    logUpdate: 'Güncelleme paketi: sadece program, ayarlar ve shader\'lar',
    copied: 'Kopyalandı: {path}',
    done: 'Paket tamamlandı.',
    downloadStarted: 'Zip kaydediliyor ({size}).',
    saveButton: '{filename} dosyasını kaydet',
    otherWay: 'Zip kaydedilmiyor mu (indirme yöneticisi)? Başka yolla hazırla',
    blobPreparing: 'Zip tarayıcıda hazırlanıyor ({size}); tamamlanınca kaydedilebilir.',
    blobReady: 'Zip hazır: kendiliğinden kaydedilmediyse düğmeye bas.',
    notStarted: 'İndirme kendiliğinden başlamadı (Firefox ve bazı tarayıcılar bir tıklama ister): aşağıdaki düğmeye bas. Bir indirme yöneticisi eklentisi de indirmeyi devralıp durdurabilir; düğme de işe yaramazsa diğer düğmeyi kullan ya da eklentiyi bu sayfa için kapat.',
    savingStarted: 'İndirme başladı: ilerlemesini tarayıcının indirmeler bölümünden izleyebilirsin.',
    finished: '{seconds} saniyede bitti.',
    error: 'Hata: {message}',
    cancelled: 'iptal edildi',
    noStreaming: 'bu tarayıcı bir sayfadan büyük dosya kaydedemiyor (güncel Chrome, Edge ya da Firefox kullan)',
    language: 'Dil',
  },
};

let current = 'en';

export function setLanguage(code) {
  current = TEXTS[code] ? code : 'en';
}

export function getLanguage() {
  return current;
}

export function preferredLanguage(saved) {
  if (saved && TEXTS[saved]) {
    return saved;
  }
  const wanted = (globalThis.navigator?.languages || [globalThis.navigator?.language || 'en'])
    .map((l) => String(l).toLowerCase().split('-')[0]);
  return wanted.find((l) => TEXTS[l]) || 'en';
}

export function t(key, values = {}) {
  const text = TEXTS[current][key] ?? TEXTS.en[key] ?? key;
  return text.replace(/\{(\w+)\}/g, (_, name) => (name in values ? String(values[name]) : `{${name}}`));
}

export function formatSize(bytes) {
  const units = ['B', 'KB', 'MB', 'GB'];
  let value = bytes;
  let unit = 0;
  while (value >= 1024 && unit < units.length - 1) {
    value /= 1024;
    unit++;
  }
  return `${value.toFixed(unit ? 1 : 0)} ${units[unit]}`;
}
