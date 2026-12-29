// Live AI page: translated captions and voice commands.
// The work happens in clarus_ai (speech, wake word, commands), the translators and
// the overlay window, all started by ai.rs. This page picks models, downloads
// them, starts and stops things, and carries out the commands.
//
// Nothing here refuses a choice because of the PC: Clarus suggests what fits,
// warns in plain words when a choice looks heavy, and then does what you picked.
'use strict';

const aiApi = api.ai;
const AI = {
  hw: null, rec: null,          // what this PC has, and what Clarus suggests for it
  models: {},                   // id -> { name, sizeMb, installed, note, ... }
  langs: [],                    // [{ code, name }]
  progress: {},                 // id -> { got, total } while downloading
  errors: {},                   // id -> last download error
  commands: null,               // commands.json
  sounds: [],                   // [{ name, path }] from Documents\Clarus\Sounds
  cmdById: {},                  // id sent to the helper -> what to do
  capRunning: false, capStarting: false, capWaiting: '', capError: '',
  vcRunning: false, vcStarting: false, vcError: '',
  startCapWhenReady: false, startVcWhenReady: false,
  enroll: null,                 // { n, of } while teaching Clarus your voice
  hasVoice: false,
  testing: false, test: null,
  lines: [],                    // the latest captions shown
  arranging: false,
  noteMuted: false,
  ready: false,
};

const ALL_SOUND = ':all';   // Listen to: every program's sound except Clarus
const CAP_DEFAULTS = { on: false, app: ALL_SOUND, target: '', source: 'auto', whisper: '', translator: null, gpu: null, size: 'm', bg: 'dim', original: false, pos: null };
const VC_DEFAULTS = { on: false, lang: 'en', sense: 'medium', hide: true, hideWord: false };
const SENSE = { low: { threshold: 0.7, match: 0.7 }, medium: { threshold: 0.5, match: 0.6 }, high: { threshold: 0.35, match: 0.5 } };
const WHISPERS = ['whisper-base', 'whisper-small', 'whisper-turbo'];
const TRANSLATORS = ['', 'm2m100', 'translategemma'];
const VOSK_LANGS = [['en', 'English'], ['fr', 'French'], ['ar', 'Arabic']];
const COMMON_APPS = [['Discord.exe', 'Discord'], ['TeamSpeak.exe', 'TeamSpeak'], ['ts3client_win64.exe', 'TeamSpeak 3'], ['Guilded.exe', 'Guilded'], ['steamwebhelper.exe', 'Steam voice chat']];

// ---- settings ------------------------------------------------------------------------
function aiLoad(saved) {
  const c = saved.captions || {};
  const v = saved.voice || {};
  const str = (x, d) => (typeof x === 'string' ? x : d);
  state.captions = {
    on: c.on === true,
    app: str(c.app, CAP_DEFAULTS.app) || CAP_DEFAULTS.app,
    target: str(c.target, ''),
    source: str(c.source, 'auto'),
    whisper: WHISPERS.includes(c.whisper) ? c.whisper : '',
    translator: TRANSLATORS.includes(c.translator) ? c.translator : null,
    gpu: typeof c.gpu === 'boolean' ? c.gpu : null,
    size: ['s', 'm', 'l'].includes(c.size) ? c.size : 'm',
    bg: ['none', 'dim', 'solid'].includes(c.bg) ? c.bg : 'dim',
    original: c.original === true,
    lines: [2, 3, 4].includes(c.lines) ? c.lines : 3,
    keep: ['short', 'normal', 'long'].includes(c.keep) ? c.keep : 'normal',
    wait: ['quick', 'normal', 'careful'].includes(c.wait) ? c.wait : 'normal',
    terms: str(c.terms, '').slice(0, 200),
    // leave out the game's own voice lines ("Spike planted") and the user's own list
    skipGame: c.skipGame !== false,
    skip: str(c.skip, '').slice(0, 400),
    // "They speak: any language" only picks between these (empty: any language at all)
    likely: Array.isArray(c.likely) ? c.likely.filter((x) => typeof x === 'string').slice(0, 5) : null,
    pos: c.pos && Number.isFinite(c.pos.x) && Number.isFinite(c.pos.y) ? { x: c.pos.x, y: c.pos.y } : null,
  };
  state.voice = {
    on: v.on === true,
    lang: /^[a-z]{2,5}(-[a-z]+)?$/.test(v.lang || '') ? v.lang : 'en',
    sense: SENSE[v.sense] ? v.sense : 'medium',
    hide: v.hide !== false,
    hideWord: v.hideWord === true && v.hide !== false,   // hiding the word needs hiding the command
    custom: cleanCustom(v.custom),
  };
  aiInit();
}

async function aiInit() {
  try {
    await loadCommands();   // first: a newer list can bring languages, and models() reads them from it
    const [hw, models, langs] = await Promise.all([aiApi.hardware(), aiApi.models(), aiApi.languages()]);
    AI.hw = (hw && hw.hw) || {};
    AI.rec = (hw && hw.recommended) || { tier: 'light', whisper: 'whisper-base', translator: 'm2m100', gpu: false, threads: 3 };
    for (const m of models || []) AI.models[m.id] = m;
    AI.langs = langs || [];
  } catch (err) {
    console.warn('Live AI not available:', err);
    AI.hw = {}; AI.rec = { tier: 'light', whisper: 'whisper-base', translator: 'm2m100', gpu: false, threads: 3 };
  }
  const c = state.captions;
  if (!c.whisper) c.whisper = AI.rec.whisper;
  if (c.translator === null) c.translator = AI.rec.translator;
  if (c.gpu === null) c.gpu = !!AI.rec.gpu;
  if (!c.target) {
    const mine = (navigator.language || 'en').slice(0, 2).toLowerCase();
    c.target = AI.langs.some((l) => l.code === mine) ? mine : 'en';
  }
  AI.hasVoice = await aiApi.hasVoice().catch(() => false);
  AI.ready = true;
  buildAiPage();
  if (state.voice.on) startVoice();
  if (state.captions.on) startCaptions();
}

// ---- helpers ------------------------------------------------------------------------
const mb = (n) => (n >= 1000 ? `${(n / 1000).toFixed(1)} GB` : `${Math.round(n)} MB`);
const langName = (code) => (AI.langs.find((l) => l.code === code) || { name: code }).name;
const modelName = (id) => (AI.models[id] ? AI.models[id].name : id);
const installed = (id) => !!(AI.models[id] && AI.models[id].installed);
const el = (tag, cls, text) => { const e = document.createElement(tag); if (cls) e.className = cls; if (text !== undefined) e.textContent = text; return e; };

// Large v3 Turbo is made for a graphics card. When speech has to run on the CPU
// (no graphics card helper), captions use Whisper Small instead: Turbo on a CPU
// writes a line down slower than people speak, so lines came late or not at all.
function speechOnCpu() {
  const c = state.captions;
  return !c.gpu || AI.hw.avx2 === false || !!AI.gpuHelperMissing;
}
function speechModel() {
  const c = state.captions;
  // only swap to a smaller model you already have: never make you download one you didn't pick
  if (c.whisper === 'whisper-turbo' && speechOnCpu()) {
    if (installed('whisper-small')) return 'whisper-small';
    if (installed('whisper-base')) return 'whisper-base';
  }
  return c.whisper;
}

function capNeeds() {
  const c = state.captions;
  const ids = [speechModel(), 'silero-vad'];
  if (c.translator) ids.push(c.translator);
  if (c.translator === 'translategemma') ids.push('llama-cpp');
  // the graphics card speech helper is only needed if it can be had; without it
  // speech runs on the CPU (see AI.gpuHelperMissing)
  if (c.gpu && AI.hw.avx2 !== false && !AI.gpuHelperMissing) ids.push('ai-vulkan');
  return ids;
}
function vcNeeds() { return ['vosk-lib', `vosk-${state.voice.lang}`]; }
const missing = (ids) => ids.filter((id) => !installed(id));

function sizeOf(ids) { return ids.reduce((sum, id) => sum + ((AI.models[id] && AI.models[id].sizeMb) || 0), 0); }

// ---- the page ------------------------------------------------------------------------
function buildAiPage() {
  showPc();
  // Dialects (like Algerian Darija) are for what they speak only: captions are written in a main language.
  fillSelect2($('cap-target'), AI.langs.filter((l) => !l.spokenOnly).map((l) => [l.code, l.name]), state.captions.target);
  fillSelect2($('cap-source'), [['auto', 'Any language (detect it)'], ...sourceLangs()], state.captions.source);
  showLikely();
  fillAppPicker();
  fillVoskLangs();
  for (const [id, key] of CAP_CHOICES) {
    for (const b of $(id).children) b.classList.toggle('selected', b.dataset.value === String(state.captions[key]));
  }
  $('cap-terms').value = state.captions.terms;
  $('cap-skip-game').checked = state.captions.skipGame;
  $('cap-skip').value = state.captions.skip;
  showWaitNote();
  for (const b of $('vc-sense').children) b.classList.toggle('selected', b.dataset.value === state.voice.sense);
  $('cap-original').checked = state.captions.original;
  $('cap-gpu').checked = state.captions.gpu;
  $('vc-hide').checked = state.voice.hide;
  $('vc-hideword').checked = state.voice.hideWord;
  buildModelRows();
  buildCommandList();
  showCaptions();
  showVoice();
}

