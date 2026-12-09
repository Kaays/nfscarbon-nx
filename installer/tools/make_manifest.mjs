// Writes installer/release/manifest.json from installer/editions.json and the release files downloaded into
// installer/release/ (the edition zips and, when the release has one, the shader pack): the SHA-256 and size of
// each, so the page checks every download. Usage: node installer/tools/make_manifest.mjs <release tag>
import fs from 'node:fs';
import path from 'node:path';
import { createHash } from 'node:crypto';

const root = path.join(path.dirname(new URL(import.meta.url).pathname), '..');
const tag = process.argv[2] || 'unknown';
const { editions } = JSON.parse(fs.readFileSync(path.join(root, 'editions.json'), 'utf8'));
const describe = (file) => {
  const bytes = fs.readFileSync(path.join(root, 'release', file));
  return { sha256: createHash('sha256').update(bytes).digest('hex'), size: bytes.length };
};
const builds = [];
let missing = 0;
for (const e of editions) {
  if (!fs.existsSync(path.join(root, 'release', e.zip))) {
    console.error(`missing: ${e.zip} (${e.edition})`);
    missing++;
    continue;
  }
  const { sha256, size } = describe(e.zip);
  builds.push({ ...e, zip_sha256: sha256, zip_size: size });
  console.log(`ok: ${e.zip} ${sha256} (${e.edition})`);
}
const manifest = { version: tag, builds };
const pack = 'nfscarbon-shaders.zip';
if (fs.existsSync(path.join(root, 'release', pack))) {
  manifest.shaders = { file: pack, ...describe(pack) };
  console.log(`ok: ${pack} ${manifest.shaders.sha256}`);
}
fs.writeFileSync(path.join(root, 'release', 'manifest.json'), `${JSON.stringify(manifest, null, 2)}\n`);
if (missing) {
  process.exit(1);
}
