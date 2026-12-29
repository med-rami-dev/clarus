// AI voices (RVC) in the Voice changer card. The voice files you add live in
// %LOCALAPPDATA%\Clarus\voices (voices.rs); the engine runs the chosen one
// (engine/Source/AiVoice.h) on the graphics card or the CPU. These are the only voices the
// voice changer has: its effect is always 16 (AI_EFFECT). Clarus ships no voices; a short
// guide (aiVoiceGuide) has the own-risk notice, the download of the two shared parts and the
// steps to add a voice from a site that lists some.
'use strict';

const AI_EFFECT = 16;
const AIV_PARTS = ['rvc-hubert', 'rvc-rmvpe'];
const AIV_DELAYS = [['low', 'Low', 0.08], ['normal', 'Normal', 0.12], ['steady', 'Steady', 0.2]];
// On Linux the AI voices run on the CPU only (the graphics card part needs DirectML)
const AIV_DEVICES = LINUX ? [['cpu', 'CPU']] : [['auto', 'Auto'], ['gpu', 'Graphics card'], ['cpu', 'CPU']];

const AIV = {
  voices: [],        // [{ name, sizeMb, hasIndex }]
  loadedKey: '',     // what the engine has loaded ('' = nothing)
  status: { state: 'off' },
  progress: {},      // download progress of the two parts
  error: '',
  sentPitch: null,
  ui: null,
};

function aiVoiceLoad(saved) {
  const a = saved.aiVoice || {};
  state.aiVoice = {
    voice: typeof a.voice === 'string' ? a.voice : '',
    pitch: Number.isFinite(a.pitch) ? Math.max(-24, Math.min(24, a.pitch)) : 0,
    delay: AIV_DELAYS.some(([k]) => k === a.delay) ? a.delay : 'normal',
    device: AIV_DEVICES.some(([k]) => k === a.device) ? a.device : AIV_DEVICES[0][0],
  };
  api.voices.list().then((list) => { AIV.voices = list || []; aiVoiceShow(); aiVoiceSync(); }).catch(() => {});
}

const aiVoiceOn = () => !!state.params['changer.enabled'];
const aiPartsReady = () => AIV_PARTS.every((id) => typeof AI !== 'undefined' && AI.models[id] && AI.models[id].installed);
const aiPartsMb = () => AIV_PARTS.reduce((t, id) => t + ((typeof AI !== 'undefined' && AI.models[id] && AI.models[id].sizeMb) || 0), 0) || 354;

/** The voice the engine should run now, as a key that changes when it has to load again. */
function aiVoiceWanted() {
  const a = state.aiVoice;
  if (!aiVoiceOn() || !aiPartsReady() || !AIV.voices.some((v) => v.name === a.voice)) return '';
  return `${a.voice}|${a.device}|${a.delay}`;
}

/** Loads or unloads the voice in the engine so it matches what is picked. */
async function aiVoiceSync() {
  const a = state.aiVoice;
  if (AIV.sentPitch !== a.pitch) {
    AIV.sentPitch = a.pitch;
    api.send({ cmd: 'set', param: 'aivoice.pitch', value: a.pitch });
  }
  const want = aiVoiceWanted();
  if (want === AIV.loadedKey) return;
  AIV.loadedKey = want;
  if (!want) {
    api.send({ cmd: 'aivoice.unload' });
    AIV.status = { state: 'off' };
    aiVoiceShow();
    return;
  }
  try {
    const paths = await api.voices.paths(a.voice);
    if (AIV.loadedKey !== want) return;   // changed again while waiting
    const chunk = (AIV_DELAYS.find(([k]) => k === a.delay) || AIV_DELAYS[1])[2];
    AIV.status = { state: 'loading', device: a.device === 'cpu' ? 'cpu' : 'gpu' };
    api.send({ cmd: 'aivoice.load', ...paths, device: a.device, chunk });
  } catch (err) {
    AIV.loadedKey = '';
    AIV.status = { state: 'error', message: String(err) };
  }
  aiVoiceShow();
}

/** Engine events: "aivoice" with state loading / ready / error / slow / off. */
function aiVoiceEngineEvent(msg) {
  if (msg.event === 'ready') {   // the engine (re)started: it has no voice loaded
    AIV.loadedKey = '';
    AIV.sentPitch = null;
    setTimeout(aiVoiceSync, 300);
    return;
  }
  if (msg.event !== 'aivoice') return;
  if (msg.state === 'key') return;
  if (msg.state === 'slow') AIV.status = { ...AIV.status, slow: true };
  else AIV.status = msg;
  if (msg.state === 'error') AIV.loadedKey = '';   // pressing the voice again tries again
  aiVoiceShow();
}