function fillSelect2(select, options, current) {
  select.textContent = '';
  for (const [value, label] of options) {
    const o = el('option', '', label);
    o.value = value;
    select.append(o);
  }
  select.value = current;
}

function fillAppPicker() {
  const seen = new Set([ALL_SOUND]);
  const opts = [[ALL_SOUND, 'All sound']];
  const add = (exe, label) => { const k = exeKey(exe); if (!seen.has(k)) { seen.add(k); opts.push([exe, label]); } };
  for (const [exe, label] of COMMON_APPS) if (exe === 'Discord.exe' || isRunning(exe)) add(exe, label);
  for (const exe of state.runningApps) {
    if (/^clarus/i.test(exe)) continue;
    add(exe, exe.replace(/\.exe$/i, ''));
  }
  if (state.captions.app && state.captions.app !== ALL_SOUND) add(state.captions.app, state.captions.app.replace(/\.exe$/i, ''));
  const select = $('cap-app');
  // the saved pick may be spelled differently ("Discord.exe" vs "Discord")
  const cur = (opts.find(([exe]) => sameExe(exe, state.captions.app)) || [state.captions.app])[0];
  fillSelect2(select, opts.map(([exe, label]) => [exe, exe === ALL_SOUND || isRunning(exe) ? label : `${label} (not open now)`]), cur);
}

function fillVoskLangs() {
  const langs = [...VOSK_LANGS];
  const extra = (AI.commands && AI.commands.languages) || {};
  for (const [code, l] of Object.entries(extra)) {
    if (!langs.some(([c]) => c === code) && AI.models[`vosk-${code}`]) langs.push([code, l.name || code]);
  }
  fillSelect2($('vc-lang'), langs.map(([code, name]) => {
    const m = AI.models[`vosk-${code}`];
    return [code, m && !m.installed ? `${name} (${mb(m.sizeMb)} download)` : name];
  }), state.voice.lang);
}

function showPc() {
  const hw = AI.hw || {};
  const rec = AI.rec || {};
  const parts = [];
  if (hw.cpu) parts.push(String(hw.cpu).replace(/\((R|TM)\)/g, '').replace(/\s+(CPU|Processor)\b.*$/i, '').replace(/\s+\d+-Core.*$/i, '').trim());
  const gpu = (hw.gpus || []).filter((g) => !g.integrated).sort((a, b) => (b.vramMB || 0) - (a.vramMB || 0))[0];
  if (gpu) parts.push(`${gpu.name}${gpu.vramMB ? ` ${Math.round(gpu.vramMB / 1024)} GB` : ''}`);
  if (hw.ramMB) parts.push(`${Math.round(hw.ramMB / 1024)} GB RAM`);
  $('ai-pc-title').textContent = parts.length ? parts.join(' · ') : 'This PC';
  const tierWords = { high: 'Strong PC', balanced: 'Mid-range PC', light: 'Lighter PC' };
  $('ai-tier').hidden = !rec.tier;
  $('ai-tier').textContent = tierWords[rec.tier] || '';
  $('ai-tier').className = `ai-tier tier-${rec.tier}`;
  const where = rec.gpu ? 'on the graphics card' : 'on the CPU';
  const tr = rec.translator === 'translategemma' ? 'TranslateGemma (high quality)' : 'the light translator';
  let sub = `Suggested for this PC: ${modelName(rec.whisper)} and ${tr}, ${where}.`;
  if (!gpu) sub += ' No separate graphics card was found, so models run on the CPU.';
  if (hw.avx2 === false) sub += ' This CPU is older (no AVX2), so Clarus uses its compatible build, which is slower.';
  $('ai-pc-sub').textContent = `${sub} You can pick any model; Clarus only warns you.`;
}

// One row per model: pick it, download it, or delete it
function modelRow(id, group, extraNote) {
  const m = AI.models[id] || { name: 'No translation', sizeMb: 0, installed: true };
  const row = el('div', 'ai-model');
  row.dataset.id = id;
  const pick = el('button', 'ai-model-pick');
  pick.setAttribute('role', 'radio');
  const dot = el('span', 'ai-radio');
  const text = el('span', 'ai-model-text');
  const title = el('span', 'ai-model-name', id ? m.name : 'No translation');
  if (AI.rec && (AI.rec.whisper === id || AI.rec.translator === id)) title.append(el('span', 'ai-tag', 'Suggested'));
  const note = el('span', 'ai-model-note', id ? `${extraNote || m.note || ''}` : 'Captions stay in the language they speak.');
  text.append(title, note);
  pick.append(dot, text);
  pick.addEventListener('click', () => {
    state.captions[group] = id;
    save();
    buildModelRows();
    restartCaptionsSoon();
  });
  const side = el('span', 'ai-model-side');
  row.append(pick, side);
  return row;
}

function buildModelRows() {
  const c = state.captions;
  const w = $('cap-whisper');
  w.textContent = '';
  for (const id of WHISPERS) w.append(modelRow(id, 'whisper'));
  const t = $('cap-translator');
  t.textContent = '';
  for (const id of TRANSLATORS) t.append(modelRow(id, 'translator'));
  for (const row of document.querySelectorAll('#cap-whisper .ai-model, #cap-translator .ai-model')) {
    const group = row.parentElement.id === 'cap-whisper' ? 'whisper' : 'translator';
    const id = row.dataset.id;
    const selected = c[group] === id;
    row.classList.toggle('selected', selected);
    row.querySelector('.ai-model-pick').setAttribute('aria-checked', String(selected));
    showModelSide(row, id);
  }
  showWarnings();
}

function showModelSide(row, id) {
  const side = row.querySelector('.ai-model-side');
  side.textContent = '';
  if (!id) return;
  const m = AI.models[id];
  const p = AI.progress[id];
  if (p) {
    const bar = el('span', 'ai-bar');
    const fill = el('i');
    fill.style.width = `${p.total ? Math.min(100, (p.got / p.total) * 100) : 5}%`;
    bar.append(fill);
    side.append(bar, el('span', 'ai-size', p.total ? `${Math.round((p.got / p.total) * 100)} %` : '…'));
    return;
  }
  if (m && m.installed) {
    side.append(el('span', 'ai-have', 'Downloaded'));
    const del = el('button', 'ai-icon-btn');
    del.title = `Delete ${m.name} (${mb(m.sizeMb)})`;
    del.setAttribute('aria-label', del.title);
    del.append(uicon('trash'));
    del.addEventListener('click', async (e) => {
      e.stopPropagation();
      await aiApi.remove(id);
      m.installed = false;
      if (state.captions.whisper === id || state.captions.translator === id) stopCaptions();
      buildModelRows();
      showCaptions();
    });
    side.append(del);
  } else if (m) {
    side.append(el('span', 'ai-size', mb(m.sizeMb)));
  }
}

function showWarnings() {
  if (!AI.ready) return;
  const c = state.captions;
  aiApi.warnings(c.whisper, c.translator || '', c.gpu).then((list) => {
    const box = $('cap-warn');
    box.textContent = '';
    box.hidden = !list || !list.length;
    if (box.hidden) return;
    box.append(uicon('triangle-warning'));
    const body = el('div');
    body.append(el('strong', '', 'This choice may be heavy for this PC'));
    const ul = el('ul');
    for (const w of list) ul.append(el('li', '', w));
    body.append(ul, el('span', 'ai-warn-foot', 'You can still use it. If your game stutters, pick a lighter model above.'));
    box.append(body);
  }).catch(() => {});
}

