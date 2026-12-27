// Checks the translations of the app window and the website:   node tools/i18n-check.mjs
// - every language has every text (app/renderer/i18n/*.js, website/i18n/*.js)
// - {0} and <0> parts are the same as in the English
// - the website's i18n.js is the same file as the app's
// - every fixed text in app/renderer/index.html has a translation
// The keys are the English texts, so an English text you change needs its key changed too.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = path.join(path.dirname(fileURLToPath(import.meta.url)), '..');
const read = (f) => fs.readFileSync(path.join(root, f), 'utf8');
let problems = 0;
const say = (text) => { problems += 1; console.log(text); };

const engine = read('app/renderer/i18n.js');
if (engine !== read('website/js/i18n.js')) say('website/js/i18n.js differs from app/renderer/i18n.js: copy it over');
const codes = [...engine.match(/const LANGS = \{([\s\S]*?)\};/)[1].matchAll(/(?:'([\w-]+)'|(\w+)): '/g)].map((m) => m[1] || m[2]).filter((c) => c !== 'en');

function load(file) {
  let out = null;
  new Function('i18n', read(file))({ add: (_, texts) => { out = texts; } });
  return out;
}
const marks = (s) => [...new Set(s.match(/\{\d\}|<\/?\d+\/?>/g) || [])].sort().join(' ');

let app = {};
for (const dir of ['app/renderer/i18n', 'website/i18n']) {
  const all = {};
  for (const code of codes) {
    const file = `${dir}/${code}.js`;
    if (!fs.existsSync(path.join(root, file))) { say(`${file} is missing`); continue; }
    all[code] = load(file);
  }
  const keys = new Set(Object.values(all).flatMap((t) => Object.keys(t)));
  for (const [code, texts] of Object.entries(all)) {
    for (const key of keys) {
      if (!texts[key]) say(`${dir}/${code}.js has no "${key}"`);
      else if (marks(key) !== marks(texts[key])) say(`${dir}/${code}.js: other {0} or <0> parts in "${key}"`);
    }
  }
  if (dir.startsWith('app')) app = keys;
  console.log(`${dir}: ${keys.size} texts in ${Object.keys(all).length} languages`);
}

// Plain texts of the page. Sentences with bold words in them are keyed whole, so their pieces are looked up inside.
const sentences = [...app].filter((k) => k.includes('<0')).map((k) => k.split(/<\/?\d+\/?>/).map((p) => p.trim())).flat();
const names = ['Clarus', 'Clarus Mic', 'Mohamed Rami', 'med.rami.dev', 'med-rami-dev', 'www.vb-cable.com', 'this PC'];
const page = read('app/renderer/index.html').replace(/<script[\s\S]*?<\/script>|<!--[\s\S]*?-->/g, '');
for (const m of page.matchAll(/>([^<>]+)</g)) {
  const text = m[1].replace(/\s+/g, ' ').trim();
  if (!/[A-Za-z]{2}/.test(text) || names.includes(text) || app.has(text) || sentences.includes(text)) continue;
  if ([...app].some((k) => k.startsWith(`${text}|`))) continue;
  say(`app/renderer/index.html: no translation for "${text}"`);
}
console.log(problems ? `${problems} to fix` : 'All good');
process.exit(problems ? 1 : 0);