function aiVoicePick(name) {
  state.aiVoice.voice = name;
  save();
  if (state.params['changer.effect'] !== AI_EFFECT) setParam('changer.effect', AI_EFFECT);
  if (!state.params['changer.enabled']) setParam('changer.enabled', true);
  aiVoiceSync();
  aiVoiceShow();
}

async function aiVoiceAdd() {
  if (!state.voiceRiskRead) { aiVoiceGuide(); return; }
  AIV.error = '';
  try {
    const r = await api.voices.add();
    AIV.voices = (r && r.voices) || AIV.voices;
    if (r && r.added && r.added.length) aiVoicePick(r.added[0]);
  } catch (err) {
    AIV.error = String(err);
  }
  aiVoiceShow();
}

async function aiVoiceRemove(name) {
  AIV.voices = (await api.voices.remove(name)) || [];
  if (state.aiVoice.voice === name) {
    state.aiVoice.voice = '';
    save();
    aiVoiceSync();
  }
  aiVoiceShow();
}

function aiVoiceGetParts() {
  for (const id of AIV_PARTS) {
    if (!(AI.models[id] && AI.models[id].installed) && !AIV.progress[id]) {
      AIV.progress[id] = { got: 0, total: 0 };
      api.ai.download(id);
    }
  }
  aiVoiceShow();
}

api.ai.onProgress((p) => {
  if (!p || !AIV_PARTS.includes(p.id)) return;
  if (p.done) {
    delete AIV.progress[p.id];
    if (typeof AI !== 'undefined') {
      if (p.model) AI.models[p.id] = p.model;
      else if (AI.models[p.id]) AI.models[p.id].installed = true;
    }
    aiVoiceSync();
  } else if (p.error) {
    delete AIV.progress[p.id];
    AIV.error = p.cancelled ? '' : `Download failed: ${p.error}`;
  } else {
    AIV.progress[p.id] = { got: p.got || 0, total: p.total || 0 };
  }
  aiVoiceShow();
});

// ---- the panel ----------------------------------------------------------------------
function buildAiVoices() {
  const el = (tag, cls, text) => { const e = document.createElement(tag); if (cls) e.className = cls; if (text) e.textContent = text; return e; };
  const box = el('section', 'aiv');

  const setup = el('div', 'aiv-setup');
  const start = el('button', 'primary', 'Set up');
  start.addEventListener('click', () => aiVoiceGuide());
  setup.append(el('span', 'aiv-setup-text', 'Add a voice to get started.'), start);

  const ownHead = el('div', 'aiv-own');
  const add = el('button', 'aiv-add');
  add.append(uicon('plus-small'), el('span', '', 'Add voice'));
  add.title = 'Add an RVC voice file (.pth). Pick its .index file along with it if it has one.';
  add.addEventListener('click', aiVoiceAdd);
  const help = el('button', 'aiv-help');
  help.append(uicon('info'));
  help.title = 'How to add a voice';
  help.setAttribute('aria-label', 'How to add a voice');
  help.addEventListener('click', () => aiVoiceGuide());
  const options = el('button', 'aiv-help');
  options.append(uicon('settings'));
  options.title = 'Settings';
  options.setAttribute('aria-label', 'Settings');
  options.addEventListener('click', () => {
    const d = openDialog('Voice changer');
    const done = el('button', 'primary', 'Done');
    done.addEventListener('click', d.close);
    d.body.append(AIV.ui.delay.row, AIV.ui.device.row);
    d.foot.append(done);
  });
  ownHead.append(el('span', 'aiv-title', 'Your voices'), help, options, add);
  const list = el('div', 'aiv-list');
  const risk = el('p', 'aiv-fine', 'Only use voices you have permission for.');

  const controls = el('div', 'aiv-controls');
  // Key: moves the voice up or down, e.g. +12 for a man's voice into a woman's model
  const keyRow = el('div', 'row');
  const keyLabel = el('label', '', 'Key'); keyLabel.htmlFor = 'aiv-key';
  const key = el('input'); key.type = 'range'; key.id = 'aiv-key'; key.min = -24; key.max = 24; key.step = 1;
  key.title = 'Moves the voice up or down. Try +12 when a man uses a woman\u2019s voice, \u221212 the other way. Double-click for 0.';
  const keyOut = el('output');
  key.addEventListener('input', () => { state.aiVoice.pitch = Number(key.value); save(); aiVoiceSync(); aiVoiceShow(); });
  key.addEventListener('dblclick', () => { state.aiVoice.pitch = 0; save(); aiVoiceSync(); aiVoiceShow(); });
  keyRow.append(keyLabel, key, keyOut);

  const choiceRow = (label, items, field, hint) => {
    const row = el('div', 'row choice-row aiv-choice');
    row.append(el('label', '', label));
    const group = el('div', 'choice');
    const buttons = items.map(([k, name]) => {
      const b = el('button', '', name);
      b.title = hint(k);
      b.addEventListener('click', () => { state.aiVoice[field] = k; save(); aiVoiceSync(); aiVoiceShow(); });
      group.append(b);
      return [k, b];
    });
    row.append(group);
    return { row, buttons };
  };
  const delay = choiceRow('Delay', AIV_DELAYS, 'delay', (k) => ({
    low: 'The shortest delay. Needs a fast PC or graphics card, or the voice breaks up.',
    normal: 'About a third of a second. Fine for most PCs.',
    steady: 'About half a second, but it never breaks up, even on a slower PC.',
  }[k]));
  const device = choiceRow('Runs on', AIV_DEVICES, 'device', (k) => ({
    auto: 'The graphics card if it works, otherwise the CPU.',
    gpu: 'Only the graphics card (DirectML, any NVIDIA, AMD or Intel card).',
    cpu: 'Only the CPU. Use it if the graphics card is busy with a game.',
  }[k]));
  controls.append(keyRow);

  const says = el('div', 'aiv-says');

  box.append(setup, ownHead, list, controls, says, risk);
  AIV.ui = { box, setup, ownHead, list, controls, key, keyOut, delay, device, says, el };
  refreshers.push(() => { aiVoiceShow(); aiVoiceSync(); });
  aiVoiceShow();
  return box;
}