// "Download N MB" with progress, for what a feature still needs
function showNeed(boxId, ids, label, waiting) {
  const box = $(boxId);
  const left = missing(ids);
  box.textContent = '';
  box.hidden = !left.length;
  if (!left.length) return;
  const busy = left.some((id) => AI.progress[id]);
  const head = el('div', 'ai-need-head');
  head.append(uicon('cloud-download-alt'));
  head.append(el('span', '', busy ? `Downloading for ${label}…` : `${label} needs a one-time download of ${mb(sizeOf(left))}`));
  box.append(head);
  const ul = el('ul');
  for (const id of left) {
    const m = AI.models[id] || { name: id, sizeMb: 0 };
    const li = el('li');
    li.append(el('span', '', m.name));
    const p = AI.progress[id];
    if (p) {
      const bar = el('span', 'ai-bar');
      const fill = el('i');
      fill.style.width = `${p.total ? Math.min(100, (p.got / p.total) * 100) : 3}%`;
      bar.append(fill);
      li.append(bar, el('span', 'ai-size', p.total ? `${mb(p.got / 1e6)} of ${mb(p.total / 1e6)}` : 'starting…'));
    } else {
      li.append(el('span', 'ai-size', mb(m.sizeMb)));
    }
    if (AI.errors[id]) li.append(el('span', 'ai-err', AI.errors[id]));
    ul.append(li);
  }
  box.append(ul);
  const btns = el('div', 'ai-actions');
  if (busy) {
    const cancel = el('button', 'ghost', 'Cancel');
    cancel.addEventListener('click', () => { for (const id of left) aiApi.cancel(id); });
    btns.append(cancel);
  } else {
    const go = el('button', 'primary');
    go.append(uicon('download'), el('span', '', `Download ${mb(sizeOf(left))}`));
    go.addEventListener('click', () => download(left, waiting));
    btns.append(go);
  }
  box.append(btns);
}

function download(ids, then) {
  for (const id of ids) {
    if (installed(id) || AI.progress[id]) continue;
    delete AI.errors[id];
    AI.progress[id] = { got: 0, total: 0 };
    aiApi.download(id);
  }
  if (then === 'captions') AI.startCapWhenReady = true;
  if (then === 'voice') AI.startVcWhenReady = true;
  refreshDownloads();
}

function refreshDownloads() {
  for (const row of document.querySelectorAll('.ai-model')) showModelSide(row, row.dataset.id);
  showCaptions();
  showVoice();
  fillVoskLangs();
  if (typeof aiVoiceShow === 'function') { aiVoiceShow(); aiVoiceSync(); }   // AI voices know their parts now
}

aiApi.onProgress((p) => {
  if (!p || !p.id) return;
  if (p.done) {
    delete AI.progress[p.id];
    if (p.model) AI.models[p.id] = p.model;
    else if (AI.models[p.id]) AI.models[p.id].installed = true;
  } else if (p.error && p.id === 'ai-vulkan' && !p.cancelled) {
    // not published (or not reachable): carry on with speech on the CPU
    delete AI.progress[p.id];
    AI.gpuHelperMissing = /published|not found|404/i.test(String(p.error))
      ? "this copy of Clarus has no graphics card speech helper, and its release doesn't have one to download. If you build Clarus yourself, build-installer.ps1 now offers to install the Vulkan SDK it needs, then adds the helper."
      : String(p.error);
  } else if (p.error) {
    delete AI.progress[p.id];
    AI.errors[p.id] = p.cancelled ? '' : `Download failed: ${p.error}`;
    if (!p.cancelled) {
      AI.startCapWhenReady = AI.startCapWhenReady && !capNeeds().includes(p.id);
      AI.startVcWhenReady = AI.startVcWhenReady && !vcNeeds().includes(p.id);
    }
  } else {
    AI.progress[p.id] = { got: p.got || 0, total: p.total || 0 };
  }
  refreshDownloads();
  if (AI.startCapWhenReady) {
    const left = missing(capNeeds());
    if (!left.length) { AI.startCapWhenReady = false; startCaptions(); }
    // e.g. the graphics card helper can't be had, so a CPU speech model is needed now
    else if (left.every((id) => !AI.progress[id]) && left.every((id) => !AI.errors[id])) download(left, 'captions');
  }
  if (AI.startVcWhenReady && !missing(vcNeeds()).length) { AI.startVcWhenReady = false; startVoice(); }
});

// ---- captions -------------------------------------------------------------------------
const CAP_CHOICES = [['cap-size', 'size'], ['cap-bg', 'bg'], ['cap-count', 'lines'], ['cap-keep', 'keep'], ['cap-wait', 'wait']];
const KEEP_SECONDS = { short: 5, normal: 8, long: 12 };
const WAIT_NOTES = {
  quick: 'Shows each line as soon as they pause. Fastest, but a long sentence can be cut in two.',
  normal: 'Waits about half a second after they pause, so most sentences come out whole.',
  careful: 'Waits almost a second and lets sentences run longer. A little slower, but the translator sees the whole idea.',
};

function showWaitNote() {
  $('cap-wait-note').textContent = WAIT_NOTES[state.captions.wait] || '';
}

// The spoken languages, with dialects placed right after their main language.
// A first guess at the languages they may speak: English, the languages of this
// PC, and the caption language. Arabic for PCs set up for an Arab country.
function likelyDefault() {
  const have = new Set(AI.langs.filter((l) => !l.spokenOnly).map((l) => l.code));
  const out = ['en'];
  const arab = /-(DZ|MA|TN|LY|EG|SA|AE|QA|KW|BH|OM|YE|IQ|SY|JO|LB|PS|SD|MR)$/i;
  for (const tag of navigator.languages || [navigator.language || 'en']) {
    const base = String(tag).split('-')[0].toLowerCase();
    if (have.has(base)) out.push(base);
    if (arab.test(String(tag))) out.push('ar');
  }
  const t = (state.captions.target || '').split('-')[0];
  if (have.has(t)) out.push(t);
  return [...new Set(out)].slice(0, 4);
}
function likelyLangs() {
  if (!Array.isArray(state.captions.likely)) state.captions.likely = likelyDefault();
  return state.captions.likely;
}
function showLikely() {
  const row = $('cap-likely-row');
  if (!row) return;
  row.hidden = state.captions.source !== 'auto';
  const list = likelyLangs();
  const names = new Map(AI.langs.map((l) => [l.code, l.name]));
  const box = $('cap-likely');
  box.textContent = '';
  for (const code of list) {
    const chip = el('span', 'chip');
    chip.append(el('span', '', names.get(code) || code));
    const x = el('button', 'chip-x');
    x.setAttribute('aria-label', `Take ${names.get(code) || code} off`);
    if (typeof uicon === 'function') x.append(uicon('cross-small')); else x.textContent = '×';
    x.addEventListener('click', () => {
      state.captions.likely = list.filter((c) => c !== code);
      save(); showLikely(); restartCaptionsSoon();
    });
    chip.append(x);
    box.append(chip);
  }
  const add = $('cap-likely-add');
  const left = AI.langs.filter((l) => !l.spokenOnly && !list.includes(l.code)).map((l) => [l.code, l.name]);
  fillSelect2(add, [['', list.length ? 'Add a language' : 'Any language (add one to narrow it)'], ...left], '');
  add.disabled = list.length >= 5;
}

function sourceLangs() {
  const main = AI.langs.filter((l) => !l.spokenOnly);
  const dialects = AI.langs.filter((l) => l.spokenOnly);
  const out = [];
  for (const l of main) {
    out.push([l.code, l.name]);
    for (const d of dialects) if (d.code.split('-')[0] === l.code) out.push([d.code, d.name]);
  }
  for (const d of dialects) if (!main.some((l) => l.code === d.code.split('-')[0])) out.push([d.code, d.name]);
  return out;
}

function overlayLook(extra) {
  const c = state.captions;
  return Object.assign({ size: c.size, background: c.bg, original: c.original, lines: c.lines, seconds: KEEP_SECONDS[c.keep] || 8, showLang: true, pos: c.pos }, extra || {});
}

async function startCaptions() {
  if (LINUX) return;   // clarus_ai can't capture programs there yet
  const c = state.captions;
  AI.capError = '';
  AI.capWaiting = '';
  AI.capSlow = '';
  AI.capSame = '';
  if (missing(capNeeds()).length) {
    download(missing(capNeeds()), 'captions');
    showCaptions();
    return;
  }
  AI.capStarting = true;
  showCaptions();
  try {
    await aiApi.captionsStart({
      whisper: c.whisper, translator: c.translator || '', target: c.target, source: c.source, likely: likelyLangs(),
      gpu: c.gpu, threads: (AI.rec && AI.rec.threads) || 3, apps: [c.app], showOriginal: c.original, overlayPos: c.pos,
      terms: c.terms, wait: c.wait, skipGame: c.skipGame, skip: c.skip,
    });
    await aiApi.overlay(overlayLook());
  } catch (err) {
    AI.capStarting = false;
    AI.capError = String(err);
    showCaptions();
  }
}

function stopCaptions(keepTranslator) {
  clearTimeout(AI.capRetry);
  if (!keepTranslator) AI.mtError = '';
  AI.capRunning = false;
  AI.capStarting = false;
  AI.capWaiting = '';
  aiApi.captionsStop(!!keepTranslator);
  showCaptions();
}

let restartTimer = null;
function restartCaptionsSoon() {
  showWarnings();
  showCaptions();
  if (!state.captions.on || (!AI.capRunning && !AI.capStarting)) return;
  clearTimeout(restartTimer);
  // the translator stays loaded; captions_start only replaces it if its settings changed
  restartTimer = setTimeout(() => { stopCaptions(true); startCaptions(); }, 400);
}

function showCaptions() {
  if (!AI.ready) return;
  const c = state.captions;
  if (LINUX) {   // only the title and a note
    c.on = false;
    $('cap-on').disabled = true;
    const lead = $('cap-card').querySelector('.ai-lead');
    for (const el of $('cap-card').children) if (el !== lead && !el.matches('.ai-card-head')) el.style.display = 'none';
    lead.textContent = 'Translated captions aren\'t available on Linux yet.';
  }
  $('cap-on').checked = c.on;
  let s = 'Off';
  if (c.on) {
    if (AI.capError) s = 'Problem';
    else if (AI.capWaiting) s = `Waiting for ${AI.capWaiting.replace(/\.exe$/i, '')}`;
    else if (missing(capNeeds()).some((id) => AI.progress[id])) s = 'Downloading';
    else if (AI.capStarting) s = 'Starting…';
    else if (AI.capRunning) s = 'On';
    else s = 'On';
  }
  $('cap-state').textContent = s;
  $('cap-card').classList.toggle('running', c.on && AI.capRunning);
  showNeed('cap-need', capNeeds(), 'Captions', 'captions');
  if (AI.capError) {
    const box = $('cap-need');
    box.hidden = false;
    box.prepend(el('div', 'ai-err ai-err-box', AI.capError));
  } else if (c.on && AI.mtError) {
    // captions still run, in the words that were spoken
    const box = $('cap-need');
    box.hidden = false;
    box.prepend(el('div', 'ai-err ai-err-box', AI.mtError));
  }
  $('cap-app-note').textContent = c.app === ALL_SOUND
    ? 'Hears every program on your PC except Clarus, so you never have to pick one. Game sounds and music can show up as captions too.'
    : 'Hears only this program, with the helper programs it starts.';
  const gpuNote = $('cap-gpu-note');
  const vram = (AI.rec && AI.rec.vramMB) || 0;
  gpuNote.textContent = vram
    ? 'Faster and leaves the CPU to the game. Works with NVIDIA, AMD and Intel cards (Vulkan).'
    : "No separate graphics card was found. You can still try it; it falls back to the CPU if the card can't run it.";
  if (c.gpu && AI.gpuHelperMissing) {
    gpuNote.textContent = `Speech runs on the CPU for now: ${AI.gpuHelperMissing}`;
  }
  if (c.gpu && AI.capModelNote && speechOnCpu()) gpuNote.textContent += ` ${AI.capModelNote}`;
  if (c.on && AI.capRunning && AI.capSlow && !AI.capError) {
    const box = $('cap-need');
    box.hidden = false;
    box.prepend(el('div', 'ai-err ai-err-box', AI.capSlow));
  }
  if (AI.capFullscreen) {
    const box = $('cap-need');
    box.hidden = false;
    box.prepend(el('div', 'ai-err ai-err-box', "A game was in exclusive fullscreen, so the caption box couldn't show over it. No program outside the game can draw over that mode. In the game's video settings, pick Windowed Fullscreen (in Valorant: Video > General > Display Mode) and captions show on top."));
  }
  if (c.whisper === 'whisper-turbo' && speechOnCpu() && speechModel() === 'whisper-turbo') {
    const box = $('cap-need');
    box.hidden = false;
    box.prepend(el('p', 'ai-hint', 'Large v3 Turbo is running on the CPU, which writes lines down slowly. Whisper Small (190 MB) is quicker on the CPU. You can pick it under Speech model if you want faster captions.'));
  }
  if (c.on && AI.capRunning && AI.capSame && !AI.capError) {
    const box = $('cap-need');
    box.hidden = false;
    box.prepend(el('p', 'ai-hint', `They're speaking ${langName(AI.capSame)}, which is already your caption language, so those lines are shown as spoken. To read them in another language, change Show captions in.`));
  }
  $('cap-live').hidden = !AI.lines.length;
  $('cap-arrange').querySelector('span').textContent = AI.arranging ? 'Done' : 'Move the caption box';
  $('cap-arrange').classList.toggle('primary', AI.arranging);
}

function showCaptionLine(cap) {
  if (cap) {
    const at = cap.id ? AI.lines.findIndex((l) => l.id === cap.id) : -1;   // a translation of a line already listed
    if (at >= 0) AI.lines[at] = cap; else AI.lines.push(cap);
    if (AI.lines.length > 4) AI.lines.shift();
  }
  const ul = $('cap-lines');
  ul.textContent = '';
  for (const l of AI.lines) {
    const li = el('li');
    li.append(el('span', 'ai-line-lang', String(l.lang || '').toUpperCase()));
    const t = el('span', 'ai-line-text', l.text);
    t.translate = false;   // what people said stays as it is
    li.append(t);
    if (l.original) { const o = el('span', 'ai-line-orig', l.original); o.translate = false; li.append(o); }
    if (!l.test) {
      const skip = el('button', 'ghost ai-line-skip', 'Skip');
      skip.title = "Don't caption this line again (for the game's own voice lines)";
      skip.addEventListener('click', () => skipLine(l));
      li.append(skip);
    }
    ul.append(li);
  }
  if (!AI.lines.length) { $('cap-live').hidden = true; return; }
  if (cap && typeof cap.delayMs === 'number' && cap.delayMs > 0) {
    const parts = [`speech ${(cap.asrMs / 1000).toFixed(1)} s`];
    if (cap.mtMs) parts.push(`translation ${(cap.mtMs / 1000).toFixed(1)} s`);
    $('cap-speed').textContent = `Last line ${(cap.delayMs / 1000).toFixed(1)} s after they stopped (${parts.join(', ')})`;
  }
  $('cap-live').hidden = false;
}

// the page lists finished lines only; the live words show in the caption box
aiApi.onCaption((cap) => { if (cap && cap.text && cap.final !== false) showCaptionLine(cap); });
aiApi.onOverlayReady(() => aiApi.overlay(overlayLook({ arrange: AI.arranging })).catch(() => {}));

$('cap-on').addEventListener('change', () => {
  state.captions.on = $('cap-on').checked;
  save();
  if (state.captions.on) startCaptions(); else { AI.startCapWhenReady = false; stopCaptions(); }
});
$('cap-app').addEventListener('change', () => { state.captions.app = $('cap-app').value; save(); restartCaptionsSoon(); });
$('cap-target').addEventListener('change', () => { state.captions.target = $('cap-target').value; save(); restartCaptionsSoon(); });
$('cap-source').addEventListener('change', () => { state.captions.source = $('cap-source').value; save(); showLikely(); restartCaptionsSoon(); });
$('cap-likely-add').addEventListener('change', () => {
  const v = $('cap-likely-add').value;
  if (!v) return;
  state.captions.likely = [...likelyLangs().filter((c) => c !== v), v].slice(0, 5);
  save(); showLikely(); restartCaptionsSoon();
});
$('cap-gpu').addEventListener('change', () => { state.captions.gpu = $('cap-gpu').checked; save(); buildModelRows(); restartCaptionsSoon(); });
$('cap-original').addEventListener('change', () => { state.captions.original = $('cap-original').checked; save(); aiApi.overlay(overlayLook()).catch(() => {}); });
for (const [id, key] of CAP_CHOICES) {
  $(id).addEventListener('click', (e) => {
    const b = e.target.closest('button');
    if (!b) return;
    state.captions[key] = key === 'lines' ? Number(b.dataset.value) : b.dataset.value;
    for (const x of $(id).children) x.classList.toggle('selected', x === b);
    save();
    if (key === 'wait') { showWaitNote(); restartCaptionsSoon(); return; }
    aiApi.overlay(overlayLook({ arrange: AI.arranging })).catch(() => {});
  });
}
// Which lines to leave out changes at once, without restarting captions
function sendSkip() { aiApi.captionsSkip(state.captions.skipGame, state.captions.skip); }
$('cap-skip-game').addEventListener('change', () => { state.captions.skipGame = $('cap-skip-game').checked; save(); sendSkip(); });
$('cap-skip').addEventListener('change', () => { state.captions.skip = $('cap-skip').value.slice(0, 400); save(); sendSkip(); });
// "Skip" on a listed line: that line (as it was heard, before translation) goes on the list
function skipLine(l) {
  const heard = String(l.original || l.text || '').replace(/[,;]/g, ' ').replace(/\s+/g, ' ').trim().replace(/[.!?]+$/, '');
  if (!heard) return;
  const list = state.captions.skip.split(',').map((x) => x.trim()).filter(Boolean);
  if (!list.some((x) => x.toLowerCase() === heard.toLowerCase())) list.push(heard);
  state.captions.skip = list.join(', ').slice(0, 400);
  $('cap-skip').value = state.captions.skip;
  save(); sendSkip();
  AI.lines = AI.lines.filter((x) => x !== l);
  showCaptionLine(null);
  toast(`“${heard}” won't be captioned again`);
}
$('cap-terms').addEventListener('change', () => {
  state.captions.terms = $('cap-terms').value.slice(0, 200);
  save();
  restartCaptionsSoon();
});
$('cap-test').addEventListener('click', () => {
  aiApi.testLine(overlayLook()).catch(() => {});
  toast('A test line shows in the caption box for 6 seconds');
});
$('cap-arrange').addEventListener('click', async () => {
  AI.arranging = !AI.arranging;
  const place = await aiApi.overlay(overlayLook({ arrange: AI.arranging })).catch(() => null);
  if (!AI.arranging && place && Number.isFinite(place.x)) { state.captions.pos = place; save(); }
  showCaptions();
});