function aiVoiceShow() {
  const u = AIV.ui;
  if (!u) return;
  const a = state.aiVoice;
  const ready = aiPartsReady();
  const downloading = AIV_PARTS.filter((id) => AIV.progress[id]);

  // nothing to use yet: only the way to set it up
  const empty = !ready || !AIV.voices.length;
  u.setup.hidden = !empty;
  u.ownHead.hidden = !AIV.voices.length;
  u.controls.hidden = empty;
  if (AIV.guide) AIV.guide.show();

  // the voices you added
  u.list.textContent = '';
  for (const v of AIV.voices) {
    const tile = u.el('div', 'aiv-voice');
    const pick = u.el('button', 'aiv-pick');
    pick.append(uicon('waveform'), Object.assign(u.el('span', '', v.name), { translate: false }));
    pick.title = `Use ${v.name}${v.hasIndex ? ' (with its index)' : ''}`;
    pick.disabled = !ready;
    pick.addEventListener('click', () => aiVoicePick(v.name));
    const del = u.el('button', 'aiv-del');
    del.append(uicon('cross-small'));
    del.title = `Remove ${v.name} from Clarus`;
    del.setAttribute('aria-label', `Remove ${v.name}`);
    del.addEventListener('click', () => aiVoiceRemove(v.name));
    tile.classList.toggle('selected', aiVoiceOn() && a.voice === v.name);
    tile.append(pick, del);
    u.list.append(tile);
  }

  const kv = a.pitch;
  u.key.value = kv;
  u.key.style.setProperty('--fill', `${((kv + 24) / 48) * 100}%`);
  u.keyOut.textContent = kv === 0 ? '0' : `${kv > 0 ? '+' : '\u2212'}${Math.abs(kv)}`;

  u.delay.buttons.forEach(([k, b]) => b.classList.toggle('selected', a.delay === k));
  u.device.buttons.forEach(([k, b]) => b.classList.toggle('selected', a.device === k));
  u.controls.classList.toggle('dim', !aiVoiceOn());

  // one line on where it stands
  const s = AIV.status;
  const where = (d) => (d === 'cpu' ? 'the CPU' : 'your graphics card');
  let line = '', tone = '';
  if (AIV.error) { line = AIV.error; tone = 'bad'; }
  else if (!ready) line = '';
  else if (!AIV.voices.length) line = '';
  else if (!aiVoiceOn()) line = 'Pick one of your voices above to use it.';
  else if (!a.voice) line = 'Pick one of your voices above.';
  else if (s.state === 'loading') line = `Loading ${a.voice} on ${where(s.device)}\u2026 Until it\u2019s ready, your normal voice goes out.`;
  else if (s.state === 'ready') {
    line = `${a.voice} is on, running on ${where(s.device)}. Delay about ${(s.delayMs / 1000).toFixed(2)} s.`;
    if (s.slow) { line += ` Your PC can\u2019t keep up, so the voice breaks up: pick Steady${s.device === 'gpu' ? ' or the CPU' : ''}.`; tone = 'bad'; }
    else tone = 'good';
  } else if (s.state === 'error') { line = s.message || 'The AI voice couldn\u2019t start.'; tone = 'bad'; }
  u.says.textContent = line;
  u.says.hidden = !line;
  u.says.className = `aiv-says ${tone}`;
}