// ---- voice commands ----------------------------------------------------------------------
async function loadCommands() {
  AI.commands = await aiApi.commands().catch(() => null);
  const s = await aiApi.sounds().catch(() => null);
  AI.sounds = (s && s.sounds) || [];
}

// Voices older versions had built in. A commands.json from then still lists them; they are skipped.
const OLD_VOICES = ['woman', 'goth mommy', 'man', 'girl', 'boy', 'grandma', 'grandpa', 'robot', 'monster', 'chipmunk', 'alien', 'ghost', 'phone', 'walkie', 'megaphone', 'cave'];

// The list the helper listens for: each command's phrases in the chosen language,
// "play {sound}" made once per file in the Sounds folder.
function commandList() {
  const lang = state.voice.lang;
  const out = [];
  AI.cmdById = {};
  for (const c of (AI.commands && AI.commands.commands) || []) {
    const phrases = (c.phrases && (c.phrases[lang] || [])) || [];
    if (!phrases.length || !c.id) continue;
    if (c.action === 'voice' && OLD_VOICES.includes(String(c.value).toLowerCase())) continue;
    if (phrases.some((p) => p.includes('{sound}'))) {
      AI.sounds.forEach((snd, i) => {
        const id = `${c.id}#${i}`;
        AI.cmdById[id] = Object.assign({}, c, { sound: snd });
        out.push({ id, phrases: phrases.map((p) => p.replace('{sound}', snd.name)) });
      });
      continue;
    }
    AI.cmdById[c.id] = c;
    out.push({ id: c.id, phrases });
  }
  for (const c of state.voice.custom || []) {
    const phrase = normPhrase(c.phrase);
    if (c.lang !== lang || !phrase || !c.steps.length) continue;
    const id = `custom.${c.id}`;
    AI.cmdById[id] = { id, action: 'custom', custom: c };
    out.push({ id, phrases: [phrase] });
  }
  return out;
}

function actionLabel(c) {
  switch (c.action) {
    case 'mute': return 'Mutes your mic';
    case 'unmute': return 'Unmutes your mic';
    case 'voice': return c.value === 'normal' ? 'Turns the voice changer off' : `Voice changer: ${c.value}`;
    case 'track': return { share: `Others hear the ${c.value} track`, stop: `Stops sharing the ${c.value} track`, up: `${c.value} track louder`, down: `${c.value} track quieter` }[c.do] || c.value;
    case 'record.start': return 'Starts recording (Documents\\Clarus\\Recordings)';
    case 'record.stop': return 'Stops recording';
    case 'captions.start': return 'Turns on live captions and translation';
    case 'captions.stop': return 'Turns off live captions and translation';
    case 'note': return 'Records a 10-second voice note';
    case 'media': return stepsLabel([{ do: c.value === 'spotify' ? 'spotify' : 'media', value: c.do }]);
    case 'play': return c.sound ? `Plays ${c.sound.name} to everyone` : 'Plays a sound';
    case 'custom': return stepsLabel(c.custom.steps);
    default: return c.action || '';
  }
}

function buildCommandList() {
  const ul = $('vc-cmds');
  ul.textContent = '';
  const list = commandList();
  const lang = state.voice.lang;
  const hasPlay = ((AI.commands && AI.commands.commands) || []).some((c) => c.action === 'play' && c.phrases && (c.phrases[lang] || []).length);
  for (const item of list) {
    const c = AI.cmdById[item.id];
    if (c.action === 'custom') continue;   // listed under My commands
    const li = el('li');
    li.dataset.id = item.id;
    const say = el('span', 'ai-cmd-say');
    say.append(el('strong', '', `“${item.phrases[0]}”`));
    if (item.phrases.length > 1) say.append(el('span', 'ai-cmd-alt', `or ${item.phrases.slice(1, 3).map((p) => `“${p}”`).join(', ')}`));
    li.append(say, el('span', 'ai-cmd-do', actionLabel(c)));
    ul.append(li);
  }
  if (hasPlay && !AI.sounds.length) {
    const li = el('li', 'ai-cmd-empty');
    li.append(el('span', 'ai-cmd-say', 'Play a sound'), el('span', 'ai-cmd-do', 'Put sound files in the Sounds folder, then press Reload'));
    ul.append(li);
  }
  if (!list.some((i) => AI.cmdById[i.id].action !== 'custom')) ul.append(el('li', 'ai-cmd-empty', `No commands for ${langName(lang)} yet. Press Edit commands to add some.`));
  buildMyCommands();
}

function wakeCfg() {
  const v = state.voice;
  return { lang: v.lang, threshold: SENSE[v.sense].threshold, match: SENSE[v.sense].match, hide: v.hide, hideWord: v.hide && v.hideWord, commands: commandList() };
}

async function startVoice() {
  AI.vcError = '';
  AI.unknown = null;   // the helper reports the words its model doesn't know once it has started
  if (missing(vcNeeds()).length) {
    download(missing(vcNeeds()), 'voice');
    showVoice();
    return;
  }
  AI.vcStarting = true;
  showVoice();
  try {
    await aiApi.wakeStart(wakeCfg());
  } catch (err) {
    AI.vcStarting = false;
    AI.vcError = String(err);
  }
  showVoice();
}

function stopVoice() {
  AI.vcRunning = false;
  AI.vcStarting = false;
  AI.enroll = null;
  AI.testing = false;
  aiApi.wakeStop();
  showVoice();
}

function restartVoiceSoon() {
  buildCommandList();
  if (state.voice.on && (AI.vcRunning || AI.vcStarting)) startVoice();   // wake.start replaces the old settings
  showVoice();
}

function showVoice() {
  if (!AI.ready) return;
  const v = state.voice;
  $('vc-on').checked = v.on;
  let s = 'Off';
  if (v.on) {
    if (AI.vcError) s = 'Problem';
    else if (missing(vcNeeds()).some((id) => AI.progress[id])) s = 'Downloading';
    else if (AI.vcStarting) s = 'Starting…';
    else if (AI.vcRunning) s = state.running ? 'Listening for “Clarus”' : 'Waiting for the mic';
    else s = 'On';
  }
  $('vc-state').textContent = s;
  $('vc-card').classList.toggle('running', v.on && AI.vcRunning);
  showNeed('vc-need', vcNeeds(), 'Voice commands', 'voice');
  if (AI.vcError) {
    const box = $('vc-need');
    box.hidden = false;
    box.prepend(el('div', 'ai-err ai-err-box', AI.vcError));
  }
  // teach your voice
  const e = AI.enroll;
  $('vc-voice').classList.toggle('active', !!e);
  $('vc-voice').classList.toggle('done', AI.hasVoice && !e);
  if (e) {
    $('vc-voice-title').textContent = e.n >= e.of ? 'Saving…' : `Say “Clarus” (${e.n + 1} of ${e.of})`;
    $('vc-voice-text').textContent = e.msg || 'Say it the way you normally would, with a short pause after each one.';
    $('vc-teach').querySelector('span').textContent = 'Listening…';
    $('vc-teach').disabled = true;
  } else {
    $('vc-voice-title').textContent = AI.hasVoice ? 'Clarus knows your voice' : 'Teach Clarus your voice';
    $('vc-voice-text').textContent = AI.hasVoice
      ? 'It answers your voice only, so teammates or the game saying a word close to “Clarus” won\'t set it off.'
      : 'Say “Clarus” 4 times. Clarus then answers your voice only, so a teammate or the game saying something close to it won\'t set it off.';
    $('vc-teach').querySelector('span').textContent = AI.hasVoice ? 'Teach again' : 'Start';
    $('vc-teach').disabled = false;
  }
  $('vc-forget').hidden = !AI.hasVoice || !!e;
  $('vc-test').disabled = AI.testing;
  $('vc-test').querySelector('span').textContent = AI.testing ? 'Listening…' : 'Test';
  showTest();
}

function showTest() {
  const box = $('vc-test-out');
  const t = AI.test;
  box.hidden = !t;
  if (!t) return;
  box.className = `ai-test ${t.kind}`;
  box.textContent = t.text;
  for (const li of [...$('vc-cmds').children, ...$('vc-mine').children]) li.classList.toggle('hit', !!t.id && li.dataset.id === t.id);
}

// ---- your own commands ("My commands") ----------------------------------------------------
// Each is { id, lang, phrase, steps: [{ do, value }] }, kept in settings.voice.custom. The phrase is
// what you say after "Clarus", in the command language it was made for.
const MAX_STEPS = 6;

function cleanCustom(list) {
  if (!Array.isArray(list)) return [];
  const known = new Set(STEP_TYPES.map((t) => t.do));
  return list.filter((c) => c && typeof c.phrase === 'string' && Array.isArray(c.steps)).slice(0, 50).map((c) => ({
    id: typeof c.id === 'string' && c.id ? c.id.slice(0, 20) : Math.random().toString(36).slice(2, 10),
    lang: typeof c.lang === 'string' ? c.lang : 'en',
    phrase: c.phrase.slice(0, 60),
    steps: c.steps.filter((st) => st && known.has(st.do)).slice(0, MAX_STEPS)
      .map((st) => ({ do: st.do, value: typeof st.value === 'string' ? st.value.slice(0, 400) : '' })),
  }));
}