// ---- the guide: whose risk it is, the two shared parts, where to get a voice, adding it ----
function aiVoiceGuide() {
  if (AIV.guide) return;
  const el = AIV.ui.el;
  const d = openDialog('Add a voice', () => { AIV.guide = null; });
  let step = state.voiceRiskRead ? (aiPartsReady() ? 2 : 1) : 0;
  let shown = '';
  const go = (n) => { step = n; shown = ''; show(); };
  const nav = (next, canGo) => {
    d.foot.textContent = '';
    const dots = el('div', 'fx-dots');
    for (let i = 0; i < 3; i++) dots.append(el('i', i === step ? 'on' : ''));
    d.foot.append(dots);
    if (step > 0) {
      const back = el('button', '', 'Back');
      back.addEventListener('click', () => go(step - 1));
      d.foot.append(back);
    }
    d.foot.append(next);
    next.disabled = !canGo;
  };
  const show = () => {
    const ready = aiPartsReady();
    const downloading = AIV_PARTS.filter((id) => AIV.progress[id]);
    const sum = (field) => downloading.reduce((t, id) => t + (AIV.progress[id][field] || 0), 0);
    const total = sum('total');
    const pct = total ? Math.round((sum('got') / total) * 100) : 0;
    const key = [step, ready, downloading.length > 0, AIV.error].join();
    if (key === shown) {   // only the download moved
      const fill = d.body.querySelector('.aiv-bar i');
      if (fill) { fill.style.width = `${pct}%`; d.body.querySelector('output').textContent = `${pct} %`; }
      return;
    }
    shown = key;
    d.body.textContent = '';
    if (step === 0) {
      const text = el('p', 'fx-lead', 'Clarus includes no voices. voice-models.com is a separate site: Clarus does not run it, check its files or have any tie to it. Many voices there copy real people or characters and may be protected by copyright or other rights. You are responsible for having permission for the voices you download and for how you use them. Do not use one to pass yourself off as a real person.');
      const next = el('button', 'primary', 'I understand');
      next.addEventListener('click', () => { state.voiceRiskRead = true; save(); go(1); });
      d.body.append(el('h3', '', 'Use at your own risk'), text);
      nav(next, true);
    } else if (step === 1) {
      d.body.append(el('h3', '', 'Get the AI parts'), el('p', 'fx-lead', ready ? 'They are ready.' : `About ${aiPartsMb()} MB, downloaded once.`));
      const next = el('button', 'primary', ready ? 'Next' : 'Download');
      next.addEventListener('click', () => { if (aiPartsReady()) go(2); else aiVoiceGetParts(); });
      if (downloading.length) {
        const bar = el('div', 'aiv-bar');
        const fill = el('i');
        fill.style.width = `${pct}%`;
        bar.append(fill);
        d.body.append(bar, el('output', 'fx-left', `${pct} %`));
      }
      if (AIV.error) d.body.append(el('p', 'fx-lead bad', AIV.error));
      nav(next, ready || !downloading.length);
    } else {
      const steps = el('ol', 'aiv-steps');
      const item = (...parts) => { const li = el('li'); li.append(...parts); steps.append(li); };
      const site = el('button', 'text-link', 'voice-models.com');
      site.title = 'Open https://voice-models.com/ in your browser';
      site.addEventListener('click', () => api.openLink('voicemodels'));
      item('Open ', site, ', pick a voice and use the link under ', el('strong', '', 'Download model'), ' on its page.');
      item('If you get a .zip, right-click it and choose ', el('strong', '', 'Extract All'), '. Look for a .pth file inside, and maybe an .index file.');
      item('Press ', el('strong', '', 'Add voice'), ' below and pick the .pth. If there is an .index, hold Ctrl and pick both together.');
      d.body.append(el('h3', '', 'Pick a voice'), steps);
      if (AIV.error) d.body.append(el('p', 'fx-lead bad', AIV.error));
      const next = el('button', 'primary', 'Add voice');
      next.addEventListener('click', async () => {
        const before = AIV.voices.length;
        await aiVoiceAdd();
        if (AIV.voices.length > before) d.close();
      });
      nav(next, true);
    }
  };
  AIV.guide = { show };
  show();
}