// "Clarus, Gaming mode!" -> "gaming mode": what the helper listens for after the wake word.
function normPhrase(text) {
  return String(text || '').toLowerCase()
    .replace(/[^\p{L}\p{N}'\s]/gu, ' ')
    .replace(/\s+/g, ' ').trim()
    .replace(/^(clarus|claris|كلاروس)\s+/u, '');
}

const trackChoices = () => (state.tracks && state.tracks.length ? state.tracks : TRACKS).map((t) => [t.name, t.name]);

const MEDIA = [['play', 'Play'], ['pause', 'Pause'], ['next', 'Next song or video'], ['previous', 'Previous song or video']];
const SPOTIFY = [['play', 'Play'], ['pause', 'Pause'], ['next', 'Next song'], ['previous', 'Previous song']];

const STEP_TYPES = [
  { do: 'mute', name: 'Mute my mic', label: () => 'mutes your mic' },
  { do: 'unmute', name: 'Unmute my mic', label: () => 'unmutes your mic' },
  { do: 'effect.on', name: 'Turn an effect on', choices: () => CARDS.filter((c) => c.enable).map((c) => [c.enable.param, c.title]), label: (n) => `turns ${n} on` },
  { do: 'effect.off', name: 'Turn an effect off', choices: () => CARDS.filter((c) => c.enable).map((c) => [c.enable.param, c.title]), label: (n) => `turns ${n} off` },
  { do: 'preset', name: 'Use a style', choices: () => CARDS.filter((c) => c.presets).flatMap((c) => c.presets.map((pr) => [`${c.icon}:${pr.name}`, `${c.title}: ${pr.name}`])), label: (n) => `uses ${n}` },
  { do: 'voice', name: 'Change my voice', choices: () => [['normal', 'Normal (voice changer off)'], ...AIV.voices.map((v) => [v.name, v.name])], label: (n, v) => (v === 'normal' ? 'turns the voice changer off' : `changes your voice to ${n}`) },
  { do: 'mic', name: 'Switch microphone', choices: () => state.devices.inputs.map((n) => [n, n]), label: (n) => `switches to ${n}` },
  { do: 'track.share', name: 'Let others hear a track', choices: trackChoices, label: (n) => `lets others hear the ${n} track` },
  { do: 'track.stop', name: 'Stop sharing a track', choices: trackChoices, label: (n) => `stops sharing the ${n} track` },
  { do: 'media', name: 'Control music and videos', choices: () => MEDIA, label: (n) => `presses “${n}” in any player: Spotify, YouTube, VLC…` },
  { do: 'spotify', name: 'Control Spotify', choices: () => SPOTIFY, label: (n) => `presses “${n}” in Spotify` },
  { do: 'captions.start', name: 'Start live captions', label: () => 'starts live captions' },
  { do: 'captions.stop', name: 'Stop live captions', label: () => 'stops live captions' },
  { do: 'record.start', name: 'Start recording', label: () => 'starts recording' },
  { do: 'record.stop', name: 'Stop recording', label: () => 'stops recording' },
  { do: 'open', name: 'Open a program', pick: true, label: (n) => `opens ${n}` },
];
const stepType = (d) => STEP_TYPES.find((t) => t.do === d);
const fileName = (path) => String(path || '').split(/[\\/]/).pop().replace(/\.(exe|lnk|bat|cmd|url)$/i, '');

function stepLabel(step) {
  const t = stepType(step.do);
  if (!t) return '';
  let name = step.value;
  if (t.pick) name = fileName(step.value);
  else if (t.choices) { const hit = t.choices().find(([v]) => v === step.value); name = hit ? hit[1] : step.value; }
  return t.label(name, step.value);
}

// "Turns Denoiser on, then opens Discord"
function stepsLabel(steps) {
  const text = steps.map((s) => tr(stepLabel(s))).join(tr(', then '));
  return text.charAt(0).toLocaleUpperCase(document.documentElement.lang) + text.slice(1);
}

// A step as the same kind of action the built-in commands use.
function stepAction(step) {
  switch (step.do) {
    case 'track.share': return { action: 'track', value: step.value, do: 'share' };
    case 'track.stop': return { action: 'track', value: step.value, do: 'stop' };
    case 'media': return { action: 'media', do: step.value };
    case 'spotify': return { action: 'media', value: 'spotify', do: step.value };
    default: return { action: step.do, value: step.value };
  }
}

function buildMyCommands() {
  const ul = $('vc-mine');
  ul.textContent = '';
  const lang = state.voice.lang;
  const mine = (state.voice.custom || []).filter((c) => c.lang === lang);
  for (const c of mine) {
    const li = el('li');
    li.dataset.id = `custom.${c.id}`;
    const say = el('span', 'ai-cmd-say');
    say.append(el('strong', '', `“Clarus, ${normPhrase(c.phrase)}”`));
    const unknown = AI.unknown && AI.unknown[`custom.${c.id}`];
    if (unknown) say.append(el('span', 'ai-cmd-warn', `Clarus can't hear the word “${unknown}” yet, so this command won't work. Try other words.`));
    const right = el('span', 'ai-cmd-do', stepsLabel(c.steps));
    const edit = el('button', 'ghost ai-cmd-edit', 'Edit');
    edit.addEventListener('click', () => editMyCommand(c));
    li.append(say, right, edit);
    ul.append(li);
  }
  ul.hidden = !mine.length;
  $('vc-mine-empty').hidden = !!mine.length || !$('vc-mine-edit').hidden;
}

// The phrases already taken in this language: built-in commands, and your other commands.
function takenPhrases(skipId) {
  const taken = new Map();
  for (const item of commandList()) {
    const c = AI.cmdById[item.id];
    if (c.action === 'custom' && c.custom.id === skipId) continue;
    for (const p of item.phrases) taken.set(normPhrase(p), c.action === 'custom' ? 'one of your commands' : `a built-in command (${actionLabel(c)})`);
  }
  return taken;
}

function editMyCommand(existing) {
  const box = $('vc-mine-edit');
  const draft = existing
    ? { id: existing.id, lang: existing.lang, phrase: existing.phrase, steps: existing.steps.map((st) => ({ ...st })) }
    : { id: Math.random().toString(36).slice(2, 10), lang: state.voice.lang, phrase: '', steps: [{ do: 'mute', value: '' }] };
  box.hidden = false;
  $('vc-add').disabled = true;
  $('vc-mine-empty').hidden = true;

  function close() {
    box.hidden = true;
    box.textContent = '';
    $('vc-add').disabled = false;
    buildMyCommands();
  }

  function render(message, kind) {
    box.textContent = '';
    box.append(el('strong', 'ai-mine-title', existing ? 'Edit your command' : 'New command'));

    const sayRow = el('label', 'ai-mine-say');
    sayRow.append(el('span', 'ai-mine-label', 'When I say'));
    const field = el('div', 'ai-mine-field');
    field.append(el('span', 'ai-mine-wake', 'Clarus,'));
    const input = el('input');
    input.type = 'text';
    input.maxLength = 60;
    input.placeholder = 'gaming mode';
    input.value = normPhrase(draft.phrase);
    input.spellcheck = false;
    input.addEventListener('input', () => { draft.phrase = input.value; });
    field.append(input);
    sayRow.append(field);
    box.append(sayRow);
    box.append(el('p', 'ai-hint', `Say it in ${langName(draft.lang)}, the command language above. Common words work best, and 2 or 3 words are easier to hear than 1.`));
    // Vosk knows Chinese and Japanese word by word, and people write them without spaces
    const spaced = { zh: '打开 游戏', ja: 'ゲーム 開始' }[draft.lang];
    if (spaced) box.append(el('p', 'ai-hint', `Put spaces between the words, as in “${spaced}”.`));

    box.append(el('span', 'ai-mine-label', 'Clarus will'));
    const list = el('ol', 'ai-mine-steps');
    draft.steps.forEach((step, i) => {
      const li = el('li');
      const kindSel = el('select');
      for (const t of STEP_TYPES) {
        const o = el('option', '', t.name);
        o.value = t.do;
        kindSel.append(o);
      }
      kindSel.value = step.do;
      kindSel.addEventListener('change', () => { step.do = kindSel.value; step.value = ''; render(); });
      li.append(kindSel);
      const t = stepType(step.do);
      if (t.choices) {
        const valSel = el('select');
        const choices = t.choices();
        if (!choices.length) valSel.append(el('option', '', 'Nothing to pick yet'));
        for (const [v, n] of choices) {
          const o = el('option', '', n);
          o.value = v;
          valSel.append(o);
        }
        if (!choices.some(([v]) => v === step.value)) step.value = choices.length ? choices[0][0] : '';
        valSel.value = step.value;
        valSel.addEventListener('change', () => { step.value = valSel.value; });
        li.append(valSel);
      } else if (t.pick) {
        const pick = el('button', 'ghost', step.value ? fileName(step.value) : 'Pick a program…');
        pick.title = step.value || 'Only a program you pick here can be opened by this command.';
        pick.addEventListener('click', async () => {
          const path = await aiApi.pickProgram().catch(() => null);
          if (path) { step.value = path; render(); }
        });
        li.append(pick);
      }
      if (draft.steps.length > 1) {
        const del = el('button', 'ghost ai-mine-x', '×');
        del.title = 'Remove this step';
        del.setAttribute('aria-label', 'Remove this step');
        del.addEventListener('click', () => { draft.steps.splice(i, 1); render(); });
        li.append(del);
      }
      list.append(li);
    });
    box.append(list);
    if (draft.steps.length < MAX_STEPS) {
      const more = el('button', 'ghost ai-mine-more', '+ Add another step');
      more.addEventListener('click', () => { draft.steps.push({ do: 'effect.on', value: '' }); render(); });
      box.append(more);
    }

    if (message) box.append(el('div', `ai-mine-msg ${kind || 'bad'}`, message));

    const actions = el('div', 'ai-actions');
    const saveBtn = el('button', 'primary', 'Save');
    saveBtn.addEventListener('click', () => {
      const phrase = normPhrase(draft.phrase);
      if (!phrase) { render('Type the words you will say after “Clarus”.'); return; }
      if (phrase.split(' ').length > 6) { render('Keep it to 6 words or fewer, so Clarus hears it reliably.'); return; }
      const clash = takenPhrases(draft.id).get(phrase);
      if (clash) { render(`“Clarus, ${phrase}” is already ${clash}. Pick other words.`); return; }
      const empty = draft.steps.find((st) => (stepType(st.do).choices || stepType(st.do).pick) && !st.value);
      if (empty) { render(stepType(empty.do).pick ? 'Pick the program to open.' : `Pick what “${stepType(empty.do).name}” should use.`); return; }
      const list2 = state.voice.custom.filter((c) => c.id !== draft.id);
      list2.push({ id: draft.id, lang: draft.lang, phrase, steps: draft.steps });
      state.voice.custom = list2;
      save();
      close();
      restartVoiceSoon();
      if (!state.voice.on) toast(`Saved. Turn on voice commands to use “Clarus, ${phrase}”.`);
    });
    const cancel = el('button', 'ghost', 'Cancel');
    cancel.addEventListener('click', close);
    actions.append(saveBtn, cancel);
    if (existing) {
      const del = el('button', 'ghost danger', 'Delete');
      del.addEventListener('click', () => {
        state.voice.custom = state.voice.custom.filter((c) => c.id !== existing.id);
        save();
        close();
        restartVoiceSoon();
      });
      actions.append(del);
    }
    box.append(actions);
  }
  render();
  box.querySelector('input').focus();
}

$('vc-add').addEventListener('click', () => editMyCommand(null));

// ---- carrying out a command ---------------------------------------------------------------
let aiTone = null;
function aiBeep(ok) {
  try {
    aiTone = aiTone || new AudioContext();
    if (aiTone.state === 'suspended') aiTone.resume();
    const notes = ok ? [[880, 0.11]] : [[330, 0.09], [262, 0.12]];
    let t = aiTone.currentTime + 0.01;
    for (const [freq, len] of notes) {
      const osc = aiTone.createOscillator();
      const gain = aiTone.createGain();
      osc.type = 'sine';
      osc.frequency.value = freq;
      gain.gain.setValueAtTime(0.0001, t);
      gain.gain.exponentialRampToValueAtTime(0.2, t + 0.01);
      gain.gain.exponentialRampToValueAtTime(0.0001, t + len);
      osc.connect(gain).connect(aiTone.destination);
      osc.start(t);
      osc.stop(t + len + 0.01);
      t += len + 0.04;
    }
  } catch (err) {
    console.warn('Beep not available:', err.message);
  }
}

function setVoice(name) {
  if (name === 'normal') { setParam('changer.enabled', false); return true; }
  const voice = AIV.voices.find((v) => v.name.toLowerCase() === String(name).toLowerCase());
  if (!voice || !aiPartsReady()) return false;
  aiVoicePick(voice.name);
  return true;
}

function trackAction(name, what) {
  let i = state.tracks.findIndex((t) => t.name.toLowerCase() === String(name).toLowerCase());
  if (i < 0) i = TRACKS.findIndex((t) => t.name.toLowerCase() === String(name).toLowerCase());
  if (i < 0) return false;
  const t = state.tracks[i];
  const share = streamIsMic() ? 'stream' : 'send';   // in streamer mode the stream mix can be what others hear
  if (what === 'share') t[share] = true;
  else if (what === 'stop') t[share] = false;
  else if (what === 'up') { t.gain = Math.min(FADER.max, t.gain + 6); t.mute = false; }
  else if (what === 'down') t.gain = Math.max(FADER.min, t.gain - 6);
  else return false;
  sendTracks();
  save();
  showMixer();
  return true;
}

async function runCommand(id) {
  const c = AI.cmdById[id];
  if (!c) return false;
  return runAction(c);
}

async function runAction(c) {
  switch (c.action) {
    case 'custom': {
      // your own command: its steps one after the other; a step that can't be done doesn't stop the rest
      let ok = true;
      for (const step of c.custom.steps) {
        const done = await runAction(stepAction(step)).catch(() => false);
        ok = ok && done;
      }
      return ok;
    }
    case 'effect.on':
    case 'effect.off': {
      if (!CARDS.some((card) => card.enable && card.enable.param === c.value)) return false;
      setParam(c.value, c.action === 'effect.on');
      return true;
    }
    case 'preset': {
      const [icon, name] = String(c.value).split(':');
      const card = CARDS.find((x) => x.icon === icon && x.presets);
      const preset = card && card.presets.find((x) => x.name === name);
      if (!preset) return false;
      setParams({ ...preset.values, ...(card.enable ? { [card.enable.param]: true } : {}) });
      return true;
    }
    case 'mic':
      if (state.input === c.value) return true;
      if (!state.devices.inputs.includes(c.value)) return false;
      chooseDevice('input', c.value);
      return true;
    case 'open':
      try {
        await aiApi.openProgram(c.value);
        return true;
      } catch (err) {
        toast(String(err));
        return false;
      }
    case 'media':   // Spotify, or whatever is playing (media.rs)
      try {
        await aiApi.media(c.do, c.value);
        return true;
      } catch (err) {
        toast(String(err));
        return false;
      }
    case 'mute':
      if (!state.running) return false;
      if (!state.muted) toggleMute(false);
      return true;
    case 'unmute':
      if (!state.running) return false;
      if (state.muted) toggleMute(false);
      return true;
    case 'voice': return setVoice(c.value);
    case 'track': return trackAction(c.value, c.do);
    case 'record.start': {
      if (!state.running || state.recording) return !!state.recording;
      const path = await aiApi.notePath('recording');
      api.send({ cmd: 'record.start', path, raw: state.recordRaw });
      toast('Recording. Say “Clarus, stop recording” to stop.');
      return true;
    }
    case 'record.stop':
      if (!state.recording) return false;
      api.send({ cmd: 'record.stop' });
      return true;
    case 'captions.start':
      if (LINUX) return false;
      if (state.captions.on) return true;
      state.captions.on = true;
      $('cap-on').checked = true;
      save();
      startCaptions();
      toast('Live captions on. Say “Clarus, stop captions” to turn them off.');
      return true;
    case 'captions.stop':
      if (!state.captions.on) return false;
      state.captions.on = false;
      $('cap-on').checked = false;
      AI.startCapWhenReady = false;
      save();
      stopCaptions();
      toast('Live captions off');
      return true;
    case 'note': {
      if (!state.running) return false;
      const path = await aiApi.notePath('note');
      // friends don't hear a note to yourself
      if (state.voice.hide && !state.muted) { api.send({ cmd: 'set', param: 'mute', value: true }); AI.noteMuted = true; }
      api.send({ cmd: 'note.start', path, seconds: 10 });
      toast('Taking a 10-second voice note');
      return true;
    }
    case 'play':
      if (!c.sound) return false;
      api.send({ cmd: 'sound.play', path: c.sound.path, volume: 0.8 });
      return true;
    default:
      return false;
  }
}

// From the engine: notes end by themselves after 10 seconds
function aiEngineEvent(msg) {
  if (msg.event === 'noteSaved') {
    if (AI.noteMuted) { api.send({ cmd: 'set', param: 'mute', value: state.muted }); AI.noteMuted = false; }
    aiBeep(true);
    toast('Note saved in Documents\\Clarus\\Notes');
  } else if (msg.event === 'apps') {
    setTimeout(() => { if (AI.ready) fillAppPicker(); }, 0);
  } else if (msg.event === 'started' || msg.event === 'stopped' || msg.event === 'engineExit') {
    setTimeout(showVoice, 0);   // renderer.js updates state.running right after this
  }
}

function aiEngineReady() {
  aiApi.engineReady();
}

aiApi.onEvent(async (msg) => {
  switch (msg.event) {
    case 'captions.started':
      AI.capStarting = false; AI.capRunning = true; AI.capError = ''; AI.capWaiting = '';
      break;
    case 'captions.stopped':
      AI.capRunning = false;
      break;
    case 'captions.error':
      AI.capStarting = false; AI.capRunning = false;
      if (msg.code === 'notRunning' && state.captions.on) {
        AI.capWaiting = msg.apps || state.captions.app;   // try again until it opens
        clearTimeout(AI.capRetry);
        AI.capRetry = setTimeout(() => { if (state.captions.on && AI.capWaiting) startCaptions(); }, 10000);
      } else {
        AI.capError = msg.message || 'Captions stopped.';
      }
      break;
    case 'translator.ready':
      AI.mtError = '';
      showCaptions();
      break;
    case 'translator.error':
      AI.mtError = msg.message || 'Translation stopped, so captions show the original words.';
      showCaptions();
      break;
    case 'wake.ready':
      AI.vcStarting = false; AI.vcRunning = true; AI.vcError = '';
      break;
    case 'wake.unknown':   // phrases with a word the speech model doesn't know (it can't hear those)
      AI.unknown = {};
      for (const p of msg.phrases || []) if (p && p.id) AI.unknown[String(p.id)] = String(p.word || '');
      buildMyCommands();
      break;
    case 'wake.error':
      AI.vcStarting = false; AI.vcRunning = false;
      AI.vcError = msg.message || 'Voice commands could not start.';
      break;
    case 'command':
      AI.testing = false;
      if (msg.test) {
        const c = AI.cmdById[msg.id];
        AI.test = { kind: 'good', id: msg.id, text: `Heard “${msg.heard || msg.phrase}”: ${c ? actionLabel(c) : msg.id}. (A test, so nothing was done.)` };
      } else {
        const ok = await runCommand(msg.id);
        aiBeep(ok);
      }
      break;
    case 'command.fail':
      AI.testing = false;
      if (msg.test) AI.test = { kind: 'bad', text: msg.heard ? `Heard “${msg.heard}”, which isn't on the list.` : "Didn't hear a command. Press Test and say one within 2 seconds." };
      else aiBeep(false);
      break;
    case 'command.cancel':   // "Clarus" was heard by mistake and nothing followed: carry on quietly
      break;
    case 'enroll.started':
      AI.enroll = { n: 0, of: msg.of || 4 };
      break;
    case 'enroll.take':
      AI.enroll = { n: msg.n, of: msg.of, msg: msg.ok ? 'Got it.' : "That one was too quiet or too long. Say just “Clarus”." };
      break;
    case 'enroll.done':
      AI.enroll = null; AI.hasVoice = true;
      aiBeep(true);
      toast('Clarus knows your voice now');
      break;
    case 'enroll.error':
      AI.enroll = null;
      AI.vcError = msg.message || "Couldn't learn your voice. Try again in a quieter moment.";
      break;
    case 'overlay.fullscreen':   // a game in exclusive fullscreen: nothing can show over it
      AI.capFullscreen = true;
      showCaptions();
      break;
    case 'captions.sameLanguage':   // they speak the caption language already: shown as spoken
      AI.capSame = msg.lang || '';
      showCaptions();
      break;
    case 'captions.slow':
      AI.capSlow = msg.message || '';
      showCaptions();
      break;
    case 'captions.model':
      AI.capModelNote = `Speech runs on the CPU, so captions use ${modelName(msg.used)} instead of ${modelName(msg.wanted)} to keep up.`;
      showCaptions();
      break;
    case 'gpuFallback':
      AI.gpuHelperMissing = "the graphics card helper couldn't start on this PC (no Vulkan driver?).";
      break;
    case 'helperExit':
      if (msg.asked) break;   // Clarus replaced or stopped it on purpose
      if (AI.capRunning || AI.vcRunning) {
        AI.capRunning = false; AI.vcRunning = false;
        AI.helperRestarts = (AI.helperRestarts || 0) + 1;
        if (AI.helperRestarts <= 2) {
          setTimeout(() => { if (state.voice.on) startVoice(); if (state.captions.on) startCaptions(); }, 1500);
        } else {
          AI.capError = AI.vcError = 'The AI helper stopped. Turn the switch off and on to try again.';
        }
      }
      break;
    default:
      return;
  }
  showCaptions();
  showVoice();
});

$('vc-on').addEventListener('change', () => {
  state.voice.on = $('vc-on').checked;
  save();
  if (state.voice.on) startVoice(); else { AI.startVcWhenReady = false; stopVoice(); }
});
$('vc-lang').addEventListener('change', () => {
  state.voice.lang = $('vc-lang').value;
  save();
  AI.test = null;
  if (state.voice.on && missing(vcNeeds()).length) { download(missing(vcNeeds()), 'voice'); }
  restartVoiceSoon();
});
$('vc-sense').addEventListener('click', (e) => {
  const b = e.target.closest('button');
  if (!b) return;
  state.voice.sense = b.dataset.value;
  for (const x of $('vc-sense').children) x.classList.toggle('selected', x === b);
  save();
  restartVoiceSoon();
});
$('vc-hide').addEventListener('change', () => {
  state.voice.hide = $('vc-hide').checked;
  // hiding the word only works while commands are hidden, so it goes off too
  if (!state.voice.hide && state.voice.hideWord) { state.voice.hideWord = false; $('vc-hideword').checked = false; }
  save();
  restartVoiceSoon();
});
$('vc-hideword').addEventListener('change', () => {
  state.voice.hideWord = $('vc-hideword').checked;
  if (state.voice.hideWord && !state.voice.hide) { state.voice.hide = true; $('vc-hide').checked = true; }
  save();
  restartVoiceSoon();
});
$('vc-teach').addEventListener('click', () => {
  if (!state.voice.on || !AI.vcRunning) { AI.vcError = 'Turn voice commands on first, with your mic running.'; showVoice(); return; }
  AI.vcError = '';
  AI.enroll = { n: 0, of: 4 };
  aiApi.wakeAction('enroll');
  showVoice();
});
$('vc-forget').addEventListener('click', () => { aiApi.wakeAction('forget'); AI.hasVoice = false; showVoice(); });
$('vc-test').addEventListener('click', () => {
  if (!state.voice.on || !AI.vcRunning) { AI.test = { kind: 'bad', text: 'Turn voice commands on first, with your mic running.' }; showVoice(); return; }
  AI.testing = true;
  AI.test = { kind: 'wait', text: 'Say a command now, without “Clarus”…' };
  aiApi.wakeAction('listen');
  showVoice();
});
$('vc-edit').addEventListener('click', () => aiApi.openCommands());
$('vc-reload').addEventListener('click', async () => {
  await loadCommands();
  fillVoskLangs();
  restartVoiceSoon();
  toast('Commands reloaded');
});
$('vc-sounds').addEventListener('click', () => aiApi.openFolder('sounds'));
$('vc-notes').addEventListener('click', () => aiApi.openFolder('notes'));

// When the page opens: programs and sounds may have changed
async function aiShow() {
  if (!AI.ready) return;
  fillAppPicker();
  const before = AI.sounds.length;
  const s = await aiApi.sounds().catch(() => null);
  AI.sounds = (s && s.sounds) || AI.sounds;
  if (AI.sounds.length !== before) restartVoiceSoon();
  showCaptions();
  showVoice();
}
