// Clarus - window logic. Builds the effect cards from the table below,
// keeps the settings, and passes every change to the audio engine.
'use strict';

const api = window.clarus;
const $ = (id) => document.getElementById(id);

fillIcons();   // the icons named in index.html (data-icon)
$('about-logo').innerHTML = CLARUS_LOGO;   // fixed markup from logo.js
$('brand-logo').innerHTML = CLARUS_LOGO;

const ACCENTS = ['orange', 'blue', 'red'];   // app colours, see styles.css

// One entry per card. `enable` is an on/off switch; each row is a slider or a
// choice of fixed values. `isOff` dims a card that has no switch of its own.
// Names starting with "ui." are not engine settings themselves: toEngine()
// below turns them into the engine settings they stand for.
// The Voice effects page: the voice profiles and tools on top (profiles.js), the Equalizer
// across the page, and every other effect as a card of its own under it.
// ---- the Equalizer's ten points, as in the engine (EqPoint in DspChain.h) ----
// [name, Hz, width (Q), shape (0 bell, 1 low shelf, 2 high shelf), colour on the graph]
const EQ_POINTS = [
  ['sub', 40, 1, 0, '#a06bff'], ['low', 120, 1, 1, '#5b7cff'], ['mud', 300, 1, 0, '#e052d6'], ['body', 600, 1, 0, '#ff5470'],
  ['mid', 1200, 0.9, 0, '#ff8a3d'], ['nose', 2000, 1, 0, '#f5c02c'], ['clarity', 3000, 1, 0, '#9bd61f'], ['edge', 5000, 1, 0, '#22c98b'],
  ['high', 8000, 1, 2, '#1fc3d6'], ['top', 13000, 1, 0, '#38a5ff'],
].map(([name, hz, q, shape, color]) => ({ param: `eq.${name}`, hz, q, shape, color }));
const EQ_FLAT = Object.fromEntries(EQ_POINTS.flatMap((p) => [
  [p.param, 0], [`${p.param}.freq`, p.hz], [`${p.param}.q`, p.q], [`${p.param}.shape`, p.shape]]));
/** A whole Equalizer setting: what is named here, and the rest as in Flat. */
const eqLook = (values) => ({ ...EQ_FLAT, ...values });

// The named ranges over the graph
const EQ_RANGES = [['Sub bass', 20, 60], ['Bass', 60, 250], ['Low mids', 250, 500], ['Mid range', 500, 2000], ['Upper mids', 2000, 6000], ['Highs', 6000, 20000]];

// How your voice will sound with a point there: [up to this Hz, no change, [a little, a lot]
// for up, the same for down] (a lot = 5 dB or more)
const EQ_WORDS = [
  [200, 'Your natural depth',
    ['A bit fuller and warmer', 'Deep and full, like a late-night radio host'],
    ['A little lighter, less boom', 'Thin and small, like a phone call']],
  [550, 'Natural room sound',
    ['A bit thicker', 'Muffled and boxy, like talking into a cup'],
    ['Cleaner, a little closer to the mic', 'Clean and close, like a podcast mic']],
  [2000, 'Your natural voice',
    ['More forward, stands out a little', 'Nasal and honky, like a megaphone'],
    ['Smoother and a little softer', 'Hollow and far away, like across the room']],
  [5500, 'Normal clarity',
    ['Words a bit easier to make out', 'Very clear and forward, cuts through game sound'],
    ['Softer and more relaxed', 'Muffled, words harder to make out']],
  [Infinity, 'Normal brightness',
    ['Brighter, a bit more air', 'Crisp and airy, like a studio mic'],
    ['Darker and warmer', 'Dull, like an old recording']],
];
function eqWords(hz, db) {
  const [, flat, up, down] = EQ_WORDS.find(([to]) => hz < to);
  if (Math.abs(db) < 0.5) return flat;
  return (db > 0 ? up : down)[Math.abs(db) >= 5 ? 1 : 0];
}
const formatHz = (hz) => (hz < 1000 ? `${Math.round(hz)} Hz` : `${Number((hz / 1000).toFixed(2))} kHz`);

const CARDS = [
  {
    title: 'Level',
    hint: 'Mic gain in, volume out',
    icon: 'level',
    rows: [
      { param: 'input.gain', label: 'Mic gain', min: -12, max: 30, step: 0.5, value: 0, unit: 'dB' },
      { param: 'output.gain', label: 'Output', min: -24, max: 12, step: 0.5, value: 0, unit: 'dB' },
    ],
  },
  {
    title: 'Denoiser',
    hint: 'Removes hiss, static and buzz',
    icon: 'denoise',
    text: 'Removes hiss, static and electrical buzz in real time.',
    enable: { param: 'denoise.enabled', value: true },
    rows: [
      { param: 'denoise.quality', label: 'Quality', choices: [[0, 'Light'], [1, 'Strong']], badges: { 1: 'AI' }, value: 0 },
      { param: 'denoise.amount', label: 'Intensity', min: 0, max: 1, step: 0.01, value: 0.5, format: (v) => `${Math.round(v * 100)} %` },
    ],
    qualityNote: true,
  },
  {
    title: 'Room echo',
    hint: 'Removes the echo of a bare room',
    icon: 'dereverb',
    text: 'Takes away the echo a bare room adds and leaves your voice whole.',
    enable: { param: 'dereverb.enabled', value: false },
    roomCheck: true,
    rows: [
      { param: 'dereverb.amount', label: 'Amount', min: 0, max: 1, step: 0.01, value: 0.5, format: (v) => `${Math.round(v * 100)} %` },
    ],
  },
  {
    title: 'High-pass filter',
    hint: 'Cuts rumble and desk bumps',
    icon: 'highpass',
    text: 'Cuts rumble, desk bumps and pops below the voice.',
    enable: { param: 'lowcut.enabled', value: true },
    rows: [
      { param: 'lowcut.freq', label: 'Cut below', min: 20, max: 300, step: 5, value: 75, unit: 'Hz' },
      { param: 'lowcut.steep', label: 'Slope', choices: [[false, '12 dB'], [true, '24 dB']], value: false },
    ],
  },
  {
    title: 'Noise gate',
    hint: 'Quiets the background between words',
    icon: 'gate',
    text: 'Quiets the background between words',
    enable: { param: 'gate.enabled', value: false },
    meter: 'gate',
    rows: [
      { param: 'gate.threshold', label: 'Threshold', min: -70, max: -20, step: 1, value: -50, unit: 'dB' },
      { param: 'gate.range', label: 'Range', min: 6, max: 40, step: 1, value: 18, unit: 'dB' },
    ],
  },
  {
    title: 'Equalizer',
    hint: 'Drag a point anywhere',
    icon: 'eq',
    enable: { param: 'eq.enabled', value: false },
    presets: [   // the list over the graph, also for voice commands (ai.js)
      { name: 'Flat', hint: 'Your voice as it is', values: eqLook({}) },
      { name: 'Radio host', hint: 'Deep, warm and close', values: eqLook({ 'eq.low': 5, 'eq.mud': -2, 'eq.clarity': 2, 'eq.high': 2 }) },
      { name: 'Podcast', hint: 'Full and clean, like a podcast mic', values: eqLook({ 'eq.low': 3, 'eq.mud': -3, 'eq.mid': -1, 'eq.clarity': 2.5, 'eq.high': 1.5 }) },
      { name: 'Clear for games', hint: 'Cuts through game sound and music', values: eqLook({ 'eq.low': -2, 'eq.mud': -3, 'eq.mid': 1, 'eq.clarity': 4, 'eq.high': 2 }) },
      { name: 'High voice', values: eqLook({ 'eq.low': 3, 'eq.low.freq': 220, 'eq.mud': -2, 'eq.mud.freq': 450, 'eq.clarity': 2, 'eq.clarity.freq': 3800, 'eq.top': 2 }) },
      { name: 'Less harsh', hint: 'Softer and easier on the ears. For sharp s sounds, use the De-esser', values: eqLook({ 'eq.clarity': -1.5, 'eq.high': -3 }) },
      { name: 'Less boomy', hint: 'Less rumble when you sit close to the mic', values: eqLook({ 'eq.low': -4, 'eq.mud': -3, 'eq.clarity': 1 }) },
      { name: 'Less nasal', values: eqLook({ 'eq.mid': -4.5, 'eq.mid.freq': 1000, 'eq.mid.q': 1.5, 'eq.clarity': 1 }) },
      { name: 'Walkie-talkie', values: eqLook({ 'eq.sub': -12, 'eq.low': -12, 'eq.low.freq': 400, 'eq.mid': 5, 'eq.mid.freq': 1700, 'eq.high': -12, 'eq.high.freq': 3600, 'eq.top': -12 }) },
    ],
    rows: [],   // its points are EQ_POINTS, on the graph
  },
  {
    title: 'Voice color',
    hint: 'Quick styles: warm, bright, radio',
    vertical: true,
    icon: 'color',
    text: 'Pick a style or drag the dot: left is warmer, right is brighter, up is clearer, down adds echo. The soft ring shows where your voice sits.',
    enable: { param: 'color.enabled', value: false },
    summary: (p) => {
      const card = CARDS.find((c) => c.icon === 'color');
      const preset = card.presets.find((pr) => Object.entries(pr.values).every(([k, v]) => Math.abs(p[k] - v) < 0.005));
      return preset ? preset.name : 'Custom';
    },
    presets: [
      { name: 'Natural', values: { 'color.x': 0, 'color.y': 0, 'color.radio': 0, 'color.room': 0, 'color.pitch': 0 } },
      { name: 'Warm', values: { 'color.x': -0.5, 'color.y': 0.1, 'color.radio': 0.2, 'color.room': 0, 'color.pitch': 0 } },
      { name: 'Bright', values: { 'color.x': 0.45, 'color.y': 0.35, 'color.radio': 0, 'color.room': 0, 'color.pitch': 0 } },
      { name: 'Radio', values: { 'color.x': -0.15, 'color.y': 0.4, 'color.radio': 0.7, 'color.room': 0, 'color.pitch': 0 } },
      { name: 'Podcast', values: { 'color.x': -0.1, 'color.y': 0.3, 'color.radio': 0.4, 'color.room': 0.25, 'color.pitch': 0 } },
      { name: 'Deep', values: { 'color.x': -0.3, 'color.y': 0.15, 'color.radio': 0.4, 'color.room': 0, 'color.pitch': -2 } },
    ],
    pad: { x: 'color.x', y: 'color.y' },
    rows: [
      { param: 'color.radio', label: 'Radio voice', sub: 'fuller, closer', min: 0, max: 1, step: 0.01, value: 0, format: (v) => `${Math.round(v * 100)} %` },
      { param: 'color.room', label: 'Room', sub: 'adds space', min: 0, max: 1, step: 0.01, value: 0, format: (v) => `${Math.round(v * 100)} %` },
      { param: 'color.pitch', label: 'Pitch', sub: 'lower or higher', min: -4, max: 4, step: 0.5, value: 0, format: (v) => (v === 0 ? 'Off' : `${v > 0 ? '+' : ''}${v} st`) },
    ],
  },
  {
    title: 'Voice changer',
    hint: 'Sound like someone else',
    icon: 'changer',
    text: 'Sound like an AI voice you add. Your friends hear it too.',
    enable: { param: 'changer.enabled', value: false },
    aiVoices: true,   // its body is the AI voices panel (aivoice.js)
    rows: [],
  },
  {
    title: 'De-esser',
    hint: 'Softens sharp s and sh sounds',
    icon: 'deess',
    text: 'Softens piercing "s" and "sh" sounds without dulling the voice.',
    enable: { param: 'deess.enabled', value: true },
    rows: [
      { param: 'deess.amount', label: 'Amount', min: 0, max: 1, step: 0.01, value: 0.5, format: (v) => `${Math.round(v * 100)} %` },
    ],
  },
  {
    title: 'Compressor',
    hint: 'Evens out loud and quiet speech',
    icon: 'comp',
    text: 'Evens out loud and quiet speech.',
    isOff: (p) => p['ui.comp'] === 0,
    meter: 'gr',
    rows: [
      // quick picks for the slider under them
      { param: 'ui.comp', label: 'Amount', bare: true, choices: [[0, 'Off'], [0.25, 'Light'], [0.5, 'Medium'], [1, 'Heavy']], value: 0 },
      { param: 'ui.comp', label: 'Amount', min: 0, max: 1, step: 0.01, value: 0, format: (v) => `${Math.round(v * 100)} %` },
    ],
  },
  {
    title: 'Limiter',
    hint: 'Stops loud moments from clipping',
    icon: 'limiter',
    text: 'Stops loud moments from clipping.',
    enable: { param: 'limiter.enabled', value: true },
    rows: [
      { param: 'limiter.threshold', label: 'Ceiling', min: -12, max: 0, step: 0.5, value: -1, unit: 'dB' },
      { param: 'limiter.release', label: 'Release', min: 20, max: 500, step: 10, value: 120, unit: 'ms' },
    ],
  },
];

// Short values shown on each effect's line
const percent = (v) => `${Math.round(v * 100)} %`;
const signedDb = (v) => `${v > 0 ? '+' : v < 0 ? '\u2212' : ''}${Math.abs(v)} dB`;

// The compressor at 0, 25 (Light), 50 (Medium) and 100 % (Heavy); in between it is mixed.
const COMPRESSOR_STEPS = [
  { at: 0, threshold: -14, ratio: 1, makeup: 0 },
  { at: 0.25, threshold: -18, ratio: 2, makeup: 2 },
  { at: 0.5, threshold: -22, ratio: 3, makeup: 4 },
  { at: 1, threshold: -26, ratio: 5, makeup: 7 },
];
function compressorAt(amount) {
  const x = Math.max(0, Math.min(1, amount));
  const i = Math.max(1, COMPRESSOR_STEPS.findIndex((s) => x <= s.at));
  const [a, b] = [COMPRESSOR_STEPS[i - 1], COMPRESSOR_STEPS[i]];
  const mix = (key) => a[key] + (b[key] - a[key]) * (x - a.at) / (b.at - a.at);
  return { threshold: mix('threshold'), ratio: mix('ratio'), makeup: mix('makeup') };
}

/** Brings older saved compressor settings up to date. Before the slider: Off, Light, Medium
    or Heavy by name. Files without compScale: Heavy sat at 75 %, now at 100 %. */
const COMP_SCALE = 2;
function withCompAmount(values, scale) {
  if (!values) return {};
  const was = values['ui.comp'];
  if (typeof was === 'number') return scale === COMP_SCALE || was <= 0.5 ? values : { ...values, 'ui.comp': Math.min(1, 0.5 + (was - 0.5) * 2) };
  const amount = { off: 0, light: 0.25, medium: 0.5, heavy: 1 }[values['ui.compressor']];
  return amount === undefined ? values : { ...values, 'ui.comp': amount };
}

// Engine settings that have no control in the window.
const FIXED = [
  ['hum.enabled', false],
  ['denoise.mode', 0],          // noise profile + voice model (the engine drops the model if the device is not 48 kHz)
  ['eq.harsh', 0],              // the old S sounds slider (removed in 1.7.27; the De-esser does that job), kept at 0
];

/** Turns one window setting into the engine settings it stands for. */
function toEngine(param, value) {
  if (param === 'ui.comp') {
    if (!(value > 0)) return [['comp.enabled', false]];
    const preset = compressorAt(value);
    return [
      ['comp.enabled', true],
      ['comp.threshold', preset.threshold],
      ['comp.ratio', preset.ratio],
      ['comp.makeup', preset.makeup],
      ['comp.attack', 10],
      ['comp.release', 120],
    ];
  }
  if (param === 'ui.monitor') return [];   // sent as its own command, see sendMonitor()
  return [[param, value]];
}

const DEFAULTS = {};
const cardOf = (icon) => CARDS.find((c) => c.icon === icon);
for (const card of CARDS) {
  if (card.enable) DEFAULTS[card.enable.param] = card.enable.value;
  for (const row of card.rows) DEFAULTS[row.param] = row.value;
  if (card.pad) { DEFAULTS[card.pad.x] = 0; DEFAULTS[card.pad.y] = 0; }
}
Object.assign(DEFAULTS, EQ_FLAT);
DEFAULTS['changer.effect'] = 16;   // the voice changer only plays AI voices (AI_EFFECT in aivoice.js)

const openedAt = Date.now();

const state = {
  params: { ...DEFAULTS },
  input: '',
  output: '',              // where your voice goes: the virtual mic, picked by Clarus (showDevices)
  profile: '',             // the voice profile picked last (profiles.js)
  profiles: [],            // your own voice profiles: [{ id, name, values, aiVoice }]
  eqPresets: [],           // your own Equalizer presets: [{ id, name, values }]
  appProfiles: {},         // programs that switch the profile while they are open: { exe: profile id }
  autoBack: null,          // what to put back when that program closes
  voiceRiskRead: false,    // the note about voices from the internet was accepted (aivoice.js)
  language: '',            // of the window: '' = the same as Windows, or a code from i18n.js
  theme: 'dark',
  accent: 'orange',        // app colour: orange, blue or red
  compact: false,
  showScope: true,
  gotDevices: false,
  micForAll: true,         // the virtual mic is the Windows default mic while Clarus is on
  recordRaw: false,        // Record also saves the untouched mic
  autoRun: true,           // start the mic as soon as the app opens
  autoRunDone: false,
  keepInTray: true,
  shortcut: '',            // mute shortcut as an Electron accelerator, '' = none
  muteSound: true,         // a short tone when the mic mutes or unmutes
  toursSeen: {},           // tabs whose walkthrough was shown (or skipped): { mixer: true }
  startup: { supported: false, enabled: false },
  monitorDevices: {},      // where "Hear myself" plays: { device: { enabled, gain } }
  monitorState: null,      // last "monitor" event from the engine
  cableNames: 'auto',      // 'auto' = name the virtual mic "Clarus Mic"; 'original' = leave it alone
  renameDeclined: false,   // the automatic rename's permission prompt was turned down
  apps: {},                // programs on the mixer: { exe: { enabled, gain, track } }
  tracks: [],              // the mixer's four program tracks, see TRACKS
  streamer: { on: false, output: '' },   // streamer mode, and where the stream mix goes ('' = the Clarus mic)
  page: 'effects',         // main page: 'effects', 'mixer', 'phone' or 'ai'
  captions: {},            // Live AI > Translated captions (ai.js)
  aiVoice: { voice: '', pitch: 0, delay: 'normal', device: 'auto' },   // AI voices (aivoice.js)
  voice: {},               // Live AI > Voice commands (ai.js)
  updates: { auto: true, installOnQuit: true, lastVersion: '' },   // Settings > Updates
  update: { status: 'idle' },   // where the update is now, from the main process
  phone: { enabled: false, code: '', adbPath: '', iproxyPath: '', lastMic: '' },   // phone mic settings
  phoneInfo: null,         // last "phone" event from the engine
  phoneUsb: null,          // what adb sees on USB, from the main process
  phoneDelay: null,        // ms of sound waiting between the phone and Clarus
  runningApps: [],         // programs that are playing sound right now
  appsSupported: true,
  canMove: true,       // this Windows lets Clarus move a program to another output
  running: false,
  recording: false,
  muted: false,
  devices: { inputs: [], outputs: [] },
};

let saveTimer = null;
const refreshers = [];   // functions that redraw a control from state

// ---- settings ---------------------------------------------------------------
function save() {
  clearTimeout(saveTimer);
  saveTimer = setTimeout(() => {
    api.saveSettings({
      params: state.params,
      compScale: COMP_SCALE,
      profile: state.profile,
      profiles: state.profiles,
      eqPresets: state.eqPresets,
      appProfiles: state.appProfiles,
      autoBack: state.autoBack,
      voiceRiskRead: state.voiceRiskRead,
      input: state.input,
      output: state.output,
      language: state.language,
      theme: state.theme,
      accent: state.accent,
      compact: state.compact,
      scope: state.showScope,
      apps: state.apps,
      tracks: state.tracks,
      streamer: state.streamer,
      page: state.page,
      updates: state.updates,
      phone: state.phone,
      monitorDevices: state.monitorDevices,
      cableNames: state.cableNames,
      renameDeclined: state.renameDeclined,
      autoRun: state.autoRun,
      micForAll: state.micForAll,
      recordRaw: state.recordRaw,
      keepInTray: state.keepInTray,
      shortcut: state.shortcut,
      muteSound: state.muteSound,
      toursSeen: state.toursSeen,
      captions: state.captions,
      voice: state.voice,
      aiVoice: state.aiVoice,
    });
  }, 300);
}

function sendToEngine(param, value) {
  for (const [name, v] of toEngine(param, value)) api.send({ cmd: 'set', param: name, value: v });
}

function setParam(param, value) {
  state.params[param] = value;
  sendToEngine(param, value);
  if (param === 'ui.monitor') sendMonitor();
  save();
  refreshers.forEach((fn) => fn());
  if (param === 'ui.monitor' || param === 'output.gain') showMixer();
}

/** Several settings at once: one save and one redraw. */
function setParams(values) {
  for (const [param, value] of Object.entries(values)) {
    state.params[param] = value;
    sendToEngine(param, value);
  }
  save();
  refreshers.forEach((fn) => fn());
  if ('output.gain' in values) showMixer();
}

function sendAllParams() {
  for (const [name, value] of FIXED) api.send({ cmd: 'set', param: name, value });
  for (const [param, value] of Object.entries(state.params)) sendToEngine(param, value);
  api.send({ cmd: 'set', param: 'mute', value: state.muted });
  sendApps();
  sendTracks();
  sendMonitor();
}

// ---- hear myself: the cleaned voice on one or more extra outputs ----------------------
// Speakers can be picked up by the mic and come back as an echo, so they get a warning.
const looksLikeSpeakers = (name) => /speaker|haut-parleur|altavo|hdmi|display|tv\b|monitor/i.test(name);

function monitorChoices() {
  return state.devices.outputs.filter((n) => !isCable(n));
}

function sendMonitor() {
  api.send({ cmd: 'monitor', outputs: currentMonitorOutputs() });
  showMonitor();
}

function buildMonitorList() {
  const box = document.createElement('div');
  box.className = 'apps monitor-list';
  const list = document.createElement('div');
  list.id = 'monitor-list';
  const note = document.createElement('p');
  note.id = 'monitor-note';
  note.className = 'card-note';
  box.append(list, note);
  return box;
}

// A small "AI" tag with a sparkle, for choices that run an AI model (Strong noise removal)
function aiBadge(text) {
  const tag = document.createElement('span');
  tag.className = 'ai-badge';
  tag.title = 'Runs an AI model on your PC';
  tag.innerHTML = '<svg viewBox="0 0 12 12" aria-hidden="true"><path d="M6 0.6l1.35 3.05L10.4 5 7.35 6.35 6 9.4 4.65 6.35 1.6 5l3.05-1.35z"/><path d="M10 7.6l.5 1.1 1.1.5-1.1.5-.5 1.1-.5-1.1-1.1-.5 1.1-.5z"/></svg>';
  const word = document.createElement('span');
  word.textContent = text;
  tag.append(word);
  return tag;
}

// ---- denoiser quality: Light (RNNoise) or Strong (DeepFilterNet) -----------------
// The engine answers each change with a "highQuality" event: whether it runs, and why not.
// ---- Check my room: one click, 8 seconds of talking, and Room echo is set for the room ----
// The engine keeps the mic's sound, measures how much echo the room has (RoomCheck.h, a few
// milliseconds of work, no AI model) and answers; the app then sets Room echo's strength, or
// turns it off when the room is already dry. Only the light Room echo filter runs afterwards.
const ROOM_SECONDS = 8;
const roomCheck = { state: 'idle', seconds: 0, text: '' };   // idle, listening, done, failed

function buildRoomCheck() {
  const box = document.createElement('div');
  box.className = 'room-check';
  const button = document.createElement('button');
  button.className = 'room-check-button';
  button.addEventListener('click', () => {
    if (roomCheck.state === 'listening') {
      api.send({ cmd: 'roomcheck.cancel' });
      Object.assign(roomCheck, { state: 'idle', text: 'Check stopped. Nothing was changed.' });
    } else if (!state.running) {
      Object.assign(roomCheck, { state: 'failed', text: 'Start the microphone first, then check your room.' });
    } else {
      api.send({ cmd: 'roomcheck.start', seconds: ROOM_SECONDS });
      Object.assign(roomCheck, { state: 'listening', seconds: 0, text: '' });
    }
    showRoomCheck();
  });
  const bar = document.createElement('div');
  bar.className = 'room-check-bar';
  bar.append(document.createElement('i'));
  const says = document.createElement('p');
  says.className = 'room-check-says';
  box.append(button, bar, says);
  refreshers.push(showRoomCheck);
  return box;
}

function showRoomCheck() {
  const box = document.querySelector('.room-check');
  if (!box) return;
  const listening = roomCheck.state === 'listening';
  box.classList.toggle('listening', listening);
  box.querySelector('.room-check-button').textContent = listening ? 'Stop the check' : roomCheck.state === 'done' ? 'Check again' : 'Check my room';
  box.querySelector('.room-check-bar').hidden = !listening;
  box.querySelector('.room-check-bar i').style.width = `${Math.min(100, (roomCheck.seconds / ROOM_SECONDS) * 100)}%`;
  const left = Math.max(0, Math.ceil(ROOM_SECONDS - roomCheck.seconds));
  box.querySelector('.room-check-says').textContent = listening
    ? `Talk normally, as you would to your friends… ${left} s`
    : roomCheck.text;
  box.querySelector('.room-check-button').title = 'One click: talk for 8 seconds and Clarus sets Room echo for your room. Check again if you move the mic or change rooms.';
  box.querySelector('.room-check-says').classList.toggle('bad', roomCheck.state === 'failed');
}

function roomCheckEvent(msg) {
  if (micTest.active) return;   // Smart setup asked for this one (profiles.js)
  if (msg.event === 'roomcheck.progress') {
    if (roomCheck.state === 'listening') roomCheck.seconds = msg.seconds || 0;
  } else if (msg.event === 'roomcheck.done') {
    if (roomCheck.state !== 'listening' && msg.ok !== false) return;   // stopped meanwhile
    if (!msg.ok) {
      Object.assign(roomCheck, { state: 'failed', text: msg.message || "The check didn't work. Try again." });
    } else if (msg.littleEcho) {
      setParam('dereverb.enabled', false);
      Object.assign(roomCheck, { state: 'done', text: `${msg.message} It's turned off, which saves a little CPU.` });
    } else {
      const amount = Math.round(Math.max(0, Math.min(1, msg.amount)) * 100) / 100;
      setParam('dereverb.amount', amount);
      setParam('dereverb.enabled', true);
      Object.assign(roomCheck, { state: 'done', text: `${msg.message} Strength ${Math.round(amount * 100)} %. You can still move the slider.` });
    }
  } else if ((msg.event === 'stopped' || msg.event === 'engineExit') && roomCheck.state === 'listening') {
    Object.assign(roomCheck, { state: 'failed', text: 'The mic stopped during the check, so nothing was changed. Try again.' });
  } else return;
  showRoomCheck();
}

function buildQualityNote() {
  const note = document.createElement('p');
  note.id = 'quality-note';
  note.className = 'card-note';
  refreshers.push(showQualityNote);
  return note;
}

function showQualityNote() {
  const note = $('quality-note');
  if (!note) return;
  const hq = state.params['denoise.quality'] === 1;
  const problem = hq && state.highQuality ? state.highQuality.problem : '';
  if (problem === 'missing') {
    note.textContent = 'Strong could not start, so Clarus is using Light. Reinstalling Clarus puts the missing file back.';
  } else if (problem === 'slow') {
    note.textContent = 'Strong was too slow on this PC and started to break up your voice, so Clarus went back to Light. Closing other heavy programs and picking Strong again gives it another try.';
  } else if (problem === 'rate') {
    note.textContent = 'Strong needs the mic set to 48 kHz in Windows sound settings. Until then Clarus uses Light.';
  } else {
    note.textContent = '';
  }
  note.hidden = !note.textContent;
  // what each one does is a hover tip; only a problem takes up room on the card
  const choice = document.querySelector('[data-effect="denoise"] .choice');
  if (hq) {
    choice.title = 'Strong uses an AI model that also removes keyboard clicks and fan noise, best for streaming or recording. It uses about 5 times the CPU of Light and adds about 20 ms of delay. It takes steady hiss and buzz away first, then the AI handles the rest.';
  } else {
    choice.title = 'Light is easy on the CPU and keeps the delay low. Strong uses AI to remove more, like keyboards and fans, but uses more CPU and adds about 20 ms of delay.';
  }
}

function showMonitor() {
  showHeadset();
  const list = $('monitor-list');
  if (!list) return;
  const names = monitorChoices();

  // First time: start with the Windows default device switched on
  if (state.gotDevices && Object.keys(state.monitorDevices).length === 0 && names.length) {
    const def = names.includes(state.devices.defaultOutput) ? state.devices.defaultOutput : names[0];
    state.monitorDevices[def] = { enabled: true, gain: -6 };
  }

  list.textContent = '';

  for (const name of names) {
    const choice = state.monitorDevices[name] || { enabled: false, gain: -6 };
    const row = document.createElement('div');
    row.className = 'app-row';
    row.classList.toggle('off', !choice.enabled);

    const sw = document.createElement('label');
    sw.className = 'switch';
    const box = document.createElement('input');
    box.type = 'checkbox';
    box.checked = choice.enabled;
    box.setAttribute('aria-label', `Hear yourself on ${name}`);
    sw.append(box, document.createElement('i'));

    const label = document.createElement('span');
    label.className = 'app-name';
    label.textContent = name;
    label.title = name;

    const slider = document.createElement('input');
    slider.type = 'range';
    slider.min = -30;
    slider.max = 6;
    slider.step = 1;
    slider.value = choice.gain;
    slider.setAttribute('aria-label', `${name} volume`);
    const fill = () => slider.style.setProperty('--fill', `${((Number(slider.value) + 30) / 36) * 100}%`);
    fill();

    const out = document.createElement('output');
    out.textContent = `${choice.gain} dB`;

    box.addEventListener('change', () => {
      state.monitorDevices[name] = { enabled: box.checked, gain: Number(slider.value) };
      save();
      sendMonitor();
      showMixer();
    });
    slider.addEventListener('input', () => {
      state.monitorDevices[name] = { enabled: box.checked, gain: Number(slider.value) };
      out.textContent = `${slider.value} dB`;
      fill();
      save();
      api.send({ cmd: 'monitor', outputs: currentMonitorOutputs() });
    });

    row.append(sw, label, slider, out);
    list.append(row);
  }
  showMonitorNote();
}

// The note is redrawn on every engine reply; the list is not, so a slider being dragged stays put.
function showMonitorNote() {
  if (!$('monitor-note')) return;
  const names = monitorChoices();
  const problems = {};
  for (const d of (state.monitorState && state.monitorState.devices) || []) problems[d.name] = d;

  // One note under the list, most important first
  const on = !!state.params['ui.monitor'];
  const chosen = names.filter((n) => state.monitorDevices[n] && state.monitorDevices[n].enabled);
  const m = state.monitorState;
  const notes = [];

  if (!names.length) notes.push('No headphones or speakers found.');
  else if (state.output && !isCable(state.output)) {
    notes.push(`Your Output is ${state.output}, so you hear yourself there anyway. Set Output to the virtual mic to make this optional.`);
  } else if (on) {
    if (!chosen.length) notes.push('Switch on at least one device.');
    else if (!state.running) notes.push('Starts together with the mic.');
    else if (m && m.latencyMs) notes.push(`You hear yourself about ${m.latencyMs} ms late, which is normal with noise removal.`);
    for (const n of chosen) {
      if (problems[n] && problems[n].reason === 'failed') notes.push(`Could not play on ${n}.`);
      if (problems[n] && problems[n].reason === 'same') notes.push(`${n} already gets your voice as the Output.`);
    }
    if (chosen.some(looksLikeSpeakers)) notes.push('Speakers can leak back into your mic and cause an echo. Keep them low or use a headset.');
  }
  $('monitor-note').textContent = notes.join(' ');
  $('monitor-note').hidden = !notes.length;
}

function currentMonitorOutputs() {
  const names = monitorChoices();
  if (!state.params['ui.monitor']) return [];
  return Object.entries(state.monitorDevices)
    .filter(([name, d]) => d.enabled && names.includes(name))
    .map(([name, d]) => ({ name, gain: d.gain }));
}

// ---- cards --------------------------------------------------------------------
function formatValue(row, value) {
  if (row.format) return row.format(value, state.params);
  const text = Number.isInteger(row.step) ? String(value) : Number(value).toFixed(1);
  return row.unit ? `${text} ${row.unit}` : text;
}

// ---- mixer: your mic plus four tracks for programs --------------------------------------
// Each program track sets its programs' own volume and mute in Windows, and two
// things more: "To Clarus Mic" lets others hear it, and "Your output" moves the
// programs to one of your outputs (headset, speakers). The engine does the work
// (AppRouter.h and TrackMix.h).
const TRACKS = [
  { name: 'Game', icon: 'gamepad' },
  { name: 'Music', icon: 'music-alt' },
  { name: 'Chat', icon: 'comments' },
  { name: 'Other', icon: 'apps' },
];
// Icons a program track can wear (click the icon next to its name to change it)
const TRACK_ICONS = [
  'gamepad', 'joystick', 'headset', 'headphones', 'music-alt', 'music-note', 'guitar', 'piano',
  'drum', 'record-vinyl', 'radio', 'podcast', 'comments', 'phone-call', 'users', 'microphone-alt',
  'film', 'tv-retro', 'play-alt', 'browser', 'globe', 'laptop', 'apps', 'bell',
  'star', 'heart', 'bolt', 'rocket', 'trophy', 'crown', 'brand-discord', 'brand-spotify',
  'brand-youtube', 'brand-twitch', 'ghost', 'robot',
];
const FADER = { min: -40, max: 0, marks: [0, -10, -20, -30, -40] };       // program tracks: the program's own volume, in dB
const MIC_FADER = { min: -24, max: 12, marks: [12, 6, 0, -6, -12, -18, -24] };  // the mic strip moves the Output level ("output.gain")

const newTrack = (i) => ({ name: TRACKS[i].name, icon: TRACKS[i].icon, gain: 0, mute: false, send: false, listen: false, output: '', stream: false, streamGain: 0 });
// the engine names programs without ".exe"; older settings and lists have it
const exeKey = (n) => String(n || '').trim().replace(/\.exe$/i, '').toLowerCase();
const sameExe = (a, b) => exeKey(a) === exeKey(b);
// "System sound": every program that is not on a track of its own (call apps left out).
// No real program can be called this, because a colon cannot be in a file name.
const SYSTEM = ':system';
const appLabel = (exe) => (exe === SYSTEM ? 'System sound' : exe);
const isRunning = (exe) => exe === SYSTEM || state.runningApps.some((n) => sameExe(n, exe));

function sendApps() {
  const apps = Object.entries(state.apps).map(([exe, a]) => ({ exe, gain: a.gain, enabled: a.enabled, track: a.track }));
  api.send({ cmd: 'apps.set', apps });
}

function sendTracks() {
  api.send({
    cmd: 'tracks.set',
    tracks: state.tracks.map((t) => ({
      gain: t.gain, mute: t.mute, send: t.send, listen: t.listen, output: t.listen ? t.output : '', stream: t.stream, streamGain: t.streamGain,
    })),
    streamer: { ...state.streamer, preview: previewOutput },
  });
}

// "Hear your stream": the output you listen to the stream mix on, '' = not listening. Not
// saved, so Clarus never starts with your programs turned down for it.
let previewOutput = '';

// Where you already listen: Hear myself's output, else one a track plays on, else Windows' own
function previewChoice() {
  const names = monitorChoices();
  const mine = Object.keys(state.monitorDevices).filter((n) => state.monitorDevices[n].enabled);
  const tracks = state.tracks.filter((t) => t.listen).map((t) => t.output);
  return [...mine, ...tracks].find((n) => names.includes(n) && n !== state.streamer.output) || defaultListenDevice();
}

function setPreview(output) {
  if (previewOutput === output) return;
  previewOutput = output;
  sendTracks();
  showMixer();
}

// In streamer mode the stream mix can take the Clarus mic, and then it is what others hear
const streamIsMic = () => state.streamer.on && !state.streamer.output;

function putOnTrack(exe, t) {
  const key = Object.keys(state.apps).find((k) => sameExe(k, exe)) || exe;
  state.apps[key] = { enabled: true, gain: state.apps[key] ? state.apps[key].gain : 0, track: t };
  sendApps();
  save();
  showMixer();
}

function takeOffTrack(exe) {
  if (!state.apps[exe] || !state.apps[exe].enabled) return;
  state.apps[exe].enabled = false;
  sendApps();
  save();
  showMixer();
}

// ---- dragging programs between the tracks and the Playing now shelf -----------------------
// Pointer events, because the window's own file drop handling keeps the browser's drag and
// drop from working on Windows. The list on each track does the same from the keyboard.
let drag = null;   // { exe, chip, x, y, ghost, over }

function makeDraggable(chip, exe) {
  chip.classList.add('draggable');
  chip.addEventListener('pointerdown', (event) => {
    if (event.button !== 0 || drag || event.target.closest('button')) return;
    drag = { exe, chip, id: event.pointerId, x: event.clientX, y: event.clientY, ghost: null, over: null };
    document.addEventListener('pointermove', onDragMove);
    document.addEventListener('pointerup', onDragEnd);
    document.addEventListener('pointercancel', cancelDrag);
    document.addEventListener('keydown', onDragKey, true);
    window.addEventListener('blur', cancelDrag);
  });
}

function onDragMove(event) {
  if (event.pointerId !== drag.id) return;
  if (!drag.ghost) {
    if (Math.hypot(event.clientX - drag.x, event.clientY - drag.y) < 5) return;   // still a click
    drag.ghost = drag.chip.cloneNode(true);
    drag.ghost.classList.add('drag-ghost');
    document.body.append(drag.ghost);
    document.body.classList.add('dragging-app');
    document.body.setPointerCapture(drag.id);   // the chip may be redrawn meanwhile
  }
  drag.ghost.style.left = `${event.clientX}px`;
  drag.ghost.style.top = `${event.clientY}px`;

  const mixer = $('mixer');
  const view = mixer.getBoundingClientRect();
  if (event.clientY < view.top + 36) mixer.scrollBy(0, -14);
  else if (event.clientY > view.bottom - 36) mixer.scrollBy(0, 14);

  const under = document.elementFromPoint(event.clientX, event.clientY);
  const over = under && under.closest('.strip[data-track], .app-shelf');
  if (over !== drag.over) {
    if (drag.over) drag.over.classList.remove('drop-here');
    if (over) over.classList.add('drop-here');
    drag.over = over;
  }
}

function onDragEnd(event) {
  if (event.pointerId !== drag.id) return;
  const { exe, over, ghost } = drag;
  cancelDrag();
  if (!ghost || !over) return;
  if (over.dataset.track === undefined) takeOffTrack(exe);
  else putOnTrack(exe, Number(over.dataset.track));
}

function onDragKey(event) {
  if (event.key !== 'Escape') return;
  event.stopPropagation();
  cancelDrag();
}

function cancelDrag() {
  if (!drag) return;
  if (drag.over) drag.over.classList.remove('drop-here');
  if (drag.ghost) drag.ghost.remove();
  document.body.classList.remove('dragging-app');
  if (document.body.hasPointerCapture(drag.id)) document.body.releasePointerCapture(drag.id);
  drag = null;
  document.removeEventListener('pointermove', onDragMove);
  document.removeEventListener('pointerup', onDragEnd);
  document.removeEventListener('pointercancel', cancelDrag);
  document.removeEventListener('keydown', onDragKey, true);
  window.removeEventListener('blur', cancelDrag);
}

function makeChip(exe) {
  const chip = document.createElement('span');
  chip.className = 'chip';
  chip.classList.toggle('idle', !isRunning(exe));
  chip.classList.toggle('system', exe === SYSTEM);
  chip.title = exe === SYSTEM ? 'Every program that is not on a track of its own, except call apps like Discord'
    : isRunning(exe) ? exe : `${exe} is not playing sound right now`;
  const label = document.createElement('span');
  if (exe === SYSTEM) label.append(uicon('volume'));
  label.append(document.createTextNode(appLabel(exe)));
  chip.append(label);
  makeDraggable(chip, exe);
  return chip;
}

// Programs playing sound that are on no track of their own
function showShelf() {
  $('app-shelf').hidden = !state.appsSupported;
  const placed = Object.entries(state.apps).filter(([, a]) => a.enabled).map(([exe]) => exe);
  const free = [SYSTEM, ...state.runningApps].filter((exe) => !placed.some((p) => sameExe(p, exe)) && !/^clarus/i.test(exe));
  const chips = $('shelf-chips');
  chips.replaceChildren(...free.map(makeChip));
  if (!state.runningApps.length) {
    const none = document.createElement('span');
    none.className = 'shelf-none';
    none.textContent = 'Nothing is playing sound right now';
    chips.append(none);
  }
}

// ---- streamer mode: a second fader per track for the stream mix ----------------------------
const CALL_APPS = /^(discord|teams|ms-teams|zoom|skype|slack|whatsapp|telegram|signal|viber|mumble|element|guilded|teamspeak|ts3client)/i;
let streamPicker = null;

function showStreamer() {
  if (!streamPicker) {
    streamPicker = makeOutputPicker('Stream goes to', (value) => {
      state.streamer.output = value;
      sendTracks(); save(); showMixer();
    });
    $('stream-listen').before(streamPicker.wrap);
  }
  const { on, output } = state.streamer;
  $('mixer').classList.toggle('streaming', on);
  $('streamer-on').checked = on;
  $('streamer-out').hidden = !on;
  fillOutputs(streamPicker.select, output, null, 'The Clarus mic', state.devices.outputs.filter((n) => n !== state.output));
  const stream = (state.monitorState && state.monitorState.stream) || {};
  const listen = $('stream-listen');
  listen.disabled = !state.running;
  listen.title = state.running ? '' : 'Start Clarus to hear your stream.';
  listen.setAttribute('aria-pressed', String(!!previewOutput));
  listen.classList.toggle('on', !!previewOutput);
  listen.lastElementChild.textContent = previewOutput ? 'Stop listening' : 'Hear your stream';
  $('mixer').classList.toggle('previewing', !!previewOutput);
  const problem = on && output && ((state.monitorState && state.monitorState.stream) || {}).reason;
  const noPreview = previewOutput && stream.previewReason;
  // How to set it up in OBS, and what you hear, as tips on the controls; only problems take up room
  streamPicker.select.title = output
    ? `In OBS, add Audio Output Capture and pick ${output}. Switch off Desktop Audio there so nothing plays twice. To Clarus Mic still sets what friends on a call get.`
    : `In OBS, add Audio Input Capture and pick ${virtualMicName()}. Switch off Desktop Audio there so nothing plays twice. Friends on a call hear the stream mix too.`;
  if (previewOutput) listen.title = `You hear what your stream hears, your voice too, on ${previewOutput}. Move the Stream faders to adjust it. Programs on no track still play as usual.`;
  const note = $('streamer-note');
  note.hidden = !(problem || noPreview);
  if (problem) note.textContent = `Could not play the stream mix on ${output}. Pick another output.`;
  else if (noPreview) note.textContent = `Could not play your stream on ${previewOutput}.`;
}

$('streamer-on').addEventListener('change', (event) => {
  state.streamer.on = event.target.checked;
  if (!state.streamer.on) previewOutput = '';
  // The first time, the stream starts with what others hear now
  if (state.streamer.on && !state.tracks.some((t) => t.stream)) for (const t of state.tracks) t.stream = t.send;
  sendTracks(); save(); showMixer();
});

$('stream-listen').addEventListener('click', () => setPreview(previewOutput ? '' : previewChoice()));

// One or two faders side by side; the names over them show in streamer mode only
function makeFaderRow(...faders) {
  const row = document.createElement('div');
  row.className = 'strip-faders';
  for (const [name, fader, kind] of faders) {
    const col = document.createElement('div');
    col.className = `fader-col ${kind}`;
    const label = document.createElement('span');
    label.className = 'fader-label';
    label.textContent = name;
    col.append(label, fader.box, fader.out);
    row.append(col);
  }
  return row;
}

const strips = [];   // one entry per strip: its elements and a function that redraws it

function makeSwitch(label, onChange) {
  const row = document.createElement('label');
  row.className = 'route';
  const text = document.createElement('span');
  text.className = 'route-name';
  text.append(uicon(label.icon), document.createTextNode(label.text));
  const sw = document.createElement('span');
  sw.className = 'switch';
  const box = document.createElement('input');
  box.type = 'checkbox';
  box.addEventListener('change', () => onChange(box.checked));
  sw.append(box, document.createElement('i'));
  row.append(text, sw);
  return { row, box };
}

// Test chimes asked for, by output name: { at, pending, problem }
const outputTests = {};

function testNote(test, output) {
  if (test.pending) return { text: `Playing a test sound on ${output}…`, warn: false };
  switch (test.problem) {
    case undefined: return { text: `Did you hear two notes? If not, ${output} is not giving out sound: check that the speakers are switched on, plugged into the right socket and turned up.`, warn: false };
    case 'off': return { text: 'Start Clarus to play a test sound.', warn: true };
    case 'same': return { text: 'That output is the Clarus mic, so the test would go to your friends. Pick your headset or speakers.', warn: true };
    case 'full': return { text: 'Six outputs at most can play at once, so the test could not play.', warn: true };
    default: return { text: `Could not open ${output} to play the test sound. Windows may have it switched off or in use by another program in exclusive mode.`, warn: true };
  }
}

function makeOutputPicker(ariaLabel, onChange) {
  const wrap = document.createElement('div');
  wrap.className = 'device small';
  const select = document.createElement('select');
  select.setAttribute('aria-label', ariaLabel);
  select.addEventListener('change', () => onChange(select.value));
  wrap.append(select, uicon('angle-small-down', 'caret'));
  return { wrap, select };
}

function fillOutputs(select, current, extra, emptyText, names = monitorChoices()) {
  if (document.activeElement === select) return;   // do not pull the list away while it is open
  select.textContent = '';
  const options = [];
  if (emptyText) options.push(['', emptyText]);
  else if (!current) options.push(['', 'Pick where you hear it']);
  if (extra) options.push(extra);
  for (const n of names) options.push([n, n]);
  if (current && !names.includes(current) && !(extra && extra[0] === current)) options.push([current, `${current} (not found)`]);
  for (const [value, text] of options) {
    const o = document.createElement('option');
    o.value = value;
    o.textContent = text;
    select.append(o);
  }
  select.value = current;
}

function makeFader(range, ariaLabel, onInput) {
  const box = document.createElement('div');
  box.className = 'strip-fader';
  const led = document.createElement('div');
  led.className = 'led vlevel';
  const lit = document.createElement('div');
  lit.className = 'lit';
  const peak = document.createElement('i');
  peak.className = 'peak';
  led.append(lit, peak);
  const slider = document.createElement('input');
  slider.type = 'range';
  slider.className = 'fader';
  slider.min = range.min;
  slider.max = range.max;
  slider.step = 0.5;
  slider.setAttribute('aria-label', ariaLabel);
  const out = document.createElement('output');
  out.className = 'strip-db';
  const show = (value) => {
    slider.value = value;
    slider.style.setProperty('--fill', `${((value - range.min) / (range.max - range.min)) * 100}%`);
    out.textContent = `${value > 0 ? '+' : ''}${Number(value).toFixed(Number.isInteger(Number(value)) ? 0 : 1)} dB`;
  };
  slider.addEventListener('input', () => { show(Number(slider.value)); onInput(Number(slider.value)); });
  slider.addEventListener('dblclick', () => { show(0); onInput(0); });   // double-click = back to 0 dB
  slider.title = 'Double-click to reset';
  const scale = document.createElement('div');
  scale.className = 'db-scale';
  scale.setAttribute('aria-hidden', 'true');
  scale.setAttribute('translate', 'no');
  for (const db of range.marks) {
    const mark = document.createElement('span');
    mark.textContent = db > 0 ? `+${db}` : db;
    mark.classList.toggle('zero', db === 0);
    mark.style.setProperty('--at', (db - range.min) / (range.max - range.min));
    scale.append(mark);
  }
  box.append(led, slider, scale);
  return { box, led, slider, out, show, peak: { db: -100, at: 0 } };
}

function setStripMeter(fader, db) {
  const now = performance.now();
  if (db >= fader.peak.db || now - fader.peak.at > 1200) fader.peak = { db, at: now };
  fader.led.style.setProperty('--level', `${meterPercent(db)}%`);
  fader.led.style.setProperty('--peak', `${meterPercent(fader.peak.db)}%`);
  fader.led.style.setProperty('--peak-on', fader.peak.db > METER_FLOOR ? '1' : '0');
}

function makeMuteButton(onClick) {
  const b = document.createElement('button');
  b.className = 'strip-mute';
  b.append(uicon('volume-mute'));
  const text = document.createElement('span');
  text.textContent = 'Mute';
  b.append(text);
  b.addEventListener('click', onClick);
  return b;
}

function buildMicStrip() {
  const el = document.createElement('section');
  el.className = 'strip mic-strip';

  const head = document.createElement('div');
  head.className = 'strip-head';
  const icon = document.createElement('span');
  icon.className = 'strip-icon';
  icon.append(uicon('microphone-alt'));
  head.title = 'Your cleaned voice, with every effect.';
  const name = document.createElement('h3');
  name.className = 'strip-title';
  name.textContent = 'Mic';
  head.append(icon, name);

  const sub = document.createElement('p');
  sub.className = 'strip-sub';

  const fader = makeFader(MIC_FADER, 'Mic level', (v) => setParam('output.gain', v));
  const mute = makeMuteButton(() => toggleMute(false));

  const hear = makeSwitch({ icon: 'ear', text: 'Hear myself' }, (on) => {
    if (on && !currentMonitorOutputs().length && !Object.values(state.monitorDevices).some((d) => d.enabled)) pickMonitorDevice(defaultListenDevice());
    setParam('ui.monitor', on);
  });
  const picker = makeOutputPicker('Where you hear your mic', (value) => {
    if (value === '*') return;   // "several" (saved by an older Clarus): keep as is
    pickMonitorDevice(value);
  });
  const others = makeSwitch({ icon: 'users', text: 'To Clarus Mic' }, () => {});
  others.box.checked = true;
  others.box.disabled = true;
  others.row.classList.add('locked');
  others.row.title = 'Your voice always goes to the Clarus mic. Use Mute to stop it.';

  const note = document.createElement('p');
  note.className = 'strip-note';

  const routes = document.createElement('div');
  routes.className = 'strip-routes';
  routes.append(hear.row, picker.wrap, others.row);
  el.append(head, sub, makeFaderRow(['You and stream', fader, 'you']), mute, routes, note);

  const redraw = () => {
    if (document.activeElement !== fader.slider) fader.show(state.params['output.gain']);
    mute.disabled = !state.running;
    mute.classList.toggle('active', state.muted);
    mute.lastChild.textContent = state.muted ? 'Muted' : 'Mute';
    el.classList.toggle('muted', state.muted);
    const on = !!state.params['ui.monitor'];
    hear.box.checked = on;
    const chosen = Object.entries(state.monitorDevices).filter(([, d]) => d.enabled).map(([n]) => n);
    const several = chosen.length > 1 ? ['*', `${chosen.length} outputs`] : null;
    fillOutputs(picker.select, several ? '*' : chosen[0] || '', several);
    picker.wrap.classList.toggle('dim', !on);
    let text = '';
    if (on && state.output && !isCable(state.output)) text = 'Your Output already plays your voice.';
    note.textContent = text;
    note.hidden = !text;
  };
  strips.push({ el, fader, redraw, meter: (msg) => setStripMeter(fader, msg.out) });
  return el;
}

// Hear myself from the mic strip: one device, keeping each device's own volume
function pickMonitorDevice(device) {
  if (!device) return;
  for (const name of Object.keys(state.monitorDevices)) state.monitorDevices[name].enabled = false;
  const had = state.monitorDevices[device];
  state.monitorDevices[device] = { enabled: true, gain: had ? had.gain : -6 };
  save();
  sendMonitor();
  showMixer();
}

// How loud your voice is in the headset: silent unless Hear myself is on
function headsetLevel(db) {
  const playing = currentMonitorOutputs();
  return playing.length ? db + Math.max(...playing.map((d) => d.gain)) : -100;
}

// The headset list at the top: the same choice as Hear myself on the mic strip
function showHeadset() {
  if (!state.gotDevices) return;
  const chosen = Object.keys(state.monitorDevices).filter((n) => state.monitorDevices[n].enabled);
  const several = chosen.length > 1 ? ['*', `${chosen.length} outputs`] : null;
  const current = several ? '*' : chosen[0] || defaultListenDevice();
  fillOutputs($('headset'), current, several, current ? null : 'No headphones or speakers found.');

  const on = state.running && !!state.params['ui.monitor'];
  const failed = on && ((state.monitorState && state.monitorState.devices) || []).find((d) => d.reason === 'failed');
  $('src-out').className = `device source ${failed ? 'warn' : on ? 'good' : 'idle'}`;
  $('src-out').title = failed ? `Could not play on ${failed.name}.` : HEADSET_TITLE;
  if (!on) setMeter('meter-out', -100);
}

function defaultListenDevice() {
  const names = monitorChoices();
  return names.includes(state.devices.defaultOutput) ? state.devices.defaultOutput : names[0] || '';
}

function buildTrackStrip(t) {
  const el = document.createElement('section');
  el.className = 'strip';
  el.dataset.track = t;

  const head = document.createElement('div');
  head.className = 'strip-head';
  const icon = document.createElement('button');
  icon.className = 'strip-icon pick';
  icon.title = 'Change the icon';
  icon.setAttribute('aria-label', `Icon of track ${t + 1}`);
  icon.setAttribute('aria-haspopup', 'true');
  icon.addEventListener('click', (event) => { event.stopPropagation(); openIconPicker(icon, t); });
  const name = document.createElement('input');
  name.className = 'strip-name';
  name.maxLength = 18;
  name.spellcheck = false;
  name.setAttribute('aria-label', `Name of track ${t + 1}`);
  name.title = 'Click to rename';
  name.addEventListener('input', () => { state.tracks[t].name = name.value; save(); });
  name.addEventListener('blur', () => {
    // the name a track starts with is saved in English and shown in the window's language
    if (!name.value.trim() || name.value === tr(TRACKS[t].name)) { state.tracks[t].name = TRACKS[t].name; name.value = tr(TRACKS[t].name); save(); }
  });
  name.addEventListener('keydown', (e) => { if (e.key === 'Enter' || e.key === 'Escape') name.blur(); });
  head.append(icon, name);

  // Programs on this track: a chip each, and a list to add one that is playing sound
  const apps = document.createElement('div');
  apps.className = 'strip-apps';
  const chips = document.createElement('div');
  chips.className = 'chips';
  const add = document.createElement('div');
  add.className = 'device small add-app';
  const addSelect = document.createElement('select');
  addSelect.setAttribute('aria-label', `Add a program to ${TRACKS[t].name}`);
  addSelect.addEventListener('focus', () => api.send({ cmd: 'listApps' }));
  addSelect.addEventListener('change', () => {
    const exe = addSelect.value;
    if (!exe) return;
    addSelect.blur();
    putOnTrack(exe, t);
  });
  add.append(uicon('plus-small', 'add-icon'), addSelect, uicon('angle-small-down', 'caret'));
  const emptyHint = document.createElement('div');   // shows only while the track has no program
  emptyHint.className = 'empty-hint';
  const emptyText = document.createElement('span');
  emptyText.textContent = 'Drag a program here';
  emptyHint.append(uicon('apps'), emptyText);
  apps.append(emptyHint, chips, add);

  const fader = makeFader(FADER, `${TRACKS[t].name} volume`, (v) => { state.tracks[t].gain = v; sendTracks(); save(); });
  const streamFader = makeFader(FADER, `${TRACKS[t].name} stream volume`, (v) => { state.tracks[t].streamGain = v; sendTracks(); save(); });
  const mute = makeMuteButton(() => { state.tracks[t].mute = !state.tracks[t].mute; sendTracks(); save(); redraw(); });

  // Where its programs play: "Same as Windows" leaves them alone, an output moves them there
  const hear = document.createElement('div');
  hear.className = 'route';
  const hearName = document.createElement('span');
  hearName.className = 'route-name';
  hearName.append(uicon('ear'), document.createTextNode('Your output'));
  // Plays a short chime on the chosen output: is sound coming out there at all?
  const test = document.createElement('button');
  test.className = 'route-test';
  test.title = 'Play a short test sound on this output';
  test.append(uicon('volume'), document.createTextNode('Test'));
  test.addEventListener('click', () => {
    const output = state.tracks[t].output;
    if (!output) return;
    outputTests[output] = { at: Date.now(), pending: true };
    api.send({ cmd: 'testOutput', output });
    redraw();
  });
  hear.append(hearName, test);
  const picker = makeOutputPicker(`Where ${TRACKS[t].name} plays`, (value) => {
    state.tracks[t].output = value;
    state.tracks[t].listen = !!value;
    sendTracks(); save(); redraw();
  });
  const others = makeSwitch({ icon: 'users', text: 'To Clarus Mic' }, (on) => { state.tracks[t].send = on; sendTracks(); save(); redraw(); });

  const routes = document.createElement('div');
  routes.className = 'strip-routes';
  const onStream = makeSwitch({ icon: 'podcast', text: 'To stream' }, (on) => { state.tracks[t].stream = on; sendTracks(); save(); redraw(); });
  routes.append(hear, picker.wrap, others.row, onStream.row);

  const note = document.createElement('p');
  note.className = 'strip-note';

  el.append(head, apps, makeFaderRow(['You', fader, 'you'], ['Stream', streamFader, 'stream']), mute, routes, note);

  function redraw() {
    const track = state.tracks[t];
    if (icon.dataset.icon !== track.icon) {
      icon.dataset.icon = track.icon;
      icon.replaceChildren(uicon(track.icon));
    }
    if (document.activeElement !== name) name.value = TRACKS.some((d) => d.name === track.name) ? tr(track.name) : track.name;
    if (document.activeElement !== fader.slider) fader.show(track.gain);
    mute.classList.toggle('active', track.mute);
    mute.lastChild.textContent = track.mute ? 'Muted' : 'Mute';
    el.classList.toggle('muted', track.mute);
    mute.title = state.streamer.on && track.stream ? 'Mutes it for you only. Your stream still hears it.' : '';
    if (document.activeElement !== streamFader.slider) streamFader.show(track.streamGain);
    el.classList.toggle('off-stream', !track.stream);
    onStream.box.checked = track.stream;
    onStream.row.hidden = !state.streamer.on;
    others.box.checked = track.send;
    others.row.hidden = streamIsMic();
    const shared = streamIsMic() ? track.stream : track.send;
    fillOutputs(picker.select, track.listen ? track.output : '', null, 'Same as Windows');
    test.hidden = !(track.listen && track.output);
    test.disabled = !state.running;
    test.title = state.running ? 'Play a short test sound on this output' : 'Start Clarus to play a test sound';

    // Chips for the programs on this track
    const mine = Object.entries(state.apps).filter(([, a]) => a.enabled && a.track === t).map(([exe]) => exe);
    chips.textContent = '';
    for (const exe of mine) {
      const chip = makeChip(exe);
      const remove = document.createElement('button');
      remove.className = 'chip-x';
      remove.setAttribute('aria-label', `Take ${appLabel(exe)} off ${track.name}`);
      remove.append(uicon('cross-small'));
      remove.addEventListener('click', () => takeOffTrack(exe));
      chip.append(remove);
      chips.append(chip);
    }

    // The add list: programs playing sound now that are not on this track
    if (document.activeElement !== addSelect) {
      addSelect.textContent = '';
      const first = document.createElement('option');
      first.value = '';
      first.textContent = mine.length ? 'Add another' : 'Pick a program';
      addSelect.append(first);
      if (state.appsSupported && !mine.includes(SYSTEM)) {
        const o = document.createElement('option');
        o.value = SYSTEM;
        const elsewhere = state.apps[SYSTEM] && state.apps[SYSTEM].enabled;
        o.textContent = elsewhere ? `System sound (move from ${state.tracks[state.apps[SYSTEM].track].name})` : 'System sound (all other programs)';
        addSelect.append(o);
      }
      for (const exe of state.runningApps) {
        if (mine.some((m) => sameExe(m, exe))) continue;
        const o = document.createElement('option');
        o.value = exe;
        const elsewhere = Object.entries(state.apps).find(([k, a]) => a.enabled && sameExe(k, exe));
        o.textContent = elsewhere ? `${exe} (move from ${state.tracks[elsewhere[1].track].name})` : exe;
        addSelect.append(o);
      }
      if (!state.runningApps.length) {
        const o = document.createElement('option');
        o.disabled = true;
        o.textContent = 'Nothing is playing sound right now';
        addSelect.append(o);
      }
      addSelect.value = '';
    }

    // An empty track does nothing, so say so plainly and point at the list
    const empty = state.appsSupported && !mine.length;
    el.classList.toggle('empty', empty);
    add.classList.toggle('attention', empty);

    // One short note, most useful first
    const info = ((state.monitorState && state.monitorState.tracks) || [])[t] || {};
    const moving = track.listen && track.output;
    const hasSystem = mine.includes(SYSTEM);
    const running = mine.filter((exe) => exe !== SYSTEM && isRunning(exe));
    let text = '';
    let warn = false;
    let tip = '';
    const tested = moving && outputTests[track.output];
    const away = info.elsewhere || [];
    const callApp = streamIsMic() && track.stream && mine.find((exe) => CALL_APPS.test(exe));
    if (tested && Date.now() - tested.at < 8000) {
      ({ text, warn } = testNote(tested, track.output));
    }
    else if (!state.appsSupported) text = LINUX ? 'Program volumes aren\'t available on Linux yet.' : 'Needs Windows 10 (2021 update) or newer.';
    else if (empty) text = 'No program on this track yet, so it plays nothing. Pick one in the list above.';
    else if (callApp) { text = `Friends in ${callApp} would hear themselves.`; warn = true; tip = 'Send the stream mix to another output, or take this track off the stream.'; }
    else if (moving && info.reason === 'missing') { text = `Could not find ${track.output}. Pick another output.`; warn = true; }
    else if (moving && info.reason === 'failed') { text = `Windows would not move it to ${track.output}.`; warn = true; }
    else if (moving && info.outputMuted) { text = `${track.output} is muted in Windows, so nothing plays there. Unmute it with the speaker icon in the taskbar, or pick another output.`; warn = true; }
    else if (moving && info.outputVolume === 0) { text = `${track.output} is turned all the way down in Windows. Turn it up with the speaker icon in the taskbar.`; warn = true; }
    else if (moving && away.length) { text = `${away.join(', ')} ${away.length > 1 ? 'still play' : 'still plays'} on another output. Close and open ${away.length > 1 ? 'them' : 'it'} again to move ${away.length > 1 ? 'them' : 'it'} to ${track.output}.`; warn = true; }
    else if (moving && info.copy && info.reason === 'same') { text = 'That output is the Clarus mic. Pick your headset or speakers.'; warn = true; }
    else if (moving && info.copy && info.reason === 'failed') { text = `Could not play on ${track.output}.`; warn = true; }
    else if (moving && info.copy && info.reason === 'full') { text = 'Six outputs at most can play at once.'; warn = true; }
    else if (moving && info.copy) text = 'This Windows cannot move programs, so Clarus plays a copy here. Set the program\'s output in the Windows Volume mixer to stop hearing it twice.';
    else if (hasSystem && moving) text = `Every program that is not on another track plays on ${track.output}. Call apps like Discord stay where they are.`;
    else if (hasSystem && shared) text = 'Others hear every program that is not on another track. Call apps like Discord are left out, so friends never hear themselves.';
    else if (moving && !running.length) text = `Start ${mine[0]} and it plays on ${track.output}.`;
    else if (moving && info.on) text = `${running.join(', ')} ${running.length > 1 ? 'play' : 'plays'} on ${track.output}.`;
    else if (!shared && !moving && !state.streamer.on) text = 'Pick where it plays, or switch on To Clarus Mic.';
    // Problems and the test's answer show under the track; the rest is a tip on its name
    const shown = warn || (tested && Date.now() - tested.at < 8000);
    note.textContent = shown ? text : '';
    note.title = tip;
    note.hidden = !shown;
    note.classList.toggle('warn', warn);
    head.title = shown ? '' : text;
  }

  strips.push({ el, fader, streamFader, redraw, meter: (msg) => {
    setStripMeter(fader, (msg.tracks || [])[t] ?? -100);
    if (state.streamer.on) setStripMeter(streamFader, (msg.stream || [])[t] ?? -100);
  } });
  return el;
}

// A small grid of icons under a track's icon. One open at a time; Escape,
// a click outside or a pick closes it.
let iconPicker = null;

function closeIconPicker() {
  if (!iconPicker) return;
  const { pop, anchor } = iconPicker;
  iconPicker = null;
  pop.remove();
  anchor.setAttribute('aria-expanded', 'false');
  document.removeEventListener('pointerdown', onPickerOutside, true);
  document.removeEventListener('keydown', onPickerKey, true);
}

function onPickerOutside(event) {
  if (iconPicker && !iconPicker.pop.contains(event.target) && !iconPicker.anchor.contains(event.target)) closeIconPicker();
}

function onPickerKey(event) {
  if (event.key === 'Escape') { event.stopPropagation(); const a = iconPicker.anchor; closeIconPicker(); a.focus(); }
}

function openIconPicker(anchor, t) {
  const same = iconPicker && iconPicker.anchor === anchor;
  closeIconPicker();
  if (same) return;   // a second click on the icon closes it

  const pop = document.createElement('div');
  pop.className = 'icon-picker';
  pop.setAttribute('role', 'listbox');
  pop.setAttribute('aria-label', `Icon for ${state.tracks[t].name}`);
  for (const name of TRACK_ICONS) {
    const b = document.createElement('button');
    b.className = 'icon-choice';
    b.setAttribute('role', 'option');
    b.setAttribute('aria-label', name.replace(/^brand-/, '').replace(/-/g, ' '));
    b.setAttribute('aria-selected', String(state.tracks[t].icon === name));
    b.classList.toggle('active', state.tracks[t].icon === name);
    b.append(uicon(name));
    b.addEventListener('click', () => {
      state.tracks[t].icon = name;
      save();
      closeIconPicker();
      showMixer();
      anchor.focus();
    });
    pop.append(b);
  }

  anchor.closest('.strip').append(pop);
  anchor.setAttribute('aria-expanded', 'true');
  iconPicker = { pop, anchor };
  document.addEventListener('pointerdown', onPickerOutside, true);
  document.addEventListener('keydown', onPickerKey, true);
  (pop.querySelector('.active') || pop.firstChild).focus();
}

function buildMixer() {
  const host = $('strips');
  host.textContent = '';
  strips.length = 0;
  host.append(buildMicStrip());
  for (let t = 0; t < TRACKS.length; t++) host.append(buildTrackStrip(t));
  showMixer();
}

function showMixer() {
  for (const s of strips) s.redraw();
  showStreamer();
  showShelf();
  $('mixer-reset').hidden = !(state.appsSupported && state.canMove);
}

// ---- walkthroughs -------------------------------------------------------------------------
// Every tab has one. It shows the first time the tab opens, and again from the ? in the top
// bar. A spotlight glides from control to control while a card says what each one does.
// `at` gives the element (or elements) to light up; the Mixer's get its first program track.
const TOUR_END = {
  title: 'See this again any time',
  text: ['This button plays the walkthrough again.'],
  at: () => $('tour-start'),
};
const MIXER_TOUR = [
  {
    title: 'Put a program on a track',
    text: ['Pick a program in this list. It shows here once it is playing sound.'],
    at: (s) => s.querySelector('.strip-apps'),
  },
  {
    title: 'Drag and drop',
    text: ['Programs that play sound wait here. Drag one onto a track, from one track to another, or back here to take it off.'],
    at: () => $('app-shelf'),
  },
  {
    title: 'System sound',
    text: ['At the top of the list, <strong>System sound</strong> puts every program that is not on a track of its own here, including ones you start later.',
      'Call apps like Discord are left out, so friends never hear themselves.'],
    at: (s) => s.querySelector('.strip-apps'),
  },
  {
    title: 'Name and icon',
    text: ['Click the icon to change it, and the name to rename the track.'],
    at: (s) => s.querySelector('.strip-head'),
  },
  {
    title: 'Volume and Mute',
    text: ['<strong>Volume</strong> turns the program down from its own volume in Windows, and <strong>Mute</strong> mutes it there, so you and your friends get the same level.',
      'At 0 dB Clarus leaves the program\'s volume alone.'],
    at: (s) => [s.querySelector('.strip-fader'), s.querySelector('.strip-mute')],
  },
  {
    title: 'Your output',
    text: ['Moves the track\'s programs to that output, like Output device in the Windows Volume mixer. <strong>Same as Windows</strong> leaves them where they are.',
      'Some games only switch after a restart. On Windows 10, Clarus plays a copy there instead.'],
    at: (s) => { const r = s.querySelector('.strip-routes'); return r && [r.children[0], r.children[1]]; },
  },
  {
    title: 'Test',
    text: ['Once you pick an output, <strong>Test</strong> appears here and plays two short notes on it, so you can check that sound comes out there at all.',
      'Clarus also warns you when that output is muted or turned all the way down in Windows.'],
    at: (s) => s.querySelector('.strip-routes .route'),
  },
  {
    title: 'To Clarus Mic',
    text: ['Adds the track to the Clarus mic, so the people you talk to hear it too.'],
    at: (s) => { const r = s.querySelector('.strip-routes'); return r && (r.children[2].hidden ? r.children[3] : r.children[2]); },
  },
  {
    title: 'Streamer mode',
    text: ['Gives every track a second fader for your stream, so your viewers can hear another mix than you do.'],
    at: () => [document.querySelector('.streamer-switch'), $('streamer-out')],
  },
  {
    title: 'Everything goes back',
    text: ['Pick Same as Windows, take a program off a track or close Clarus, and it goes back to how it was, even after a crash.',
      'Windows can also put every program back: Settings > System > Sound > Volume mixer > Reset.'],
    at: (s) => { const r = $('mixer-reset'); return r && !r.hidden ? r : s.querySelector('.strip-routes .device'); },
  },
  TOUR_END,
];

const EFFECTS_TOUR = [
  {
    title: 'Mic and headset',
    get text() {
      const voice = outputStatus().text.replace(/&/g, '&amp;').replace(/</g, '&lt;');   // which mic to pick in Discord or a game
      return ['The first list is the mic you speak into. The second is the headset or speakers you hear yourself on.', voice].filter(Boolean);
    },
    at: () => [$('src-in'), $('src-out')],
  },
  {
    title: 'Start and stop',
    text: ['This button starts cleaning your mic, and stops it again.'],
    at: () => $('power'),
  },
  {
    title: 'Voice profile',
    text: ['Ready-made settings for your voice. Pick one, or save your own.'],
    at: () => document.querySelector('.fx-pick'),
  },
  {
    title: 'Before / after',
    text: ['Records you for 5 seconds, then plays it without and with your effects.'],
    at: () => document.querySelector('.fx-shine'),
  },
  {
    title: 'Tools',
    text: ['Smart setup sets everything for your voice after a short test. Auto-switch turns a profile on while Discord, OBS or a game is open.'],
    at: () => document.querySelector('.fx-tools-open'),
  },
  {
    title: 'Equalizer',
    text: ['Drag a point up to make that part of your voice louder, or down to make it quieter.'],
    at: () => document.querySelector('.tone-canvas'),
  },
  {
    title: 'Effects',
    text: ['Each effect has its own card with a switch. The Denoiser is a good one to start with.',
      'Double-click a slider to put it back to its default.'],
    at: () => document.querySelector('.fx-cards [data-effect="denoise"]'),
  },
  TOUR_END,
];

const PHONE_TOUR = [
  {
    title: 'Let my phone connect',
    text: ['Turn this on first. If Windows asks about the network, allow private networks.'],
    at: () => document.querySelector('.phone-allow'),
  },
  {
    title: '1. Get the app',
    text: ['Your phone needs the Clarus Mic app. This card shows how to get it.'],
    at: () => $('phone-get'),
  },
  {
    title: '2. Connect over Wi-Fi',
    text: ['Scan the QR code with Clarus Mic, or type the 4-digit code. The phone and this PC must be on the same Wi-Fi.'],
    at: () => $('phone-wifi'),
  },
  {
    title: 'Or connect by USB cable',
    text: ['A cable has the least delay and works without Wi-Fi.'],
    at: () => $('phone-usb'),
  },
  {
    title: 'Use phone as mic',
    text: ['Once the phone is connected, press this to speak through it. Press it again to go back to your PC mic.'],
    at: () => $('phone-use'),
  },
  TOUR_END,
];

const AI_TOUR = [
  {
    title: 'This PC',
    text: ['Clarus checks your PC and suggests AI models that run well on it.'],
    at: () => $('ai-pc'),
  },
  {
    title: 'Translated captions',
    text: ['Shows what your teammates say, in your language, on top of the game. The first time, Clarus has to download the models for it.'],
    at: () => document.querySelector('#cap-card .ai-card-head'),
  },
  {
    title: 'Who to listen to',
    text: ['Pick the program your teammates talk in, the language you read and the language they speak.'],
    at: () => [$('cap-app').parentElement, $('cap-target').parentElement, $('cap-source').parentElement],
  },
  {
    title: 'Voice commands',
    text: ['Say “Clarus”, then a command, to mute your mic or change your voice without touching the keyboard.'],
    at: () => document.querySelector('#vc-card .ai-card-head'),
  },
  {
    title: 'Teach Clarus your voice',
    text: ['Say “Clarus” 4 times, and it only answers to you.'],
    at: () => $('vc-voice'),
  },
  {
    title: 'My commands',
    text: ['Make your own: choose what you say and what happens.'],
    at: () => $('vc-add').parentElement,
  },
  TOUR_END,
];

const TOURS = { effects: EFFECTS_TOUR, mixer: MIXER_TOUR, phone: PHONE_TOUR, ai: AI_TOUR };
if (LINUX) {   // no program tracks and no captions there yet (styles.css hides the tracks)
  TOURS.mixer = [];
  TOURS.ai = AI_TOUR.filter((s) => !['Translated captions', 'Who to listen to'].includes(s.title));
  document.body.classList.add('linux');
  $('update-check').closest('.settings-group').hidden = true;   // Clarus doesn't update itself there
  $('reset-text').textContent = 'Program volumes aren\'t available on Linux yet.';
}
const tour = { el: null, page: '', steps: [], step: 0, frame: 0, last: '', at: null };
const tourStill = matchMedia('(prefers-reduced-motion: reduce)');

function tourTargets() {
  // the first program track with a program on it, else the first one
  const strip = (strips.slice(1).find((s) => !s.el.classList.contains('empty')) || strips[1] || {}).el;
  if (!strip) return [];
  const found = tour.steps[tour.step].at(strip);
  return (Array.isArray(found) ? found : [found]).filter((e) => e && e.getClientRects().length);
}

// The part of the window that scrolls the element, if any
const tourScroller = (e) => e.closest('main, .mixer, .phone, .ai');

function tourRect() {
  const targets = tourTargets();
  if (!targets.length) return null;
  const rects = targets.map((e) => e.getBoundingClientRect());
  const pad = 6, edge = 4;
  let left = Math.max(edge, Math.min(...rects.map((r) => r.left)) - pad);
  let top = Math.max(edge, Math.min(...rects.map((r) => r.top)) - pad);
  let right = Math.min(innerWidth - edge, Math.max(...rects.map((r) => r.right)) + pad);
  let bottom = Math.min(innerHeight - edge, Math.max(...rects.map((r) => r.bottom)) + pad);
  const scroller = tourScroller(targets[0]);
  if (scroller) {   // only what is scrolled into view, so the spotlight stays off the bars around it
    const view = scroller.getBoundingClientRect();
    top = Math.max(top, view.top - pad);
    bottom = Math.min(bottom, view.bottom + pad);
    if (bottom - top < 2 * pad) { top = Math.min(Math.max(top, view.top), view.bottom - 2 * pad); bottom = top + 2 * pad; }   // still scrolling to it
  }
  return { left, top, width: right - left, height: bottom - top };
}

// The shade with a rounded hole where the spotlight is
function tourHole(r) {
  const w = innerWidth, h = innerHeight, k = Math.min(12, r.width / 2, r.height / 2);
  const x = r.left, y = r.top, x2 = r.left + r.width, y2 = r.top + r.height;
  return `path(evenodd, "M0 0H${w}V${h}H0Z M${x + k} ${y}H${x2 - k}A${k} ${k} 0 0 1 ${x2} ${y + k}V${y2 - k}A${k} ${k} 0 0 1 ${x2 - k} ${y2}H${x + k}A${k} ${k} 0 0 1 ${x} ${y2 - k}V${y + k}A${k} ${k} 0 0 1 ${x + k} ${y}Z")`;
}

// Glides to the control, and follows it while the window scrolls or changes size.
function placeTour() {
  if (!tour.el) return;
  const goal = tourRect();
  const spot = tour.el.querySelector('.tour-spot');
  const shade = tour.el.querySelector('.tour-shade');
  const card = tour.el.querySelector('.tour-card');
  let r = null;
  if (goal) {
    const from = tour.at || goal;
    const ease = tourStill.matches ? 1 : 0.2;
    r = {};
    for (const k of ['left', 'top', 'width', 'height']) {
      r[k] = Math.abs(goal[k] - from[k]) < 0.5 ? goal[k] : from[k] + (goal[k] - from[k]) * ease;
    }
    tour.at = r;
  }
  const key = r ? [r.left, r.top, r.width, r.height, innerWidth, innerHeight].map((v) => Math.round(v * 2)).join() : 'none';
  if (key !== tour.last) {
    tour.last = key;
    const vw = innerWidth, vh = innerHeight, gap = 12, cw = card.offsetWidth, ch = card.offsetHeight;
    if (r) {
      Object.assign(spot.style, { left: `${r.left}px`, top: `${r.top}px`, width: `${r.width}px`, height: `${r.height}px` });
      spot.hidden = false;
      shade.style.clipPath = tourHole(r);
      // The card sits by where the spotlight is going: below the control if it fits,
      // else above, else beside it, always inside the window
      const g = goal;
      const gb = g.top + g.height, gr = g.left + g.width;
      let top = gb + gap;
      let left = g.left;
      if (top + ch > vh - gap) top = g.top - gap - ch;
      if (top < gap) {
        top = Math.min(Math.max(gap, g.top), vh - ch - gap);
        left = gr + gap + cw <= vw - gap ? gr + gap : g.left - gap - cw;
      }
      card.style.left = `${Math.min(Math.max(gap, left), vw - cw - gap)}px`;
      card.style.top = `${Math.min(Math.max(gap, top), vh - ch - gap)}px`;
    } else {
      spot.hidden = true;
      shade.style.clipPath = 'none';
      card.style.left = `${(vw - cw) / 2}px`;
      card.style.top = `${(vh - ch) / 2}px`;
    }
  }
  tour.frame = requestAnimationFrame(placeTour);
}

function showTourStep(step) {
  tour.step = Math.max(0, Math.min(tour.steps.length - 1, step));
  const s = tour.steps[tour.step];
  const card = tour.el.querySelector('.tour-card');
  card.querySelector('.tour-step').textContent = `Step ${tour.step + 1} of ${tour.steps.length}`;
  card.querySelector('h3').textContent = s.title;
  const body = card.querySelector('.tour-text');
  body.innerHTML = s.text.map((t) => `<p>${t}</p>`).join('');
  card.querySelectorAll('.tour-dots i').forEach((d, i) => d.classList.toggle('on', i <= tour.step));
  card.querySelector('.tour-back').hidden = tour.step === 0;
  const last = tour.step === tour.steps.length - 1;
  card.querySelector('.tour-next').textContent = last ? 'Done' : 'Next';
  card.querySelector('.tour-skip').hidden = last;
  card.classList.remove('enter');
  void card.offsetWidth;   // starts the fade-in again
  card.classList.add('enter');
  const first = tourTargets()[0];
  if (first && tourScroller(first)) {   // to the middle, which leaves room for the card
    first.scrollIntoView({ block: 'center', inline: 'nearest', behavior: tourStill.matches ? 'auto' : 'smooth' });
  }
  tour.last = '';
  card.querySelector('.tour-next').focus();
}

function startTour() {
  if (tour.el || !TOURS[state.page].length) return;
  if (settingsOpen()) showSettings(false);
  tour.page = state.page;
  tour.steps = TOURS[tour.page];
  tour.at = null;
  const el = document.createElement('div');
  el.className = 'tour';
  el.setAttribute('role', 'dialog');
  el.setAttribute('aria-modal', 'true');
  el.setAttribute('aria-label', 'How this tab works');
  el.innerHTML = `
    <div class="tour-shade"></div>
    <div class="tour-spot" hidden></div>
    <div class="tour-card">
      <div class="tour-body">
        <div class="tour-step"></div>
        <h3></h3>
        <div class="tour-text" aria-live="polite"></div>
      </div>
      <div class="tour-dots" aria-hidden="true">${tour.steps.map(() => '<i></i>').join('')}</div>
      <div class="tour-foot">
        <button class="tour-skip">Skip</button>
        <button class="tour-back">Back</button>
        <button class="tour-next">Next</button>
      </div>
    </div>`;
  el.querySelector('.tour-skip').addEventListener('click', endTour);
  el.querySelector('.tour-back').addEventListener('click', () => showTourStep(tour.step - 1));
  el.querySelector('.tour-next').addEventListener('click', () => {
    if (tour.step === tour.steps.length - 1) endTour();
    else showTourStep(tour.step + 1);
  });
  document.body.append(el);
  $('mixer').classList.add('touring');   // empty tracks show their controls meanwhile
  tour.el = el;
  document.addEventListener('keydown', onTourKey, true);
  showTourStep(0);
  placeTour();
}

function endTour() {
  if (!tour.el) return;
  cancelAnimationFrame(tour.frame);
  document.removeEventListener('keydown', onTourKey, true);
  tour.el.remove();
  $('mixer').classList.remove('touring');
  tour.el = null;
  if (!state.toursSeen[tour.page]) { state.toursSeen[tour.page] = true; save(); }
  $('tour-start').focus({ focusVisible: false });
}

function onTourKey(event) {
  const rtl = document.documentElement.dir === 'rtl';
  if (event.key === 'Escape') endTour();
  else if (event.key === (rtl ? 'ArrowLeft' : 'ArrowRight')) { if (tour.step < tour.steps.length - 1) showTourStep(tour.step + 1); }
  else if (event.key === (rtl ? 'ArrowRight' : 'ArrowLeft')) { if (tour.step > 0) showTourStep(tour.step - 1); }
  else if (event.key === 'Tab') {   // stays on the card: the page behind it is covered
    const buttons = [...tour.el.querySelectorAll('.tour-foot button')].filter((b) => !b.hidden);
    const at = buttons.indexOf(document.activeElement);
    buttons[(at + (event.shiftKey ? -1 : 1) + buttons.length) % buttons.length].focus();
  }
  else return;
  event.preventDefault();
  event.stopPropagation();
}

$('tour-start').addEventListener('click', startTour);

// The first time a tab is opened, once it is drawn. Not over settings or another window.
function maybeStartTour() {
  const page = state.page;
  setTimeout(() => {
    if (state.toursSeen[page] || state.page !== page || settingsOpen() || document.querySelector('dialog[open]')) return;
    startTour();
  }, 400);
}

function showMixerMeters(msg) {
  if (state.page !== 'mixer' || settingsOpen()) return;
  for (const s of strips) s.meter(msg);
}

function clearMixerMeters() {
  for (const s of strips) {
    for (const f of [s.fader, s.streamFader]) if (f) { f.peak = { db: -100, at: 0 }; setStripMeter(f, -100); }
  }
}

// ---- phone mic ------------------------------------------------------------------------
// The Clarus Mic app on an Android phone or iPhone sends its mic to the engine over Wi-Fi or
// a USB cable. The engine treats it like any other mic, so cleanup and the virtual
// mic work the same. Over Wi-Fi the phone needs the four-digit code shown here.
const PHONE_INPUT = ':phone';
const PHONE_PORT = 47811;
const PHONE_APP_PORT = 47812;

function newPhoneCode() {
  const n = new Uint32Array(1);
  crypto.getRandomValues(n);
  return String(1000 + (n[0] % 9000));
}

function sendPhoneSettings() {
  api.send({ cmd: 'phone.set', enabled: state.phone.enabled, code: state.phone.code, port: PHONE_PORT });
}

function setPhoneEnabled(on) {
  if (state.phone.enabled === on) return;
  state.phone.enabled = on;
  if (!on) state.phoneUsb = null;
  sendPhoneSettings();
  api.phoneUsbWatch(on, state.phone.adbPath, state.phone.iproxyPath);
  save();
  showPhone();
}

// The phone's name as people know it, e.g. "Pixel 7"
function phoneName() {
  const info = state.phoneInfo;
  return info && info.connected && info.device ? info.device : 'your phone';
}

function phoneMicStatus() {
  const info = state.phoneInfo || {};
  if (info.error === 'port') return ['bad', 'Another program is using port 47811, so your phone cannot connect. Close it, then switch Let my phone connect off and on again on the Phone mic page.'];
  if (!state.running) return ['idle', 'Your phone is selected. Press Enable Clarus, then tap the mic in Clarus Mic on the phone.'];
  if (!info.connected) return ['warn', 'Waiting for your phone. Open Clarus Mic on it and tap the mic. The Phone mic page shows how.'];
  const name = phoneName();
  if (state.muted) return ['warn', `Muted. Nobody hears ${name}.`];
  if (signal.silentTicks >= 50) return ['bad', `No sound from ${name}. Check that Clarus Mic is not muted and the phone mic is not covered.`];
  if (Date.now() - signal.heardAt < 1500) return ['good voice', `Hearing you on ${name}`];
  if (signal.everHeard) return ['good', `${name} is working`];
  if (!signal.gotSound) return ['idle', `Connecting to ${name}`];
  return ['warn', `${name} is connected, but no voice yet. Say something to check it.`];
}

function showPhoneDelay(ms) {
  const rounded = Math.round(ms / 10) * 10;
  if (rounded === state.phoneDelay) return;
  state.phoneDelay = rounded;
  if (state.page === 'phone') showPhone();
}

function useWords(name) {
  return name.length > 22 ? `${name.slice(0, 21)}…` : name;
}

// Picks the phone as the mic and starts, or goes back to the mic used before
function togglePhoneMic() {
  if (state.input === PHONE_INPUT) {
    const back = state.devices.inputs.includes(state.phone.lastMic) ? state.phone.lastMic
      : (state.devices.inputs.find((n) => !isVirtualInput(n)) || state.devices.inputs[0] || '');
    chooseDevice('input', back);
  } else {
    if (state.input) state.phone.lastMic = state.input;
    setPhoneEnabled(true);
    chooseDevice('input', PHONE_INPUT);
    if (!state.running) $('power').click();
  }
  showPhone();
}

function phoneHeadline() {
  const info = state.phoneInfo || {};
  const isMic = state.input === PHONE_INPUT;
  if (!state.phone.enabled) return ['off', 'Use your phone as the mic', 'Your Android phone or iPhone records your voice and Clarus cleans it, like a mic plugged into this PC. Turn on Let my phone connect to start.'];
  if (info.error === 'port') return ['bad', 'Your phone cannot connect yet', 'Another program is using port 47811. Close it, then switch Let my phone connect off and on again.'];
  if (info.connected) {
    const via = info.via === 'usb' ? 'by USB' : 'over Wi-Fi';
    const delay = state.phoneDelay !== null && isMic && state.running ? ` About ${Math.max(10, state.phoneDelay)} ms of sound is waiting between the phone and Clarus.` : '';
    const kHz = info.rate ? `${Math.round(info.rate / 100) / 10} kHz` : '';
    const quality = info.format === 'f32'
      ? ` Full quality: ${kHz}, 32-bit.`
      : ` Sound comes in at ${kHz}, 16-bit. Update Clarus Mic on the phone for full quality.`;
    if (isMic && state.running) return ['good', `${phoneName()} is your mic`, `Connected ${via}. Clarus is cleaning it and sending it on like any mic.${quality}${delay}`];
    if (isMic) return ['good', `${phoneName()} is connected ${via}`, `Press Enable Clarus to use it as your mic.${quality}`];
    return ['good', `${phoneName()} is connected ${via}`, `Press Use phone as mic to switch to it.${quality}`];
  }
  if (info.refusedReason === 'code') return ['warn', 'Wrong code', `${info.refusedDevice || 'A phone'} tried to connect over Wi-Fi with the wrong code. Type the code shown below in Clarus Mic.`];
  if (info.refusedReason === 'rate') return ['warn', 'This phone is not supported', `${info.refusedDevice || 'A phone'} sent sound Clarus cannot use. Update Clarus Mic on the phone.`];
  return ['wait', 'Waiting for your phone', isMic ? 'Open Clarus Mic on the phone and tap the mic. Your phone will be the mic as soon as it connects.' : 'Open Clarus Mic on the phone and tap the mic.'];
}

function showPhone() {
  if (!$('phone')) return;
  const info = state.phoneInfo || {};
  const on = state.phone.enabled;
  const [tone, title, sub] = phoneHeadline();
  $('phone-state').className = `phone-state ${tone}`;
  $('phone-title').textContent = title;
  $('phone-sub').textContent = sub;
  $('phone-enabled').checked = on;

  const isMic = state.input === PHONE_INPUT;
  const use = $('phone-use');
  use.classList.toggle('primary', !isMic);
  use.querySelector('span').textContent = isMic
    ? (state.phone.lastMic && state.devices.inputs.includes(state.phone.lastMic) ? `Back to ${useWords(state.phone.lastMic)}` : 'Back to my PC mic')
    : 'Use phone as mic';

  // 1. the app
  const address = (info.addresses || [])[0];
  const urlBox = $('phone-url-box');
  urlBox.hidden = !(on && info.listening && address);
  if (!urlBox.hidden) $('phone-url').textContent = `http://${address}:${PHONE_APP_PORT}`;
  $('phone-get-text').textContent = !on
    ? 'Android: turn on Let my phone connect, then open a link in your phone\'s browser to download Clarus Mic. Android 6 or newer.'
    : (address ? 'Android: download Clarus Mic on the phone, then open the file to install it. Android may ask you to allow installs from your browser first.'
               : 'Android: this PC is not on a network right now, so the phone cannot download the app over Wi-Fi. Use Install on phone under USB instead.');

  // 2. Wi-Fi
  $('phone-code').textContent = state.phone.code;
  $('phone-pc').textContent = info.pc || 'this PC';
  drawPhoneQr(on && info.listening ? phonePairLink(info) : '');
  const others = (info.addresses || []).join(', ');
  $('phone-wifi-fine').textContent = !on ? 'Turn on Let my phone connect first.'
    : (others ? `If the phone does not see this PC, type its address in Clarus Mic: ${others}` : 'This PC is not on Wi-Fi or a network cable right now.');

  // USB
  showPhoneUsb();
}

// The QR code that Clarus Mic scans: every address of this PC, the code and the PC's name.
// Both apps own clarusmic://, so the phone's camera app opens Clarus Mic with it too.
function phonePairLink(info) {
  const hosts = (info.addresses || []).filter((a) => /^\d{1,3}(\.\d{1,3}){3}$/.test(a));
  if (!hosts.length || !/^\d{4}$/.test(state.phone.code)) return '';
  const name = (info.pc || '').slice(0, 40);
  return `clarusmic://connect?host=${hosts.join(',')}&code=${state.phone.code}${name ? `&name=${encodeURIComponent(name)}` : ''}`;
}

let shownQr = null;
function drawPhoneQr(text) {
  const box = $('phone-qr-box');
  box.classList.toggle('off', !text);
  if (text === shownQr) return;
  shownQr = text;
  const canvas = $('phone-qr');
  const ctx = canvas.getContext('2d');
  const size = 148;
  const scale = window.devicePixelRatio || 1;
  canvas.width = size * scale;
  canvas.height = size * scale;
  ctx.setTransform(scale, 0, 0, scale, 0, 0);
  ctx.fillStyle = '#ffffff';            // QR codes read best dark on white, in both themes
  ctx.fillRect(0, 0, size, size);
  if (!text || typeof qrcode !== 'function') return;
  const qr = qrcode(0, 'M');
  qr.addData(text);
  qr.make();
  const count = qr.getModuleCount();
  const quiet = 3;                      // white margin, in modules
  const cell = size / (count + quiet * 2);
  ctx.fillStyle = '#0b0b0c';
  for (let r = 0; r < count; r++) {
    for (let c = 0; c < count; c++) {
      if (qr.isDark(r, c)) ctx.fillRect(Math.floor((c + quiet) * cell), Math.floor((r + quiet) * cell), Math.ceil(cell), Math.ceil(cell));
    }
  }
}

const phoneInstalls = new Map();  // serial -> 'busy' or { ok, message }

function showPhoneUsb() {
  const usb = state.phoneUsb;
  const list = $('phone-devices');
  list.textContent = '';
  $('phone-adb-pick').hidden = true;
  $('phone-adb-get').hidden = true;
  $('phone-iproxy-pick').hidden = true;
  let text;
  if (!state.phone.enabled) text = 'Turn on Let my phone connect to look for a phone on USB.';
  else if (!usb) text = 'Looking for phones on USB…';
  else {
    const androids = usb.adb && !usb.error ? usb.devices : [];
    const iphone = usb.iphone || { tools: false, devices: [], driver: true };
    const iphones = iphone.tools && iphone.driver ? iphone.devices : [];
    const anyReady = androids.some((d) => d.ready) || iphones.some((d) => d.ready);
    const missing = [];
    if (!usb.adb) {
      missing.push('Android phones need adb, Android\'s free USB tool: get Platform-Tools, unzip it anywhere, then press Find adb.exe.');
      $('phone-adb-pick').hidden = false;
      $('phone-adb-get').hidden = false;
    } else if (usb.error) {
      missing.push('adb stopped answering. Unplug the Android phone, plug it in again, and wait a few seconds.');
    }
    if (!iphone.tools) {
      missing.push('iPhones need the free iproxy tool from libimobiledevice: download a Windows build, unzip it, then press Find iproxy.exe.');
      $('phone-iproxy-pick').hidden = false;
    } else if (!iphone.driver) {
      missing.push('iPhones need Apple\'s iPhone driver: install the Apple Devices app (or iTunes) from the Microsoft Store, then plug the iPhone in again.');
    }

    if (anyReady) text = 'Ready. In Clarus Mic, choose USB cable and tap the mic.';
    else if (androids.some((d) => d.state === 'unauthorized')) text = 'Your phone is plugged in. Unlock it and tap Allow when it asks to allow USB debugging.';
    else if (iphones.some((d) => !d.trusted)) text = 'Your iPhone is plugged in. Unlock it and tap Trust when it asks to trust this computer.';
    else if (androids.length || iphones.length) text = 'Your phone is plugged in. Clarus is setting up the connection…';
    else text = 'Plug your phone in with its USB cable. Android phones also need USB debugging: Settings > About phone > tap Build number 7 times, then Settings > Developer options > USB debugging.';
    if (missing.length && !anyReady) text += ' ' + missing.join(' ');

    for (const d of androids) list.append(androidRow(d, usb));
    for (const d of iphones) {
      const li = document.createElement('li');
      const name = document.createElement('span');
      name.className = 'phone-device-name';
      name.textContent = d.name || 'iPhone';
      const what = document.createElement('span');
      what.className = 'phone-device-state';
      what.textContent = d.live ? 'Connected' : d.ready ? 'Ready' : d.trusted ? 'Setting up…' : 'Tap Trust on the iPhone';
      li.className = d.ready ? 'ready' : '';
      li.append(name, what);
      list.append(li);
    }
  }
  $('phone-usb-text').textContent = text;
}

function androidRow(d, usb) {
  const li = document.createElement('li');
  const name = document.createElement('span');
  name.className = 'phone-device-name';
  name.textContent = d.model || d.serial;
  const what = document.createElement('span');
  what.className = 'phone-device-state';
  what.textContent = d.ready ? 'Ready' : d.state === 'unauthorized' ? 'Tap Allow on the phone' : d.state === 'offline' ? 'Not answering' : 'Setting up…';
  li.className = d.ready ? 'ready' : '';
  li.append(name, what);
  if (d.ready && usb.app) {
    const install = document.createElement('button');
    install.className = 'ghost';
    install.title = 'Installs or updates Clarus Mic on this phone over the cable';
    // The list is redrawn often, so the install result is kept per phone
    const done = phoneInstalls.get(d.serial);
    install.textContent = !done ? 'Install on phone' : done === 'busy' ? 'Installing…' : done.ok ? 'Installed' : 'Try again';
    install.disabled = done === 'busy' || (done && done.ok);
    if (done && done !== 'busy') what.textContent = done.ok ? 'Clarus Mic is installed' : `Not installed: ${done.message || 'the phone said no'}`;
    install.addEventListener('click', async () => {
      phoneInstalls.set(d.serial, 'busy');
      showPhoneUsb();
      const r = await api.installPhoneApp(d.serial);
      phoneInstalls.set(d.serial, { ok: r.ok, message: r.message });
      showPhoneUsb();
    });
    li.append(install);
  }
  return li;
}

$('phone-enabled').addEventListener('change', (e) => {
  const on = e.target.checked;
  // The phone is the mic: switching connections off goes back to the PC mic
  if (!on && state.input === PHONE_INPUT) togglePhoneMic();
  setPhoneEnabled(on);
});
$('phone-use').addEventListener('click', togglePhoneMic);
$('phone-new-code').addEventListener('click', () => {
  state.phone.code = newPhoneCode();
  sendPhoneSettings();
  save();
  showPhone();
});
$('phone-adb-get').addEventListener('click', () => api.openLink('platformtools'));
$('phone-adb-pick').addEventListener('click', async () => {
  const r = await api.pickAdb();
  if (!r.picked) return;
  if (!r.ok) { $('phone-usb-text').textContent = 'That file is not adb. Pick adb.exe in the platform-tools folder.'; return; }
  state.phone.adbPath = r.path;
  save();
});
$('phone-iproxy-pick').addEventListener('click', async () => {
  const r = await api.pickIproxy();
  if (!r.picked) return;
  if (!r.ok) { $('phone-usb-text').textContent = 'That folder does not have iproxy.exe and idevice_id.exe. Pick iproxy.exe in the unzipped libimobiledevice folder.'; return; }
  state.phone.iproxyPath = r.path;
  save();
});
api.onPhoneUsb((info) => {
  state.phoneUsb = info;
  if (state.page === 'phone') showPhoneUsb();
});

// ---- page: voice effects or the mixer ------------------------------------------------------
function showPage(page) {
  state.page = PAGES.includes(page) ? page : 'effects';
  if (tour.el && tour.page !== state.page) endTour();
  $('cards').hidden = state.page !== 'effects';
  $('mixer').hidden = state.page !== 'mixer';
  $('phone').hidden = state.page !== 'phone';
  $('ai').hidden = state.page !== 'ai';
  $('tour-start').hidden = !TOURS[state.page].length;
  document.body.classList.toggle('page-mixer', state.page === 'mixer');
  document.body.classList.toggle('page-phone', state.page === 'phone');
  document.body.classList.toggle('page-ai', state.page === 'ai');
  for (const b of $('page-choice').children) {
    const selected = b.dataset.page === state.page;
    b.classList.toggle('selected', selected);
    b.setAttribute('aria-selected', String(selected));
  }
  if (state.page === 'mixer') { api.send({ cmd: 'listApps' }); showMixer(); }
  if (state.page === 'phone') showPhone();
  if (state.page === 'ai') aiShow();
  maybeStartTour();
}
const PAGES = ['effects', 'mixer', 'phone', 'ai'];

$('page-choice').addEventListener('click', (event) => {
  const b = event.target.closest('button');
  if (!b) return;
  if (settingsOpen()) showSettings(false);
  showPage(b.dataset.page);
  save();
});

// A two-way control: drag the dot, or use the arrow keys. x and y run from -1 to 1.
function buildPad(card) {
  const pad = document.createElement('div');
  pad.className = 'pad';
  pad.tabIndex = 0;
  pad.setAttribute('role', 'group');
  pad.setAttribute('aria-label', `${card.title}: arrow keys move the dot, Home resets it`);

  for (const [side, caption] of [['top', 'Presence'], ['bottom', 'Echo'], ['left', 'Warm'], ['right', 'Bright']]) {
    const label = document.createElement('span');
    label.className = `pad-label ${side}`;
    label.textContent = caption;
    pad.append(label);
  }

  const voice = document.createElement('i');
  voice.className = 'pad-voice';
  voice.title = 'Your voice right now';
  const dot = document.createElement('i');
  dot.className = 'pad-dot';
  pad.append(voice, dot);

  const INSET = 14;   // keeps the dot fully inside the pad
  const clamp = (v) => Math.max(-1, Math.min(1, v));
  const snap = (v) => (Math.abs(v) < 0.07 ? 0 : Math.round(v * 100) / 100);   // a small detent at the centre

  const move = (x, y) => {
    setParam(card.pad.x, snap(clamp(x)));
    setParam(card.pad.y, snap(clamp(y)));
  };

  const fromPointer = (event) => {
    const r = pad.getBoundingClientRect();
    move(((event.clientX - r.left - INSET) / (r.width - 2 * INSET)) * 2 - 1,
         -(((event.clientY - r.top - INSET) / (r.height - 2 * INSET)) * 2 - 1));
  };

  pad.addEventListener('pointerdown', (event) => { pad.setPointerCapture(event.pointerId); fromPointer(event); });
  pad.addEventListener('pointermove', (event) => { if (pad.hasPointerCapture(event.pointerId)) fromPointer(event); });
  pad.addEventListener('dblclick', () => move(0, 0));
  pad.addEventListener('keydown', (event) => {
    const step = { ArrowLeft: [-0.1, 0], ArrowRight: [0.1, 0], ArrowUp: [0, 0.1], ArrowDown: [0, -0.1] }[event.key];
    if (event.key === 'Home') move(0, 0);
    else if (step) move(state.params[card.pad.x] + step[0], state.params[card.pad.y] + step[1]);
    else return;
    event.preventDefault();
  });

  refreshers.push(() => {
    const tx = (state.params[card.pad.x] + 1) / 2;
    const ty = 1 - (state.params[card.pad.y] + 1) / 2;
    dot.style.left = `calc(${INSET}px + (100% - ${2 * INSET}px) * ${tx})`;
    dot.style.top = `calc(${INSET}px + (100% - ${2 * INSET}px) * ${ty})`;
  });

  return pad;
}

// One-tap styles: each sets the pad and the sliders under it, and turns the card on.
function buildPresets(card) {
  const box = document.createElement('div');
  box.className = 'choice presets';
  box.setAttribute('aria-label', `${card.title} styles`);
  const buttons = card.presets.map((preset) => {
    const b = document.createElement('button');
    b.textContent = preset.name;
    if (preset.hint) b.title = preset.hint;
    b.addEventListener('click', () => {
      for (const [param, value] of Object.entries(preset.values)) setParam(param, value);
      if (card.enable) setParam(card.enable.param, true);
    });
    box.append(b);
    return [preset, b];
  });
  refreshers.push(() => {
    for (const [preset, b] of buttons) {
      const match = Object.entries(preset.values).every(([param, value]) => Math.abs(state.params[param] - value) < 0.005);
      b.classList.toggle('selected', match);
    }
  });
  return box;
}

// ---- your tone: what the Equalizer and Voice color do together ----------------------------
// The same filters as the engine (DspChain.h), so the curve is what your friends hear: the
// Equalizer's bands, Voice color's warm/bright, presence and radio-voice filters, the engine's
// rule that the two may not boost one sound more than the stronger of them does alone (Voice
// color's tone is scaled down to fit), and the loudness trim that keeps boosts out of the limiter.
const TONE_SR = 48000;
function biquadDb(kind, f0, gainDb, q, f) {
  if (!gainDb) return 0;
  const A = 10 ** (gainDb / 40), w0 = (2 * Math.PI * f0) / TONE_SR, cs = Math.cos(w0), sn = Math.sin(w0);
  let b, a;
  if (kind === 'peak') {
    const al = sn / (2 * q);
    b = [1 + al * A, -2 * cs, 1 - al * A]; a = [1 + al / A, -2 * cs, 1 - al / A];
  } else {
    const be = 2 * Math.sqrt(A) * (sn / 2) * Math.SQRT2;
    if (kind === 'low') {
      b = [A * ((A + 1) - (A - 1) * cs + be), 2 * A * ((A - 1) - (A + 1) * cs), A * ((A + 1) - (A - 1) * cs - be)];
      a = [(A + 1) + (A - 1) * cs + be, -2 * ((A - 1) + (A + 1) * cs), (A + 1) + (A - 1) * cs - be];
    } else {
      b = [A * ((A + 1) + (A - 1) * cs + be), -2 * A * ((A - 1) + (A + 1) * cs), A * ((A + 1) + (A - 1) * cs - be)];
      a = [(A + 1) - (A - 1) * cs + be, 2 * ((A - 1) - (A + 1) * cs), (A + 1) - (A - 1) * cs - be];
    }
  }
  const w = (2 * Math.PI * f) / TONE_SR;
  const mag = (c) => {
    const re = c[0] + c[1] * Math.cos(w) + c[2] * Math.cos(2 * w);
    const im = -(c[1] * Math.sin(w) + c[2] * Math.sin(2 * w));
    return re * re + im * im;
  };
  return 10 * Math.log10(mag(b) / mag(a));
}
const SHAPES = ['peak', 'low', 'high'];
const eqFilter = (p, { param }) => [SHAPES[p[`${param}.shape`]], p[`${param}.freq`], p[param], p[`${param}.q`]];
const eqFilters = (p) => EQ_POINTS.map((pt) => eqFilter(p, pt));
function colorFilters(p, k) {
  const x = p['color.x'] || 0, y = p['color.y'] || 0, r = p['color.radio'] || 0;
  return [['low', 220, -6 * x * k, 0], ['high', 4500, 6 * x * k, 0], ['peak', 3000, y > 0 ? 7 * y * k : 0, 0.9],
    ['peak', 150, 4.5 * r * k, 0.8], ['peak', 420, -2.5 * r * k, 1.0], ['peak', 4000, 3 * r * k, 0.8], ['high', 10000, 2 * r * k, 0]];
}
const sumDb = (filters, f) => filters.reduce((t, [kind, f0, g, q]) => t + biquadDb(kind, f0, g, q, f), 0);
const TONE_GRID = Array.from({ length: 220 }, (_, i) => 20 * 1000 ** (i / 219));   // the curve: 20 Hz to 20 kHz
const BOOST_GRID = Array.from({ length: 48 }, (_, i) => 60 * (16000 / 60) ** (i / 47));   // as in the engine
function maxBoost(filters) { return Math.max(0, ...BOOST_GRID.map((f) => sumDb(filters, f))); }

// The curve only changes with these settings, so it is kept until one of them does (the
// graph asks for it on every screen frame).
const TONE_PARAMS = ['eq.enabled', ...Object.keys(EQ_FLAT),
  'color.enabled', 'color.x', 'color.y', 'color.radio'];
let toneKept = null, toneKey = '';
function toneNow(p) {
  const key = TONE_PARAMS.map((name) => p[name]).join();
  if (key !== toneKey) { toneKept = computeTone(p); toneKey = key; }
  return toneKept;
}

function computeTone(p) {
  const eq = !!p['eq.enabled'], col = !!p['color.enabled'];
  let k = 1;
  if (eq && col) {
    const limit = Math.max(6, maxBoost(eqFilters(p)), maxBoost(colorFilters(p, 1)));
    if (maxBoost([...eqFilters(p), ...colorFilters(p, 1)]) > limit + 0.05) {
      let lo = 0, hi = 1;
      for (let i = 0; i < 12; i++) {
        const mid = (lo + hi) / 2;
        if (maxBoost([...eqFilters(p), ...colorFilters(p, mid)]) <= limit) lo = mid; else hi = mid;
      }
      k = lo;
    }
  }
  const filters = [...(eq ? eqFilters(p) : []), ...(col ? colorFilters(p, k) : [])];
  // the loudness trim (typical voice spectrum, octave bands)
  const W = [[125, -2], [250, 0], [500, -1], [1000, -5], [2000, -10], [4000, -13], [8000, -16]];
  let before = 0, after = 0;
  for (const [f, w] of W) { before += 10 ** (w / 10); after += 10 ** (w / 10) * 10 ** (sumDb(filters, f) / 10); }
  const trimDb = after > before ? -10 * Math.log10(after / before) : 0;
  return { eq, col, k, curve: TONE_GRID.map((f) => sumDb(filters, f) + trimDb) };
}

const presetMatches = (preset) => Object.entries(preset.values).every(([key, v]) => Math.abs(state.params[key] - v) < 0.005);
const eqPresets = () => [...cardOf('eq').presets, ...state.eqPresets];
function presetName(icon) {
  const preset = (icon === 'eq' ? eqPresets() : cardOf(icon).presets).find(presetMatches);
  return preset ? preset.name : 'your own settings';
}

// The ten points on the graph are the Equalizer: drag one anywhere (this turns it on), scroll
// over it for its width, double-click to put it back. Arrow keys work too. The line under the
// graph has the exact numbers of the point picked last.
const TONE_RANGE = 12;                       // the graph shows -12 to +12 dB
const toneX = (hz) => Math.log(hz / 20) / Math.log(1000);   // 0..1 across the graph
const tone = { canvas: null, dots: [], rta: null, rtaShown: null, frame: 0, pick: 1, color: '', lastStart: 0 };
const clampTo = (v, lo, hi) => Math.max(lo, Math.min(hi, v));

/** Changes one point: { db, hz, q, shape }, any of them. */
function setPoint(i, change) {
  const { param } = EQ_POINTS[i];
  const values = {};
  if ('db' in change) values[param] = Math.round(clampTo(change.db, -TONE_RANGE, TONE_RANGE) * 10) / 10 || 0;
  if ('hz' in change) {
    const hz = clampTo(change.hz, 20, 20000), step = hz < 200 ? 1 : hz < 1000 ? 5 : hz < 10000 ? 10 : 100;
    values[`${param}.freq`] = Math.round(hz / step) * step;
  }
  if ('q' in change) values[`${param}.q`] = Math.round(clampTo(change.q, 0.3, 8) * 100) / 100;
  if ('shape' in change) values[`${param}.shape`] = change.shape;
  for (const key of Object.keys(values)) if (values[key] === state.params[key]) delete values[key];
  if (!state.params['eq.enabled']) values['eq.enabled'] = true;
  if (Object.keys(values).length) setParams(values);
}
const resetPoint = (i) => setPoint(i, { db: 0, hz: EQ_POINTS[i].hz, q: EQ_POINTS[i].q, shape: EQ_POINTS[i].shape });

function pickPoint(i) {
  if (tone.pick === i) return;
  tone.pick = i;
  tone.showPick();
  queueTone();
}

function resetTone() {
  setParams({ ...cardOf('eq').presets[0].values, ...cardOf('color').presets[0].values, 'eq.enabled': false, 'color.enabled': false });
}

function buildTonePanel() {
  const box = document.createElement('div');
  box.className = 'tone-panel';
  const canvas = document.createElement('canvas');
  canvas.className = 'tone-canvas';
  canvas.setAttribute('role', 'img');
  canvas.setAttribute('aria-label', 'What the Equalizer and Voice color do to your voice, over the live sound of your mic. Drag a point up or down to change that part of your voice.');
  canvas.title = cardOf('eq').hint;
  box.append(canvas);
  tone.canvas = canvas;
  tone.dots = EQ_POINTS.map((pt, i) => {
    const dot = buildDot(pt, i);
    box.append(dot);
    return dot;
  });

  const says = document.createElement('p');
  says.className = 'tone-says';
  const wrap = document.createElement('div');
  wrap.className = 'tone-wrap';
  wrap.append(box, buildPointLine(), says);
  if ('ResizeObserver' in window) new ResizeObserver(queueTone).observe(canvas);

  refreshers.push(() => {
    const t = toneNow(state.params);
    wrap.classList.toggle('eq-off', !t.eq);
    says.hidden = !(t.eq && t.col);          // only needed when the two work together
    tone.color = '';                        // the app colour may have changed: read it again
    says.textContent = '';
    const strong = (txt) => { const b = document.createElement('b'); b.dataset.trSlot = ''; b.textContent = txt; return b; };
    const add = (...parts) => parts.forEach((x) => says.append(typeof x === 'string' ? document.createTextNode(x) : x));
    if (!says.hidden) {
      add('Equalizer: ', strong(presetName('eq')), ' · Voice color: ', strong(presetName('color')), ' · ');
      if (t.k < 0.98) add('Voice color turned down to ', strong(`${Math.round(t.k * 100)} %`), ' so no sound is boosted twice');
      else add('They work together without boosting any sound twice');
    }
    queueTone();
  });
  return wrap;
}

// One point: a coloured dot over the canvas
function buildDot(pt, i) {
  const dot = document.createElement('div');
  dot.className = 'tone-dot';
  dot.tabIndex = 0;
  dot.style.setProperty('--dot', pt.color);
  dot.setAttribute('role', 'slider');
  dot.setAttribute('aria-label', `Point ${i + 1}`);
  dot.setAttribute('aria-valuemin', -TONE_RANGE);
  dot.setAttribute('aria-valuemax', TONE_RANGE);
  const now = () => ({ db: state.params[pt.param], hz: state.params[`${pt.param}.freq`], q: state.params[`${pt.param}.q`] });

  let grab = null;   // while dragging: how far from the dot's middle it was taken
  dot.addEventListener('pointerdown', (e) => {
    if (e.button) return;
    const r = tone.canvas.getBoundingClientRect(), g = toneGeometry(r.width, r.height);
    grab = { x: e.clientX - r.left - g.x(now().hz), y: e.clientY - r.top - g.y(now().db) };
    try { dot.setPointerCapture(e.pointerId); } catch { /* a pointer that is already gone */ }
    dot.classList.add('moving');
    dot.focus({ preventScroll: true });
    pickPoint(i);
    e.preventDefault();
  });
  dot.addEventListener('pointermove', (e) => {
    if (!grab) return;
    const r = tone.canvas.getBoundingClientRect(), g = toneGeometry(r.width, r.height);
    const db = g.db(e.clientY - r.top - grab.y);
    setPoint(i, { db: Math.abs(db) < 0.4 ? 0 : db, hz: g.hz(e.clientX - r.left - grab.x) });
  });
  const end = () => { grab = null; dot.classList.remove('moving'); };
  dot.addEventListener('pointerup', end);
  dot.addEventListener('pointercancel', end);
  dot.addEventListener('dblclick', () => resetPoint(i));
  dot.addEventListener('focus', () => pickPoint(i));
  dot.addEventListener('wheel', (e) => {
    e.preventDefault();   // the width, not the page
    pickPoint(i);
    if (e.deltaY) setPoint(i, { q: now().q * (e.deltaY < 0 ? 1.1 : 1 / 1.1) });
  }, { passive: false });
  dot.addEventListener('keydown', (e) => {
    const up = { ArrowUp: 0.5, ArrowDown: -0.5, PageUp: 3, PageDown: -3 }[e.key];
    const right = { ArrowRight: 1, ArrowLeft: -1 }[e.key];
    if (e.key === 'Home') resetPoint(i);
    else if (up) setPoint(i, { db: now().db + up });
    else if (right) setPoint(i, { hz: now().hz * 2 ** (right / 12) });
    else return;
    e.preventDefault();
  });

  refreshers.push(() => {
    const { db, hz } = now();
    const { left, right, top, bottom } = tonePad();
    dot.style.left = `calc(${left}px + (100% - ${left + right}px) * ${toneX(hz)})`;
    dot.style.top = `calc(${top}px + (100% - ${top + bottom}px) * ${(TONE_RANGE - db) / (2 * TONE_RANGE)})`;
    dot.setAttribute('aria-valuenow', db);
    dot.setAttribute('aria-valuetext', `${formatHz(hz)}, ${signedDb(db)}`);
  });
  return dot;
}

// Under the graph: the picked point in numbers, and what it does to your voice
function buildPointLine() {
  const line = document.createElement('div');
  line.className = 'tone-line';
  const name = document.createElement('b');
  name.className = 'tone-name';
  line.append(name);
  const field = (label, unit, step, read, write) => {
    const box = document.createElement('label');
    box.className = 'tone-field';
    const text = document.createElement('span');
    text.textContent = label;
    const input = document.createElement('input');
    input.type = 'number';
    input.step = step;
    const show = () => { input.value = read(EQ_POINTS[tone.pick].param); };
    input.addEventListener('change', () => { if (input.value !== '') setPoint(tone.pick, write(Number(input.value))); show(); });
    const end = document.createElement('small');
    end.textContent = unit;
    box.append(text, input, end);
    line.append(box);
    return { box, input, show };
  };
  const hz = field('Frequency', 'Hz', 1, (p) => state.params[`${p}.freq`], (v) => ({ hz: v }));
  const db = field('Gain', 'dB', 0.5, (p) => state.params[p], (v) => ({ db: v }));
  const q = field('Q', '', 0.1, (p) => state.params[`${p}.q`], (v) => ({ q: v }));
  q.box.title = 'Higher is narrower. You can also scroll over the point.';
  const { wrap, select } = makeOutputPicker('Shape', (v) => setPoint(tone.pick, { shape: Number(v) }));
  ['Bell', 'Low shelf', 'High shelf'].forEach((text, i) => {
    const o = document.createElement('option');
    o.value = i;
    o.textContent = text;
    select.append(o);
  });
  const says = document.createElement('span');
  says.className = 'tone-range';
  line.append(wrap, says);

  tone.showPick = () => {
    const pt = EQ_POINTS[tone.pick], shape = state.params[`${pt.param}.shape`];
    name.textContent = `Point ${tone.pick + 1}`;
    line.style.setProperty('--dot', pt.color);
    for (const f of [hz, db, q]) if (document.activeElement !== f.input) f.show();
    q.input.disabled = shape !== 0;   // a shelf has no width
    select.value = shape;
    says.textContent = eqWords(state.params[`${pt.param}.freq`], state.params[pt.param]);
    tone.dots.forEach((dot, i) => dot.classList.toggle('picked', i === tone.pick));
  };
  refreshers.push(() => tone.showPick());
  return line;
}

// A menu of presets (the voice profiles and the Equalizer's): it reads Custom as soon as you
// change something, until the settings are a preset again. The button beside it saves what is
// set now, or deletes the preset of your own that is picked.
// what: { label, list(), current(), isOwn(p), pick(p), save(), saveText, remove(p), removeText(p) }
function buildPresetMenu(what) {
  const { wrap, select } = makeOutputPicker(what.label, (i) => { if (i !== '') what.pick(what.list()[i]); });
  wrap.classList.add('preset-menu');
  const act = document.createElement('button');
  act.className = 'preset-act';
  let mine = null, shown = '', actText = '';
  act.addEventListener('click', () => (mine ? what.remove(mine) : what.save()));
  const show = () => {
    const list = what.list(), now = what.current();
    const key = JSON.stringify([!now, list.map((p) => p.name)]);
    if (key !== shown) {
      shown = key;
      select.textContent = '';
      const add = (value, name, own) => {
        const o = document.createElement('option');
        o.value = value;
        o.textContent = name;
        if (own) o.translate = false;
        select.append(o);
      };
      if (!now) add('', 'Custom');
      list.forEach((p, i) => add(i, p.name, what.isOwn(p)));
    }
    select.value = now ? list.indexOf(now) : '';
    mine = now && what.isOwn(now) ? now : null;
    act.hidden = !!now && !mine;
    const text = mine ? what.removeText(mine) : what.saveText;
    if (text !== actText) {
      actText = text;
      act.title = text;
      act.setAttribute('aria-label', text);
      act.replaceChildren(uicon(mine ? 'trash' : 'plus-small'));
    }
  };
  return { parts: [wrap, act], show };
}

function buildEqPresets() {
  const changed = (list) => {
    state.eqPresets = list;
    save();
    refreshers.forEach((fn) => fn());
  };
  const menu = buildPresetMenu({
    label: 'Equalizer preset',
    list: eqPresets,
    current: () => eqPresets().find(presetMatches),
    isOwn: (p) => state.eqPresets.includes(p),
    pick: (p) => setParams({ ...eqLook(p.values), 'eq.enabled': true }),
    saveText: 'Save this preset',
    save: () => askName('Save this preset', '', '', (name) => {
      const old = state.eqPresets.find((p) => p.name.toLowerCase() === name.toLowerCase());
      const values = Object.fromEntries(Object.keys(EQ_FLAT).map((k) => [k, state.params[k]]));
      const p = { id: old ? old.id : `eq-${Date.now().toString(36)}`, name, values };
      changed(old ? state.eqPresets.map((x) => (x === old ? p : x)) : [...state.eqPresets, p]);
    }),
    removeText: () => 'Delete this preset',
    remove: (p) => changed(state.eqPresets.filter((x) => x !== p)),
  });
  refreshers.push(menu.show);
  return menu.parts;
}

// Room around the graph for its scales, and on top for the named ranges (not in the compact window)
const tonePad = () => ({ left: 44, right: 16, top: state.compact ? 16 : 48, bottom: 30 });
function toneGeometry(w, h) {
  const { left, right, top, bottom } = tonePad();
  const width = w - left - right, height = h - top - bottom;
  return {
    left, right: w - right, top, bottom: h - bottom,
    x: (hz) => left + toneX(hz) * width,
    y: (db) => top + ((TONE_RANGE - clampTo(db, -TONE_RANGE, TONE_RANGE)) / (2 * TONE_RANGE)) * height,
    hz: (x) => 20 * 1000 ** ((x - left) / width),
    db: (y) => TONE_RANGE - ((y - top) / height) * 2 * TONE_RANGE,
  };
}

// Live sound of your cleaned mic (the same 40 bands as the spectrum at the top), drawn as a
// soft moving wave behind the curve. It rises at once and falls back gently.
function toneRta(bands) {
  if (!tone.canvas || !bands) return;
  tone.rta = bands;
  tone.lastStart = performance.now();
  queueTone();
}

// The app colour with some transparency, for the canvas (accent colours are #rrggbb)
function withAlpha(color, a) {
  const m = /^#([0-9a-f]{6})$/i.exec(color);
  if (!m) return color;
  const n = parseInt(m[1], 16);
  return `rgba(${n >> 16}, ${(n >> 8) & 255}, ${n & 255}, ${a})`;
}

function smoothPath(g, pts) {
  g.moveTo(pts[0][0], pts[0][1]);
  for (let i = 0; i < pts.length - 1; i++) {
    const p0 = pts[Math.max(0, i - 1)], p1 = pts[i], p2 = pts[i + 1], p3 = pts[Math.min(pts.length - 1, i + 2)];
    g.bezierCurveTo(p1[0] + (p2[0] - p0[0]) / 6, p1[1] + (p2[1] - p0[1]) / 6,
      p2[0] - (p3[0] - p1[0]) / 6, p2[1] - (p3[1] - p1[1]) / 6, p2[0], p2[1]);
  }
}

// Every redraw of the graph goes through here, never through drawTone itself: while the mic
// is live each draw asks for the next, so a draw started on the side becomes a second loop
// that never ends. Each setting change used to add one, until the whole window lagged.
function queueTone() {
  if (!tone.frame) tone.frame = requestAnimationFrame(drawTone);
}

function drawTone() {
  tone.frame = 0;
  const canvas = tone.canvas;
  if (!canvas || !canvas.isConnected) return;
  const ratio = window.devicePixelRatio || 1;
  const w = canvas.clientWidth, h = canvas.clientHeight;
  if (!w || !h) return;
  if (canvas.width !== Math.round(w * ratio) || canvas.height !== Math.round(h * ratio)) {
    canvas.width = Math.round(w * ratio);
    canvas.height = Math.round(h * ratio);
  }
  const css = getComputedStyle(document.body);
  if (!tone.color) {
    tone.color = css.getPropertyValue('--accent').trim();
    tone.grid = css.getPropertyValue('--line').trim();
    tone.gridStrong = css.getPropertyValue('--line-strong').trim();
    tone.muted = css.getPropertyValue('--muted').trim();
    tone.field = css.getPropertyValue('--field').trim();
  }
  const g = canvas.getContext('2d');
  g.setTransform(ratio, 0, 0, ratio, 0, 0);
  g.clearRect(0, 0, w, h);
  const geo = toneGeometry(w, h);

  // the named ranges on top (all of them or none)
  g.font = '500 11px Inter, Rubik, sans-serif';
  g.textAlign = 'center';
  g.textBaseline = 'middle';
  const ranges = EQ_RANGES.map(([name, lo, hi]) => [tr(name), geo.x(lo), geo.x(hi)]);
  if (!state.compact && ranges.every(([name, x0, x1]) => g.measureText(name).width < x1 - x0 - 8)) {
    for (const [name, x0, x1] of ranges) {
      g.fillStyle = tone.field;
      g.fillRect(x0 + 0.5, 10, x1 - x0 - 1, 22);
      g.fillStyle = tone.muted;
      g.fillText(name, (x0 + x1) / 2, 21.5);
    }
  }

  // grid with its scales: dB on the left, Hz along the bottom
  g.font = '10.5px Inter, Rubik, sans-serif';
  g.lineWidth = 1;
  g.fillStyle = tone.muted;
  g.textAlign = 'right';
  for (const db of [12, 6, 0, -6, -12]) {
    const y = Math.round(geo.y(db)) + 0.5;
    g.strokeStyle = db === 0 ? tone.gridStrong : tone.grid;
    g.beginPath(); g.moveTo(geo.left, y); g.lineTo(geo.right, y); g.stroke();
    g.fillText(db > 0 ? `+${db}` : db < 0 ? `\u2212${-db}` : '0', geo.left - 10, y);
  }
  g.textAlign = 'center';
  g.strokeStyle = tone.grid;
  for (const [hz, text] of [[20, '20'], [50, '50'], [100, '100'], [200, '200'], [500, '500'], [1000, '1k'], [2000, '2k'], [5000, '5k'], [10000, '10k'], [20000, '20k']]) {
    const x = Math.round(geo.x(hz)) + 0.5;
    g.beginPath(); g.moveTo(x, geo.top); g.lineTo(x, geo.bottom); g.stroke();
    g.fillText(text, x, geo.bottom + 15);
  }
  g.textBaseline = 'alphabetic';
  g.save();
  g.beginPath(); g.rect(geo.left, geo.top - 3, geo.right - geo.left, geo.bottom - geo.top + 6); g.clip();

  // the live wave
  const live = state.running && tone.rta && performance.now() - tone.lastStart < 600;
  const n = 40;
  if (!tone.rtaShown) tone.rtaShown = new Array(n).fill(-90);
  let moving = false;
  for (let i = 0; i < n; i++) {
    // a light blur across neighbouring bands, so the wave flows instead of spiking
    const target = live ? 0.25 * tone.rta[Math.max(0, i - 1)] + 0.5 * tone.rta[i] + 0.25 * tone.rta[Math.min(n - 1, i + 1)] : -90;
    const cur = tone.rtaShown[i];
    tone.rtaShown[i] = target > cur ? cur + (target - cur) * 0.55 : cur + (target - cur) * 0.12;
    if (Math.abs(tone.rtaShown[i] - target) > 0.3) moving = true;
  }
  const loudest = Math.max(...tone.rtaShown);
  if (loudest > -88) {
    const floor = geo.bottom, height = (geo.bottom - geo.top) * 0.85;
    const pts = tone.rtaShown.map((db, i) => [geo.x(60 * (16000 / 60) ** ((i + 0.5) / n)),
      floor - Math.max(0, Math.min(1, (db + 84) / 66)) * height]);
    const grad = g.createLinearGradient(0, geo.top, 0, floor);
    grad.addColorStop(0, withAlpha(tone.color, 0.3));
    grad.addColorStop(1, withAlpha(tone.color, 0));
    g.beginPath();
    smoothPath(g, pts);
    g.lineTo(pts[n - 1][0], floor); g.lineTo(pts[0][0], floor); g.closePath();
    g.fillStyle = grad;
    g.globalAlpha = 0.55;
    g.fill();
    g.globalAlpha = 0.5;
    g.beginPath(); smoothPath(g, pts);
    g.strokeStyle = tone.color; g.lineWidth = 1; g.stroke();
    g.globalAlpha = 1;
  }

  // the tone curve: what the two effects do together
  const t = toneNow(state.params);
  const flat = !t.eq && !t.col;
  const curve = t.curve.map((db, i) => [geo.x(TONE_GRID[i]), geo.y(db)]);
  const floor = geo.bottom;
  const fill = g.createLinearGradient(0, geo.top, 0, floor);
  fill.addColorStop(0, withAlpha(tone.color, 0.34));
  fill.addColorStop(1, withAlpha(tone.color, 0));
  if (!flat) {
    g.beginPath(); smoothPath(g, curve);
    g.lineTo(curve[curve.length - 1][0], floor); g.lineTo(curve[0][0], floor); g.closePath();
    g.fillStyle = fill; g.fill();
  }
  g.save();
  g.beginPath(); smoothPath(g, curve);
  g.strokeStyle = flat ? tone.muted : tone.color;
  g.lineWidth = 2.5; g.lineJoin = 'round'; g.lineCap = 'round';
  g.stroke();
  g.restore();

  // what the picked point does on its own
  const pick = EQ_POINTS[tone.pick];
  if (t.eq && state.params[pick.param]) {
    const own = eqFilter(state.params, pick);
    g.beginPath(); smoothPath(g, TONE_GRID.map((hz) => [geo.x(hz), geo.y(biquadDb(...own, hz))]));
    g.strokeStyle = pick.color; g.lineWidth = 1.5; g.stroke();
  }
  g.restore();

  if (!state.running) {
    g.fillStyle = tone.muted;
    g.font = '11px Inter, sans-serif';
    g.textAlign = 'right';
    g.fillText(tr('Press Enable Clarus to see your voice live'), geo.right - 8, geo.bottom - 8);
  }

  if (moving || live) queueTone();
}

// ---- live pad: the dot glows with your level, and a soft ring shows your voice's tone ----
// Tone comes from the cleaned spectrum (40 bands, 60 Hz to 16 kHz): x compares the top
// (2 to 8 kHz) with the body (100 to 500 Hz), y compares presence (2 to 5 kHz) with the
// middle (0.5 to 2 kHz). The centre is a typical voice; corners are about 5 dB away.
const BAND_HZ = Array.from({ length: 40 }, (_, i) => 60 * (16000 / 60) ** ((i + 0.5) / 40));
const live = { x: 0, y: 0, shown: 0, level: 0 };

function bandEnergy(bands, lo, hi) {
  let sum = 1e-12;
  bands.forEach((db, i) => { if (BAND_HZ[i] >= lo && BAND_HZ[i] < hi) sum += 10 ** (db / 10); });
  return sum;
}

function updateLivePad(msg) {
  const pad = document.querySelector('.pad');
  if (!pad) return;
  const on = state.running && state.params['color.enabled'];
  const level = on ? Math.max(0, Math.min(1, (msg.out + 50) / 44)) : 0;
  live.level += (level - live.level) * (level > live.level ? 0.6 : 0.2);
  pad.style.setProperty('--live', live.level.toFixed(3));

  const talking = on && msg.specOut && msg.out > -45 && (typeof msg.voice !== 'number' || msg.voice < 0 || msg.voice > 0.5);
  if (talking) {
    const b = msg.specOut;
    const tilt = 10 * Math.log10(bandEnergy(b, 2000, 8000) / bandEnergy(b, 100, 500));
    const pres = 10 * Math.log10(bandEnergy(b, 2000, 5000) / bandEnergy(b, 500, 2000));
    const tx = Math.max(-1, Math.min(1, (tilt + 14) / 5));
    const ty = Math.max(-1, Math.min(1, (pres + 20) / 5));
    live.x += (tx - live.x) * 0.15;
    live.y += (ty - live.y) * 0.15;
  }
  live.shown += ((talking ? 1 : 0) - live.shown) * (talking ? 0.3 : 0.05);
  pad.style.setProperty('--voice-x', ((live.x + 1) / 2).toFixed(3));
  pad.style.setProperty('--voice-y', (1 - (live.y + 1) / 2).toFixed(3));
  pad.style.setProperty('--voice-shown', live.shown.toFixed(3));
}

// ---- voice effects page: the panels and the effects in them (CARDS) ----
function effectIsOn(card) {
  if (card.enable) return !!state.params[card.enable.param];
  if (card.isOff) return !card.isOff(state.params);
  return true;
}

function buildEffectBody(card, cardIndex) {
  const rows = document.createElement('div');
  rows.className = 'rows';
  let bank = null;   // vertical faders (Voice color)

  card.rows.forEach((row, rowIndex) => {
    const id = `c${cardIndex}r${rowIndex}`;
    const line = document.createElement('div');
    line.className = 'row';
    const label = document.createElement('label');
    label.textContent = row.label;
    label.htmlFor = id;
    if (!row.bare) line.append(label);

    if (row.choices) {
      const group = document.createElement('div');
      if (row.bare) group.setAttribute('aria-label', row.label);
      group.className = 'choice';
      group.id = id;
      const buttons = row.choices.map(([value, caption]) => {
        const b = document.createElement('button');
        b.textContent = caption;
        if (caption === 'Light') b.dataset.tr = `${caption}|compressor`;   // Light: not the theme
        if (row.badges && row.badges[value]) b.append(aiBadge(row.badges[value]));
        b.addEventListener('click', () => setParam(row.param, value));
        group.append(b);
        return [value, b];
      });
      line.classList.add('choice-row');
      if (row.grid) group.classList.add('presets');
      line.append(group);
      refreshers.push(() => buttons.forEach(([value, b]) => b.classList.toggle('selected', state.params[row.param] === value)));
    } else if (card.vertical) {
      // Mixing-desk fader: tall slider, its value, then the name (and frequency) under it.
      // Arrow keys and double-click work as on any slider; the fill grows from 0 so a cut
      // and a boost look different at a glance.
      if (!bank) {
        bank = document.createElement('div');
        bank.className = 'fader-bank';
        bank.style.setProperty('--faders', card.rows.filter((r) => !r.choices).length);
        rows.append(bank);
      }
      line.className = 'vrow';
      const slider = document.createElement('input');
      slider.type = 'range';
      slider.className = 'vfader';
      slider.id = id;
      slider.min = row.min;
      slider.max = row.max;
      slider.step = row.step;
      slider.setAttribute('aria-label', row.label);
      const out = document.createElement('output');
      slider.addEventListener('input', () => {
        setParam(row.param, Number(slider.value));
        if (card.enable && !state.params[card.enable.param]) setParam(card.enable.param, true);
      });
      slider.addEventListener('dblclick', () => setParam(row.param, row.value));   // double-click = back to default
      line.textContent = '';
      const name = document.createElement('label');
      name.htmlFor = id;
      name.className = 'vrow-name';
      name.textContent = row.label;
      line.append(slider, out, name);
      if (row.sub) {
        const hz = document.createElement('small');
        hz.className = 'vrow-hz';
        hz.textContent = row.sub;
        line.append(hz);
      }
      refreshers.push(() => {
        const v = state.params[row.param];
        slider.value = v;
        const at = (x) => Math.max(0, Math.min(100, ((x - row.min) / (row.max - row.min)) * 100));
        const zero = at(Math.max(row.min, Math.min(row.max, 0)));
        slider.style.setProperty('--lo', `${Math.min(zero, at(v))}%`);
        slider.style.setProperty('--hi', `${Math.max(zero, at(v))}%`);
        slider.style.setProperty('--zero', `${zero}%`);
        out.textContent = formatValue(row, v);
        line.classList.toggle('moved', v !== row.value);
        slider.title = `${row.label}: ${formatValue(row, v)}. Double-click to put it back.`;
      });
    } else {
      const slider = document.createElement('input');
      slider.type = 'range';
      slider.id = id;
      slider.min = row.min;
      slider.max = row.max;
      slider.step = row.step;
      const out = document.createElement('output');
      slider.addEventListener('input', () => {
        setParam(row.param, Number(slider.value));
      });
      slider.addEventListener('dblclick', () => setParam(row.param, row.value));   // double-click = back to default
      line.append(slider, out);
      refreshers.push(() => {
        slider.value = state.params[row.param];
        const pct = ((state.params[row.param] - row.min) / (row.max - row.min)) * 100;
        slider.style.setProperty('--fill', `${Math.max(0, Math.min(100, pct))}%`);
        out.textContent = formatValue(row, state.params[row.param]);
      });
    }

    if (!line.classList.contains('vrow')) rows.append(line);
    else bank.append(line);
  });

  if (card.qualityNote) rows.append(buildQualityNote());
  if (card.pad) rows.prepend(buildPad(card));   // the pad first, its extra sliders under it
  if (card.presets) rows.prepend(buildPresets(card));

  if (card.meter) {
    // Shows how much the compressor or the gate is turning the level down right now.
    const line = document.createElement('div');
    line.className = 'row';
    const name = document.createElement('span');
    name.className = 'row-name';
    name.textContent = 'Reduction';
    const led = document.createElement('div');
    led.className = 'led small';
    led.id = `meter-${card.meter}`;
    const lit = document.createElement('div');
    lit.className = 'lit';
    led.append(lit);
    const out = document.createElement('output');
    out.id = `meter-${card.meter}-value`;
    out.textContent = '–';
    line.append(name, led, out);
    rows.append(line);
  }
  return rows;
}

// The on/off switch of an effect
function buildEffectSwitch(card) {
  const sw = document.createElement('label');
  sw.className = 'switch';
  sw.title = `Turn ${card.title} on or off`;
  const input = document.createElement('input');
  input.type = 'checkbox';
  input.setAttribute('aria-label', `${card.title} on/off`);
  input.addEventListener('change', () => setParam(card.enable.param, input.checked));
  sw.append(input, document.createElement('i'));
  refreshers.push(() => { input.checked = !!state.params[card.enable.param]; });
  return sw;
}

// The Equalizer's panel: its name and switch, its graph always open
function buildPanel(id, card) {
  const box = document.createElement('section');
  box.className = 'group';
  box.id = id;
  box.setAttribute('aria-labelledby', `${id}-title`);
  const head = document.createElement('header');
  head.className = 'group-head';
  const words = document.createElement('div');
  words.className = 'group-words';
  const title = document.createElement('h2');
  title.className = 'group-title';
  title.id = `${id}-title`;
  title.textContent = card.title;
  const text = document.createElement('p');
  text.className = 'group-text';
  text.textContent = card.hint;
  words.append(title, text);
  head.append(words);
  if (card.icon === 'eq') {
    // its presets sit under its name, as part of the graph: not to be taken for the voice profile
    const presets = document.createElement('div');
    presets.className = 'eq-preset';
    presets.append(...buildEqPresets());
    text.replaceWith(presets);
    const reset = document.createElement('button');
    reset.className = 'tone-reset';
    reset.textContent = 'Reset';
    reset.title = 'Equalizer back to Flat and Voice color back to Natural, both off';
    reset.addEventListener('click', resetTone);
    head.append(reset);
    refreshers.push(() => { reset.disabled = !state.params['eq.enabled'] && !state.params['color.enabled']; });
  }
  head.append(buildEffectSwitch(card));
  box.append(head);
  refreshers.push(() => box.classList.toggle('lead-off', !effectIsOn(card)));
  return box;
}

// A card: the effect's name, a short hint and its switch, then its controls. They are always in
// view, except in the compact window and for Voice color (`fold`): there a click on the name
// opens them.
function buildEffectCard(card, fold = false) {
  const el = document.createElement('section');
  el.className = fold ? 'card fold' : 'card tile';
  el.dataset.effect = card.icon;

  const cardHead = document.createElement('div');
  cardHead.className = 'card-head';
  const name = document.createElement('div');
  name.className = 'card-name';
  const h3 = document.createElement('h3');
  h3.textContent = card.title;
  const hint = document.createElement('span');
  hint.className = 'card-hint';
  hint.textContent = card.hint;
  name.append(h3, hint);
  const summary = document.createElement('span');
  summary.className = 'card-summary';
  cardHead.append(name, summary, uicon('angle-small-down', 'chevron'));
  if (card.enable) cardHead.append(buildEffectSwitch(card));

  const folds = () => fold || state.compact;
  const toggle = () => {
    openCard(el, !el.classList.contains('open'));
    if (el.classList.contains('open')) el.scrollIntoView({ block: 'nearest' });
  };
  cardHead.addEventListener('click', (event) => { if (folds() && !event.target.closest('.switch')) toggle(); });
  cardHead.addEventListener('keydown', (event) => {
    if (folds() && (event.key === 'Enter' || event.key === ' ') && event.target === cardHead) {
      event.preventDefault();
      toggle();
    }
  });
  refreshers.push(() => {
    const on = effectIsOn(card);
    el.classList.toggle('off', !on);
    summary.textContent = on && card.summary ? card.summary(state.params) : '';
    if (folds()) {
      cardHead.setAttribute('role', 'button');
      cardHead.tabIndex = 0;
      cardHead.setAttribute('aria-expanded', String(el.classList.contains('open')));
    } else {
      for (const a of ['role', 'tabindex', 'aria-expanded']) cardHead.removeAttribute(a);
    }
  });

  const more = document.createElement('div');
  more.className = 'card-more';
  if (card.aiVoices) more.append(buildAiVoices());   // aivoice.js
  else more.append(buildEffectBody(card, CARDS.indexOf(card)));
  if (card.roomCheck) more.append(buildRoomCheck());   // stays bright while the card is off: it turns it on
  el.append(cardHead, more);
  return el;
}

// ---- the cards under the Equalizer, in the order the sound goes through them ----
function buildTiles() {
  const box = document.createElement('div');
  box.className = 'fx-cards';
  for (const icon of ['level', 'denoise', 'dereverb', 'highpass', 'gate', 'changer', 'comp', 'deess', 'limiter']) {
    box.append(buildEffectCard(cardOf(icon)));
  }
  return box;
}

function buildCards() {
  const host = $('cards');
  host.textContent = '';
  refreshers.length = 0;

  const toneBox = buildPanel('group-tone', cardOf('eq'));
  toneBox.append(buildTonePanel(), buildEffectCard(cardOf('color'), true));
  host.append(buildProfileBar(), toneBox, buildTiles());   // the bar: profiles.js

  refreshers.forEach((fn) => fn());
}

// Opens or closes one effect's settings. Opening one closes the others in its group,
// so only one set of sliders shows at a time.
function openCard(el, open) {
  if (open) {
    for (const other of el.parentElement ? el.parentElement.querySelectorAll(':scope > .card.open') : []) {
      if (other !== el) openCard(other, false);
    }
  }
  el.classList.toggle('open', open);
  const head = el.querySelector('.card-head[role="button"]');
  if (head) head.setAttribute('aria-expanded', String(open));
}


// ---- devices --------------------------------------------------------------------
// The virtual mic is VB-Audio's VB-CABLE driver (donationware, www.vb-cable.com).
// Windows calls its two sides "CABLE Input" (where Clarus sends the voice) and "CABLE
// Output" (the mic games pick). Inside Clarus it's shown as "Clarus Mic"; Windows'
// own names are left as they are. Older Clarus versions renamed them "Clarus Send"
// and "Clarus Mic" in Windows; Settings > Virtual mic can put the names back.
// Windows adds the driver name in brackets, which is how both are recognised here.
// Newer VB-Cable also has a 16-channel input with the same driver, so Windows can
// list two "Clarus Send" devices and the second gets "(2)" after its name.
const NO_LINUX_MIC = 'There is no virtual mic. Clarus needs PipeWire or PulseAudio to make one. Start it, then press the refresh button.';
const CABLE_DRIVER = /\(VB-Audio Virtual Cable\)\s*(\(\d+\))?\s*$/i;
// On Linux Clarus makes both sides itself (engine/Source/PulseAudio.h), under these names.
const isCable = (name) => (LINUX ? name === 'Clarus Send' : CABLE_DRIVER.test(name) || /cable input/i.test(name));
const isCableMic = (name) => (LINUX ? name === 'Clarus Mic' : CABLE_DRIVER.test(name) || /cable output/i.test(name));
const shortName = (name) => name.replace(CABLE_DRIVER, '').trim();
// The Clarus virtual mic among the outputs: VB-Cable itself before look-alikes
// such as "CABLE-A Input (VB-Audio Cable A)"
const findCable = (names) => names.find((n) => CABLE_DRIVER.test(n)) || names.find(isCable);
// "Clarus Mic (CABLE Output)": Clarus's name, then the one Windows, games and
// Discord show, so it's easy to find there
const clarusMicLabel = () => {
  const win = virtualMicName();
  return /^clarus mic$/i.test(win) ? 'Clarus Mic' : `Clarus Mic (${win})`;
};

/** The name games and Discord show for the virtual mic right now. */
function virtualMicName() {
  const mic = state.devices.inputs.find(isCableMic);
  return mic ? shortName(mic) : (LINUX ? 'Clarus Mic' : 'CABLE Output');
}
const cableRenamed = () => /^clarus/i.test(virtualMicName());

// Inputs that are not a real microphone: they carry whatever another program
// feeds them, and stay silent when that program is closed.
const isVirtualInput = (name) => isCableMic(name) || /voicemeeter|cable output|vb-audio|virtual|stereo mix|steam streaming|sonar/i.test(name);

// Real microphones first, virtual devices in their own group underneath. The Clarus mic
// is left out: it carries what Clarus sends, so it is never the mic you speak into.
function fillInputs(select, names, current) {
  select.textContent = '';
  if (!names.length) select.append(new Option('No microphone found', ''));
  const virtual = names.filter((n) => isVirtualInput(n) && (!isCableMic(n) || n === current));
  for (const name of names.filter((n) => !isVirtualInput(n))) select.append(new Option(name, name));
  if (virtual.length) {
    const group = document.createElement('optgroup');
    group.label = 'Virtual devices (not real microphones)';
    for (const name of virtual) group.append(new Option(isCableMic(name) ? clarusMicLabel() : name, name));
    select.append(group);
  }
  // The phone, through the Clarus Mic app
  const phone = new Option('Phone (Clarus Mic app)', PHONE_INPUT);
  const real = select.querySelector('optgroup');
  if (real) select.insertBefore(phone, real); else select.append(phone);
  select.value = names.includes(current) || current === PHONE_INPUT ? current : '';
}

function showDevices() {
  const { inputs, outputs } = state.devices;
  // Only once Windows has listed the devices: before that the lists are empty, and
  // checking against them would throw away the saved mic and output.
  if (state.gotDevices) {
    if (!inputs.includes(state.input) && state.input !== PHONE_INPUT) state.input = inputs.find((n) => !isVirtualInput(n)) || inputs[0] || '';
    const before = state.output;
    // Older versions could send your voice straight to the headset. It is the headset
    // now, with Hear myself on, so you still hear the same thing.
    if (outputs.includes(state.output) && !isCable(state.output) && !isVirtualInput(state.output)) {
      const headset = state.output;
      state.output = '';
      if (!currentMonitorOutputs().length) {
        state.monitorDevices[headset] = { enabled: true, gain: 0 };
        state.params['ui.monitor'] = true;
        pickMonitorDevice(headset);
      }
    }
    // Your voice always goes to the virtual mic, also when it was renamed or installed
    // while Clarus is open. Another virtual device saved by an older version stays.
    if (!outputs.includes(state.output)) state.output = findCable(outputs) || '';
    if (state.output !== before) {
      save();
      if (state.running && state.output) { state.reopen = true; api.send({ cmd: 'close' }); }
    }
  }
  fillInputs($('input'), inputs, state.input);
  $('power').disabled = !state.input;
  showPath();
  showMonitor();
}

// ---- signal status ----------------------------------------------------------------
// Two lines under the pickers: which mic is selected and whether sound is really
// arriving from it, then where the cleaned voice goes.
const signal = { silentTicks: 0, voiceTicks: 0, heardAt: 0, everHeard: false, gotSound: false, shown: '' };

function resetSignal() {
  signal.silentTicks = signal.voiceTicks = signal.heardAt = 0;
  signal.everHeard = signal.gotSound = false;
}

// Called 25 times a second with the mic level and the voice detector's result
function trackSignal(levelDb, voice) {
  if (levelDb <= -85) signal.silentTicks += 1;
  else { signal.silentTicks = 0; signal.gotSound = true; }

  // With the voice detector: speech, not just noise. Without it: a clearly loud level.
  const speaking = typeof voice === 'number' && voice >= 0 ? (voice >= 0.6 && levelDb > -55) : levelDb > -30;
  signal.voiceTicks = speaking ? signal.voiceTicks + 1 : 0;
  if (signal.voiceTicks >= 3) { signal.heardAt = Date.now(); signal.everHeard = true; }

  const key = [signal.silentTicks >= 50, signal.gotSound, signal.everHeard, Date.now() - signal.heardAt < 1500].join();
  if (key !== signal.shown) { signal.shown = key; showPath(); }
}

function micStatus() {
  if (state.input === PHONE_INPUT) return phoneMicStatus();
  const name = state.input;
  if (!state.gotDevices) return ['idle', 'Looking for microphones'];
  if (!name) return ['bad', 'No microphone found. Plug one in, then press the refresh button.'];
  const virtualNote = isVirtualInput(name) ? ' This is a virtual device, not a real microphone.' : '';

  if (!state.running) return [virtualNote ? 'warn' : 'idle', `${name} is selected. Press Enable Clarus to test it.${virtualNote}`];
  if (state.muted) return ['warn', `Muted. Nobody hears ${name}.`];
  if (signal.silentTicks >= 50) {
    return ['bad', virtualNote
      ? `No sound from ${name}. It is a virtual device and nothing is feeding it. Pick your real microphone.`
      : `No sound from ${name}. Check that it is plugged in and not muted in Windows or on the mic itself.`];
  }
  if (Date.now() - signal.heardAt < 1500) return ['good voice', `Hearing you on ${name}`];
  if (signal.everHeard) return ['good', `${name} is working`];
  if (!signal.gotSound) return ['idle', `Opening ${name}`];
  return ['warn', `${name} is on, but no voice yet. Say something to check it.${virtualNote}`];
}

function outputStatus() {
  const cable = findCable(state.devices.outputs);
  if (!state.gotDevices) return { tone: 'idle', text: '' };

  let action = null;
  if (!cable) action = LINUX ? null : { label: 'Get VB-CABLE', run: () => api.openCablePage() };
  else if (state.output !== cable) action = { label: 'Use virtual mic', run: () => chooseDevice('output', cable) };

  if (state.output && state.output === cable) {
    return {
      tone: state.running ? 'good' : 'idle',
      text: `${state.running ? 'Sending' : 'Will send'} your voice to the virtual mic. In your game or Discord, choose "${virtualMicName()}" as the microphone.`,
    };
  }
  if (!state.output) {
    return {
      tone: 'warn',
      text: LINUX ? NO_LINUX_MIC : 'VB-CABLE isn\'t installed, so there is no virtual mic yet. Get it from VB-Audio, install it, then restart Windows.',
      action,
    };
  }
  return {
    tone: 'warn',
    text: `Playing through ${state.output}. Games and Discord only get your voice through the virtual mic.`,
    action,
  };
}

// ---- the Windows default mic -----------------------------------------------------------
// While Clarus is on, the virtual mic is the Windows default mic, so apps set to Default
// use it without any setup. With Clarus off it would be silent, so your own mic goes back
// (the engine also does that when Clarus closes, see DefaultMic.h).
const defaultMic = { asked: null, active: false, timer: null };

function syncDefaultMic() {
  clearTimeout(defaultMic.timer);
  const wanted = () => state.micForAll && state.running && isCable(state.output);
  const send = () => {
    const on = wanted();
    if (on === defaultMic.asked) return;
    defaultMic.asked = on;
    api.send({ cmd: 'mic.default', on });
  };
  // Changing a device stops and starts the mic: wait a moment before putting the old one back
  if (wanted()) send(); else defaultMic.timer = setTimeout(send, 1500);
}

// ---- virtual mic name -----------------------------------------------------------------
// Windows asks for permission, so the audio pauses, the engine renames the devices,
// and the audio starts again under the new names.
let renaming = false;
let renameNote = '';
let resumeAfterRename = false;
let autoRenameTried = false;   // at most one automatic attempt per run

// Clarus names the virtual mic by itself the first time it sees the original
// names, before the mic starts. If the permission prompt is turned down, or the
// user chose "Original" in Settings, it does not ask again.
function maybeAutoRename() {
  // Windows' own device names are no longer changed (Clarus shows "Clarus Mic" itself)
  return false;
  // eslint-disable-next-line no-unreachable
  const installed = state.devices.outputs.some(isCable) && state.devices.inputs.some(isCableMic);
  if (!installed || cableRenamed() || renaming || autoRenameTried) return false;
  if (state.cableNames === 'original' || state.renameDeclined) return false;
  autoRenameTried = true;
  renameVirtualMic(false, true);
  return true;
}

async function renameVirtualMic(restore, automatic = false) {
  if (renaming) return;
  renaming = true;
  renameNote = 'Waiting for the Windows permission prompt...';
  showRenameSetting();
  showPath();

  if (state.running) {
    resumeAfterRename = true;
    api.send({ cmd: 'close' });
  }

  const code = await api.renameCable(restore);
  renaming = false;
  if (automatic && code !== 0 && code !== 2) {
    state.renameDeclined = true;   // turned down: leave it to the Settings switch from now on
    save();
  }
  renameNote = {
    0: restore ? 'Windows names are back: CABLE Input and CABLE Output.' : 'Done. Games and Discord now show "Clarus Mic". Some add "(VB-Audio Virtual Cable)" after it.',
    1: 'Cancelled. Nothing was changed.',
    2: 'The virtual mic is not installed.',
    3: 'Windows did not allow the change.',
  }[code] || 'Something went wrong. Nothing was changed.';

  setTimeout(() => api.send({ cmd: 'listDevices' }), 600);   // pick up the new names (and resume)
  showRenameSetting();
  showPath();
}

let cableBundled = false;
let cableInstalling = false;
api.cableBundled().then((b) => { cableBundled = !!b; showRenameSetting(); }).catch(() => {});

function showRenameSetting() {
  const box = $('rename-setting');
  if (!box) return;
  const installed = state.devices.outputs.some(isCable);
  const renamedInWindows = !LINUX && installed && (cableRenamed() || /^(micfog|micforge)/i.test(virtualMicName()));
  let text;
  if (cableInstalling) text = 'Installing VB-CABLE. Windows asks for permission...';
  else if (renameNote) text = renameNote;
  else if (!installed && LINUX) text = NO_LINUX_MIC;
  else if (!installed) text = cableBundled
    ? 'VB-CABLE isn\'t installed, so there is no virtual mic yet. Install it here (Windows asks for permission), then restart Windows.'
    : 'VB-CABLE isn\'t installed, so there is no virtual mic yet. Get it from VB-Audio, install it, then restart Windows.';
  else if (renamedInWindows) text = `Windows shows it as "${virtualMicName()}", a name an older Clarus gave it. Restore the names to go back to CABLE Output.`;
  else text = `In Windows, games and Discord it's called "${virtualMicName()}", so pick that as your microphone there.`;
  $('rename-text').textContent = text;
  $('rename-title').textContent = installed ? clarusMicLabel() : 'Clarus Mic';
  $('cable-install').hidden = installed || !cableBundled;
  $('cable-get').hidden = installed || LINUX;
  $('cable-credit').hidden = LINUX;
  $('rename-off').hidden = !renamedInWindows;
  $('cable-install').disabled = $('rename-off').disabled = renaming || cableInstalling;
}

$('cable-install').addEventListener('click', async () => {
  if (cableInstalling) return;
  cableInstalling = true;
  renameNote = '';
  showRenameSetting();
  const code = await api.installCable();
  cableInstalling = false;
  renameNote = {
    0: 'VB-CABLE setup finished. Restart Windows if the virtual mic doesn\'t show up yet.',
    1: 'Cancelled. Nothing was installed.',
  }[code] || 'This copy of Clarus doesn\'t include VB-CABLE. Get it from VB-Audio instead.';
  setTimeout(() => api.send({ cmd: 'listDevices' }), 1500);
  showRenameSetting();
});
$('cable-get').addEventListener('click', () => api.openCablePage());

// The mic's status sits on its picker as a coloured dot, with the full sentence as its tooltip.
// The status box under the pickers only opens when something needs the user: a warning,
// a problem, or a button such as Get VB-Cable.
const MIC_TITLE = 'Microphone';
const HEADSET_TITLE = 'Where you hear your mic';

function showPath() {
  const [micTone, micText] = micStatus();
  $('path-mic').className = `path-row ${micTone}`;
  $('path-mic').querySelector('.path-text').textContent = micText;
  $('src-in').className = `device source ${micTone}`;
  $('src-in').title = micText || MIC_TITLE;

  const out = outputStatus();
  $('path-out').className = `path-row ${out.tone}`;
  $('path-out').querySelector('.path-text').textContent = out.text;
  // Always in sight in the sidebar: the mic to pick in Discord or a game
  $('use-mic').hidden = !isCable(state.output);
  $('use-mic-text').textContent = defaultMic.active
    ? 'Apps use this mic by themselves. If one does not, pick it there:'
    : 'In Discord or your game, pick this mic:';
  $('use-mic-name').textContent = virtualMicName();
  const button = $('cable-action');
  button.hidden = !out.action;
  button.textContent = out.action ? out.action.label : '';
  button.onclick = out.action ? out.action.run : null;

  const needs = (tone) => tone === 'warn' || tone === 'bad';
  const showMic = needs(micTone);
  const showOut = needs(out.tone) || !!out.action;
  $('path-mic').hidden = !showMic;
  $('path-out').hidden = !showOut;
  $('path').hidden = !showMic && !showOut;
}

// Picks a device. While live, the engine is closed and opened again on the new one.
function chooseDevice(kind, name) {
  state[kind] = name;
  save();
  if (state.running) {
    state.reopen = true;
    api.send({ cmd: 'close' });
  }
  showDevices();
}

function openDevices() {
  showError('');
  resetSignal();
  sendAllParams();
  if (state.input === PHONE_INPUT) {
    setPhoneEnabled(true);
    api.send({ cmd: 'open', source: 'phone', input: '', output: state.output });
    return;
  }
  api.send({ cmd: 'open', input: state.input, output: state.output });
}

// ---- status ---------------------------------------------------------------------
function showError(message) {
  const box = $('error');
  box.hidden = !message;
  box.textContent = message || '';
}

// The status bar: how long your voice takes through Clarus, and the rate the devices run at
function showStats(rate, latencyMs) {
  $('latency').textContent = typeof latencyMs === 'number' ? `${Math.round(latencyMs)} ms` : '–';
  $('rate').textContent = rate ? `${Math.round(rate / 100) / 10} kHz` : '–';
}

function setLabel(id, text) {
  $(id).querySelector('span').textContent = text;
}

function updateButtons() {
  $('stream-listen').disabled = !state.running;
  setLabel('power', state.running ? 'Disable Clarus' : 'Enable Clarus');
  $('power').classList.toggle('on', state.running);
  $('record').disabled = !state.running;
  setLabel('record', state.recording ? 'Stop recording' : 'Record');
  $('record').classList.toggle('active', state.recording);
  $('mute').disabled = !state.running;
  setLabel('mute', state.muted ? 'Unmute' : 'Mute');
  $('mute').classList.toggle('active', state.muted);
  tellTray();
  showPath();
  showHeadset();
  showMonitorNote();
  showMixer();
}

// Level meters run from -60 dB (empty) to 0 dB (full). The white marker holds
// the loudest recent peak for a moment, so short peaks are easy to read.
const METER_FLOOR = -60;
const peaks = {};

function meterPercent(db) {
  return Math.max(0, Math.min(100, ((db - METER_FLOOR) / -METER_FLOOR) * 100));
}

function setMeter(id, db) {
  const led = $(id);
  const now = performance.now();
  const held = peaks[id];
  if (!held || db >= held.db || now - held.at > 1200) peaks[id] = { db, at: now };

  led.style.setProperty('--level', `${meterPercent(db)}%`);
  led.style.setProperty('--peak', `${meterPercent(peaks[id].db)}%`);
  led.style.setProperty('--peak-on', peaks[id].db > METER_FLOOR ? '1' : '0');
  $(`${id}-value`).textContent = db <= METER_FLOOR ? '–' : db.toFixed(1);
}

function setReduction(name, db) {
  $(`meter-${name}`).style.setProperty('--level', `${Math.min(100, (db / (name === 'gate' ? 40 : 20)) * 100)}%`);
  $(`meter-${name}-value`).textContent = db > 0.05 ? `−${db.toFixed(1)} dB` : '–';
}

function clearMeters() {
  clearSpectrum();
  delete peaks['meter-in'];
  delete peaks['meter-out'];
  setMeter('meter-in', -100);
  setMeter('meter-out', -100);
  setReduction('gr', 0);
  setReduction('gate', 0);
  clearMixerMeters();
}

// ---- live spectrum ----------------------------------------------------------------------
// The engine sends two sets of band levels about 25 times a second: the raw
// mic and the cleaned result. The picture is redrawn every screen frame and
// eases toward the newest values, so it moves smoothly: bars jump up at once
// and fall back gently.
const SPEC_FLOOR = -84;
const SPEC_TOP = -12;
const spectrum = { rawTarget: [], cleanTarget: [], raw: [], clean: [], frame: 0, colors: null };

function spectrumColors() {
  const css = getComputedStyle(document.body);
  spectrum.colors = {
    raw: css.getPropertyValue('--scope-raw').trim(),
    clean: css.getPropertyValue('--accent').trim(),
  };
}

function setSpectrum(raw, clean) {
  spectrum.rawTarget = raw;
  spectrum.cleanTarget = clean;
  if (!spectrum.frame) spectrum.frame = requestAnimationFrame(drawSpectrum);
}

function ease(current, target) {
  return target.map((t, i) => {
    const c = current[i] === undefined ? SPEC_FLOOR : current[i];
    return t > c ? t : c + (t - c) * 0.18;
  });
}

function drawSpectrum() {
  spectrum.frame = 0;
  const canvas = $('spectrum');
  const ratio = window.devicePixelRatio || 1;
  const width = canvas.clientWidth;
  const height = canvas.clientHeight;
  if (canvas.width !== Math.round(width * ratio) || canvas.height !== Math.round(height * ratio)) {
    canvas.width = Math.round(width * ratio);
    canvas.height = Math.round(height * ratio);
  }
  if (!spectrum.colors) spectrumColors();

  spectrum.raw = ease(spectrum.raw, spectrum.rawTarget);
  spectrum.clean = ease(spectrum.clean, spectrum.cleanTarget);

  const g = canvas.getContext('2d');
  g.setTransform(ratio, 0, 0, ratio, 0, 0);
  g.clearRect(0, 0, width, height);

  // Rounded bars that grow both ways from the middle; in silence they rest as a row of dots.
  const n = spectrum.clean.length || 40;
  const slot = width / n;
  const bar = Math.max(2, Math.min(6, slot * 0.55));
  const usable = height - bar;
  const heightOf = (db) => bar + Math.max(0, Math.min(1, ((db ?? SPEC_FLOOR) - SPEC_FLOOR) / (SPEC_TOP - SPEC_FLOOR))) * usable;
  const draw = (levels, color) => {
    g.fillStyle = color;
    g.beginPath();
    for (let i = 0; i < n; i += 1) {
      const h = heightOf(levels[i]);
      g.roundRect(i * slot + (slot - bar) / 2, (height - h) / 2, bar, h, bar / 2);
    }
    g.fill();
  };
  draw(spectrum.raw, spectrum.colors.raw);
  if (state.running) draw(spectrum.clean, spectrum.colors.clean);

  const moving = spectrum.clean.some((v, i) => Math.abs(v - spectrum.cleanTarget[i]) > 0.3)
    || spectrum.raw.some((v, i) => Math.abs(v - spectrum.rawTarget[i]) > 0.3);
  if (moving) spectrum.frame = requestAnimationFrame(drawSpectrum);
}

function clearSpectrum() {
  setSpectrum(spectrum.rawTarget.map(() => SPEC_FLOOR), spectrum.cleanTarget.map(() => SPEC_FLOOR));
  if (!spectrum.frame) spectrum.frame = requestAnimationFrame(drawSpectrum);
}

window.addEventListener('resize', () => { if (!spectrum.frame) spectrum.frame = requestAnimationFrame(drawSpectrum); });

// ---- engine events ----------------------------------------------------------------
api.onEvent((msg) => {
  aiEngineEvent(msg);   // Live AI watches mute, recordings and notes too (ai.js)
  aiVoiceEngineEvent(msg);   // AI voices (aivoice.js)
  roomCheckEvent(msg);
  profilesEvent(msg);   // voice profiles, Smart setup and the preview (profiles.js)
  switch (msg.event) {
    case 'ready':
      state.engineDown = false;
      $('status').textContent = 'Ready';
      aiEngineReady();
      sendPhoneSettings();
      defaultMic.asked = null;   // a new engine: after a crash it still has your own mic to put back
      syncDefaultMic();
      api.send({ cmd: 'listDevices' });
      api.send({ cmd: 'listApps' });
      break;

    case 'devices':
      state.devices = { inputs: msg.inputs || [], outputs: msg.outputs || [], defaultOutput: msg.defaultOutput || '' };
      state.gotDevices = true;
      showDevices();
      showRenameSetting();
      showMixer();
      // the engine restarted (after a crash, or from Start): open the mic again
      if (state.reopenAfterRestart && !state.running) {
        state.reopenAfterRestart = false;
        if (state.input) openDevices();
      }
      if (resumeAfterRename) {
        resumeAfterRename = false;
        if (state.input) openDevices();
      }
      // Rename the virtual mic first; the mic starts on the next device list, under the new names
      if (maybeAutoRename()) break;
      // After opening, start the mic by itself if asked to. Right after sign-in a
      // USB mic can take a moment to appear, so keep looking for up to a minute.
      if (state.autoRun && !state.autoRunDone && !state.running) {
        if (state.input) {
          state.autoRunDone = true;
          $('power').click();
        } else if (Date.now() - openedAt > 60000) {
          state.autoRunDone = true;
        }
      }
      break;

    case 'test': {
      outputTests[msg.output] = { at: Date.now(), pending: false, problem: msg.problem };
      showMixer();
      setTimeout(showMixer, 8100);   // the note goes back to normal
      break;
    }

    case 'outputsReset': {
      $('reset-outputs').disabled = false;
      $('reset-text').classList.toggle('warn', !msg.ok);
      $('reset-text').textContent = msg.ok
        ? 'Done. Every program plays on the Windows output again, and every track is set to Same as Windows. A program that still sounds wrong may need to be closed and opened again.'
        : 'Windows would not reset the program outputs. Use Reset in Windows Settings > System > Sound > Volume mixer instead.';
      break;
    }

    case 'monitor':
      state.monitorState = msg;
      showHeadset();
      showMonitorNote();
      showMixer();
      break;

    case 'apps':
      state.runningApps = msg.apps || [];
      state.appsSupported = msg.supported !== false;
      state.canMove = msg.canMove !== false;
      showMixer();
      break;

    case 'highQuality':
      state.highQuality = msg;
      if (state.running && !state.phoneRunning && typeof msg.latencyMs === 'number' && state.sampleRate) {
        showStats(state.sampleRate, msg.latencyMs);
      }
      showQualityNote();
      break;

    case 'started':
      state.sampleRate = msg.sampleRate;
      state.phoneRunning = !!msg.phone;
      api.send({ cmd: 'listApps' });
      state.running = true;
      showError('');
      $('status').textContent = 'Live';
      $('status').classList.add('live');
      showStats(msg.sampleRate, msg.phone ? null : msg.latencyMs);   // the phone's own delay is on the Phone mic page
      updateButtons();
      syncDefaultMic();
      queueTone();
      break;

    case 'defaultMic':
      defaultMic.active = msg.on && msg.ok;
      showPath();
      break;

    case 'stopped':
      queueTone();
      state.running = false;
      setPreview('');
      state.recording = false;
      resetSignal();
      if (state.reopen) {
        state.reopen = false;
        if (state.input) openDevices();
      }
      $('status').textContent = 'Ready';
      $('status').classList.remove('live');
      showStats();
      clearMeters();
      state.phoneDelay = null;
      updateButtons();
      syncDefaultMic();
      break;

    case 'meters':
      if (typeof msg.phoneDelayMs === 'number') showPhoneDelay(msg.phoneDelayMs);
      setMeter('meter-in', msg.in);
      trackSignal(msg.in, msg.voice);
      updateLivePad(msg);
      setMeter('meter-out', headsetLevel(msg.out));
      setReduction('gr', msg.gr);
      setReduction('gate', msg.gate || 0);
      showMixerMeters(msg);
      if (msg.specOut) { setSpectrum(msg.specIn, msg.specOut); toneRta(msg.specOut); }
      break;

    case 'phone':
      state.phoneInfo = msg;
      if (!msg.connected) state.phoneDelay = null;
      showPhone();
      showPath();
      break;

    case 'recording':
      state.recording = true;
      updateButtons();
      break;

    case 'recordingStopped':
      state.recording = false;
      updateButtons();
      break;

    case 'error':
      state.reopen = false;
      showError(msg.message);
      break;

    case 'engineExit':
      // the mic opens again by itself if the engine is restarted while it was on
      state.reopenAfterRestart = state.reopenAfterRestart || state.running;
      previewOutput = '';
      state.running = false;
      state.recording = false;
      state.engineDown = !msg.restarting;
      defaultMic.active = false;
      $('status').textContent = msg.restarting ? 'Engine stopped, restarting…' : 'Engine stopped. Press Enable Clarus to start it again.';
      $('status').classList.remove('live');
      clearMeters();
      updateButtons();
      break;

    default:
      break;
  }
});

// ---- appearance: theme, compact / full view, settings page ------------------------------
function applyAppearance() {
  document.body.classList.toggle('light', state.theme === 'light');
  for (const a of ACCENTS) document.body.classList.toggle(`accent-${a}`, a === state.accent && a !== 'orange');
  for (const b of $('accent-choice').children) b.classList.toggle('selected', b.dataset.value === state.accent);
  document.body.classList.toggle('compact', state.compact);
  tone.color = '';                          // the tone graph reads the new colours on its next frame
  queueTone();
  document.body.classList.toggle('no-scope', !state.showScope);
  $('scope-toggle').classList.toggle('on', state.showScope);
  $('scope-toggle').setAttribute('aria-pressed', String(state.showScope));
  $('scope-toggle').title = state.showScope ? 'Hide the spectrum' : 'Show the spectrum';
  $('mode').title = state.compact ? 'Switch to full view' : 'Switch to compact view';

  for (const b of $('theme-choice').children) b.classList.toggle('selected', b.dataset.value === state.theme);
  for (const b of $('view-choice').children) b.classList.toggle('selected', (b.dataset.value === 'compact') === state.compact);

  spectrumColors();
  if (!spectrum.frame) spectrum.frame = requestAnimationFrame(drawSpectrum);

  const mark = (id, on) => { for (const b of $(id).children) b.classList.toggle('selected', (b.dataset.value === 'on') === on); };
  mark('autorun-choice', state.autoRun);
  mark('rawrec-choice', state.recordRaw);
  mark('micall-choice', state.micForAll);
  mark('tray-choice', state.keepInTray);
  mark('mutesound-choice', state.muteSound);
  mark('startup-choice', state.startup.enabled);
  $('startup-setting').hidden = !state.startup.supported;
  api.setTray(state.keepInTray);

  api.setTheme(state.theme);
  api.setAccent(state.accent);
  api.setMode(state.compact ? 'compact' : 'full');
}

function setCompact(compact) {
  state.compact = compact;
  applyAppearance();
  refreshers.forEach((fn) => fn());   // the effect cards fold in the compact window
  save();
}

$('mode').addEventListener('click', () => setCompact(!state.compact));
$('scope-toggle').addEventListener('click', () => {
  state.showScope = !state.showScope;
  applyAppearance();
  save();
});

$('view-choice').addEventListener('click', (event) => {
  const value = event.target.dataset.value;
  if (value) setCompact(value === 'compact');
});

// ---- language (i18n.js) ---------------------------------------------------------------
// What Windows itself shows for Clarus: the tray menu and the title of file windows
const NATIVE_TEXTS = ['Open Clarus', 'Mute mic', 'Update ready ({0})…', 'Quit', 'Clarus (mic muted)', 'Clarus (update {0} ready)',
  'Clarus (mic muted, update {0} ready)', 'Save recording', 'WAV audio', 'MP4 video', 'Find adb', 'Find iproxy',
  'Pick a program for this voice command', 'Programs and shortcuts', 'Add an AI voice (RVC .pth, and its .index if it has one)', 'RVC voice'];

function showLanguage() {
  const select = $('language');
  select.textContent = '';
  select.append(new Option(`Same as Windows (${i18n.langs[i18n.system]})`, ''));
  for (const [code, name] of Object.entries(i18n.langs)) {
    const o = new Option(name, code);
    o.lang = code;
    o.translate = false;
    select.append(o);
  }
  select.value = state.language;
}

$('language').addEventListener('change', () => {
  state.language = $('language').value;
  i18n.set(state.language);
  save();
});

window.addEventListener('langchange', () => {
  api.setTexts(Object.fromEntries(NATIVE_TEXTS.map((t) => [t, tr(t)])));
  // texts a script joins from translated words are made again
  refreshers.forEach((fn) => fn());
  strips.forEach((s) => s.redraw && s.redraw());
  queueTone();
  if (AI.ready) { fillVoskLangs(); buildCommandList(); }
});

$('theme-choice').addEventListener('click', (event) => {
  const value = event.target.dataset.value;
  if (!value) return;
  state.theme = value;
  applyAppearance();
  save();
});

$('accent-choice').addEventListener('click', (event) => {
  const value = event.target.closest('button')?.dataset.value;
  if (!ACCENTS.includes(value)) return;
  state.accent = value;
  applyAppearance();
  save();
});

const onOff = (id, apply) => $(id).addEventListener('click', (event) => {
  const value = event.target.dataset.value;
  if (!value) return;
  apply(value === 'on');
  applyAppearance();
  save();
});

onOff('autorun-choice', (on) => { state.autoRun = on; });
onOff('rawrec-choice', (on) => { state.recordRaw = on; });
onOff('micall-choice', (on) => { state.micForAll = on; syncDefaultMic(); });
onOff('tray-choice', (on) => { state.keepInTray = on; });
onOff('mutesound-choice', (on) => { state.muteSound = on; if (on) openToneOutput(); else closeToneOutput(); });
onOff('startup-choice', (on) => { state.startup.enabled = on; api.setStartup(on); });

// ---- settings: shown in place of the current page; the sidebar and both bars stay --------
const settingsOpen = () => document.body.classList.contains('show-settings');

function showSettings(open) {
  if (open) endTour();
  if (!open && shortcutRecorder.active) cancelRecording();
  document.body.classList.toggle('show-settings', open);
  $('settings-screen').hidden = !open;
  (open ? $('close-settings') : $('open-settings')).focus({ focusVisible: false });
}

$('open-settings').addEventListener('click', () => showSettings(!settingsOpen()));
$('close-settings').addEventListener('click', () => showSettings(false));
document.addEventListener('keydown', (event) => {
  if (event.key === 'Escape' && settingsOpen() && !shortcutRecorder.active) showSettings(false);
});

// The credit and icon links open in the default browser (main.js only accepts these names).
for (const el of document.querySelectorAll('[data-link]')) {
  el.addEventListener('click', () => api.openLink(el.dataset.link));
}

// ---- Settings > Updates ---------------------------------------------------------------
// The main process looks for updates and downloads them in the background (main.js).
// Nothing restarts until you press Update now; while the mic is live that asks once more,
// so an update never cuts your sound in the middle of a game or a call.
const UPDATE_ICONS = {
  idle: 'cloud-download-alt', checking: 'refresh', latest: 'badge-check', available: 'cloud-download-alt',
  downloading: 'cloud-download-alt', ready: 'rocket', installing: 'rotate-right', error: 'triangle-warning', unsupported: 'info',
};

function megabytes(bytes) {
  return `${(bytes / 1048576).toFixed(bytes < 10485760 ? 1 : 0)} MB`;
}

function timeAgo(at) {
  if (!at) return '';
  const minutes = Math.round((Date.now() - at) / 60000);
  if (minutes < 1) return 'just now';
  if (minutes < 60) return `${minutes} min ago`;
  const hours = Math.round(minutes / 60);
  if (hours < 24) return `${hours} h ago`;
  return new Date(at).toLocaleDateString(document.documentElement.lang);
}

function showUpdate() {
  const u = state.update;
  const version = $('version').textContent;
  const card = $('update-card');
  if (card.dataset.status !== u.status || !$('update-icon').firstChild) {
    $('update-icon').replaceChildren(uicon(UPDATE_ICONS[u.status] || 'cloud-download-alt'));
  }
  card.dataset.status = u.status;

  let title = `Clarus ${version}`;
  let text = '';
  switch (u.status) {
    case 'checking':
      text = 'Looking for a new version…';
      break;
    case 'latest':
      title = "You're up to date";
      text = `Clarus ${version} is the newest version. Checked ${timeAgo(u.checkedAt)}.`;
      break;
    case 'available':
    case 'downloading':
      title = `Downloading Clarus ${u.version}`;
      text = "Keep using Clarus as usual. Nothing restarts until you say so.";
      break;
    case 'ready':
      title = `Clarus ${u.version} is ready`;
      text = "Restart Clarus to finish. Your sound stops for a few seconds, so pick a moment when you're not in a game or a call.";
      break;
    case 'installing':
      title = `Installing Clarus ${u.version}`;
      text = 'Clarus is closing to update and opens again in a moment.';
      break;
    case 'error':
      title = "Couldn't check for updates";
      text = u.message || 'Check your internet connection and try again.';
      break;
    case 'unsupported':
      text = 'Updates work in the installed Clarus. This copy runs from the source folder.';
      break;
    default:
      text = state.updates.auto ? 'Clarus looks for updates by itself.' : 'Automatic checks are off.';
  }
  $('update-title').textContent = title;
  $('update-text').textContent = text;

  const downloading = u.status === 'downloading' || u.status === 'available';
  $('update-progress').hidden = !downloading;
  if (downloading) {
    const p = Math.max(0, Math.min(100, u.percent || 0));
    $('update-bar').style.setProperty('--p', (p / 100).toFixed(3));
    $('update-amount').textContent = !p ? 'Starting…'
      : u.total ? `${Math.floor(p)} %  ·  ${megabytes(u.transferred || 0)} of ${megabytes(u.total)}` : `${Math.floor(p)} %`;
  }

  const ready = u.status === 'ready';
  $('update-now').hidden = !ready;
  $('update-check').hidden = ready || u.status === 'installing';
  $('update-check').disabled = ['checking', 'downloading', 'available', 'unsupported'].includes(u.status);
  $('update-check').querySelector('span').textContent = u.status === 'error' ? 'Try again' : 'Check for updates';
  if (!ready) $('update-confirm').hidden = true;
  $('update-now').disabled = !$('update-confirm').hidden;

  const notes = (u.notes || '').trim();
  $('update-notes').hidden = !(notes && (ready || downloading));
  $('update-notes-title').textContent = `What's new in ${u.version || 'this version'}`;
  $('update-notes-text').textContent = notes;

  $('update-pill').hidden = !ready;
  $('update-pill').title = ready ? `Clarus ${u.version} is ready. Install it when it suits you.` : '';

  const mark = (id, on) => { for (const b of $(id).children) b.classList.toggle('selected', (b.dataset.value === 'on') === on); };
  mark('update-auto-choice', state.updates.auto);
  mark('update-quit-choice', state.updates.installOnQuit);
}

function sendUpdateSettings() {
  api.updateConfigure({ auto: state.updates.auto, installOnQuit: state.updates.installOnQuit });
}

/** Opens Settings at the Updates group, from the header pill or the tray. */
function openUpdates() {
  showSettings(true);
  const group = $('updates-group');
  group.scrollIntoView({ block: 'center', behavior: matchMedia('(prefers-reduced-motion: reduce)').matches ? 'auto' : 'smooth' });
  group.classList.remove('flash');
  void group.offsetWidth;   // restart the highlight
  group.classList.add('flash');
}

function installUpdate() {
  $('update-confirm').hidden = true;
  api.updateInstall();
}

$('update-check').addEventListener('click', () => api.updateCheck());
$('update-now').addEventListener('click', () => {
  // While Clarus is cleaning the mic, ask first: the restart stops the sound for a few seconds.
  if (state.running) {
    $('update-confirm').hidden = false;
    $('update-now').disabled = true;
    $('update-later').focus({ focusVisible: false });
  } else {
    installUpdate();
  }
});
$('update-later').addEventListener('click', () => {
  $('update-confirm').hidden = true;
  $('update-now').disabled = false;
  $('update-now').focus();
});
$('update-go').addEventListener('click', installUpdate);
$('update-pill').addEventListener('click', openUpdates);

for (const [id, key] of [['update-auto-choice', 'auto'], ['update-quit-choice', 'installOnQuit']]) {
  $(id).addEventListener('click', (event) => {
    const value = event.target.dataset.value;
    if (!value) return;
    state.updates[key] = value === 'on';
    sendUpdateSettings();
    showUpdate();
    save();
  });
}

api.onUpdate((u) => {
  state.update = u && typeof u.status === 'string' ? u : { status: 'idle' };
  showUpdate();
});
api.onShowUpdates(openUpdates);
setInterval(() => { if (state.update.status === 'latest') showUpdate(); }, 60000);   // keeps "checked 5 min ago" true

// A short note after Clarus has updated itself
let toastTimer = null;
function toast(text) {
  $('toast-text').textContent = text;
  $('toast').hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { $('toast').hidden = true; }, 5000);
}

// ---- controls -----------------------------------------------------------------------
$('input').addEventListener('change', (e) => {
  if (e.target.value === PHONE_INPUT && state.input !== PHONE_INPUT) {
    if (state.input) state.phone.lastMic = state.input;
    setPhoneEnabled(true);
  }
  chooseDevice('input', e.target.value);
  showPhone();
});
$('headset').addEventListener('change', (e) => {
  if (e.target.value !== '*') pickMonitorDevice(e.target.value);   // '*' = several, saved by an older Clarus
});

// Same as Reset in the Windows Volume mixer: every program follows the Windows
// output again. Every track goes back to Same as Windows first, or Clarus would
// move its programs again a moment later.
$('reset-outputs').addEventListener('click', () => {
  for (const track of state.tracks) { track.listen = false; track.output = ''; }
  save();
  sendTracks();
  api.send({ cmd: 'outputs.reset' });
  $('reset-outputs').disabled = true;
  showMixer();
});
$('refresh').addEventListener('click', () => api.send({ cmd: 'listDevices' }));

$('power').addEventListener('click', () => {
  if (state.running) {
    api.send({ cmd: 'close' });
    return;
  }
  if (state.engineDown) {
    // the engine stopped and wasn't restarted: start a new one, then open the mic on "ready"
    state.reopenAfterRestart = true;
    state.engineDown = false;
    $('status').textContent = 'Starting the engine…';
    api.restartEngine().catch(() => {});
    return;
  }
  openDevices();
});
$('open-logs').addEventListener('click', () => api.openLogs());

$('record').addEventListener('click', async () => {
  if (state.recording) {
    api.send({ cmd: 'record.stop' });
    return;
  }
  const file = await api.chooseRecordPath();
  if (file) api.send({ cmd: 'record.start', path: file, raw: state.recordRaw });
});

$('mute').addEventListener('click', () => toggleMute(false));

// ---- mute: the button, the shortcut and the tray all come here --------------------------
function toggleMute(withSound) {
  if (!state.running) return;   // nothing to mute while the mic is stopped
  state.muted = !state.muted;
  api.send({ cmd: 'set', param: 'mute', value: state.muted });
  updateButtons();
  if (withSound && state.muteSound) muteTone(state.muted);
}

// From the shortcut or the tray menu, often while another app is in front.
api.onToggleMute(() => toggleMute(true));

let trayShown = '';
function tellTray() {
  const now = `${state.muted}/${state.running}`;
  if (now === trayShown) return;
  trayShown = now;
  api.sendMuteState({ muted: state.muted, running: state.running });
}

// Two quick soft beeps: falling when the mic mutes, rising when it comes back.
// They never go into the mic. The engine plays Clarus's window where System sound
// plays (AppRouter.h), so they are heard where everything else is. Windows only
// sees Clarus's sound once it is open, so it is opened as soon as the switch is
// on and stays open, quiet; the very first beep then already plays in the right place.
let toneContext = null;
function openToneOutput() {
  if (!state.muteSound) return null;
  try {
    toneContext = toneContext || new AudioContext();
    if (toneContext.state === 'suspended') toneContext.resume();
  } catch (err) {
    console.warn('Mute sound not available:', err.message);
  }
  return toneContext;
}
function closeToneOutput() {
  if (!toneContext) return;
  toneContext.close().catch(() => {});
  toneContext = null;
}
function muteTone(muted) {
  try {
    if (!openToneOutput()) return;
    const notes = muted ? [660, 440] : [440, 660];
    const start = toneContext.currentTime + 0.01;
    notes.forEach((freq, i) => {
      const t = start + i * 0.09;
      const osc = toneContext.createOscillator();
      const gain = toneContext.createGain();
      osc.type = 'sine';
      osc.frequency.value = freq;
      gain.gain.setValueAtTime(0.0001, t);
      gain.gain.exponentialRampToValueAtTime(0.18, t + 0.01);
      gain.gain.exponentialRampToValueAtTime(0.0001, t + 0.08);
      osc.connect(gain).connect(toneContext.destination);
      osc.start(t);
      osc.stop(t + 0.09);
    });
  } catch (err) {
    console.warn('Mute sound not available:', err.message);
  }
}

// ---- mute shortcut: record the keys, register them in main.js ----------------------------
// Keys are named from KeyboardEvent.code, so they do not change with the keyboard layout.
const SPECIAL_KEYS = {
  Space: 'Space', Tab: 'Tab', Enter: 'Enter', Backspace: 'Backspace',
  Insert: 'Insert', Delete: 'Delete', Home: 'Home', End: 'End', PageUp: 'PageUp', PageDown: 'PageDown',
  ArrowUp: 'Up', ArrowDown: 'Down', ArrowLeft: 'Left', ArrowRight: 'Right',
  Minus: '-', Equal: '=', BracketLeft: '[', BracketRight: ']', Backslash: '\\',
  Semicolon: ';', Quote: "'", Comma: ',', Period: '.', Slash: '/', Backquote: '`',
  NumpadAdd: 'numadd', NumpadSubtract: 'numsub', NumpadMultiply: 'nummult',
  NumpadDivide: 'numdiv', NumpadDecimal: 'numdec', ScrollLock: 'Scrolllock', PrintScreen: 'PrintScreen',
};
const KEY_LABELS = {
  Super: 'Win', numadd: 'Num +', numsub: 'Num -', nummult: 'Num *', numdiv: 'Num /', numdec: 'Num .',
  Scrolllock: 'Scroll Lock', PrintScreen: 'Print Screen', PageUp: 'Page Up', PageDown: 'Page Down',
};

function keyName(code) {
  let m;
  if ((m = /^Key([A-Z])$/.exec(code))) return m[1];
  if ((m = /^Digit([0-9])$/.exec(code))) return m[1];
  if ((m = /^Numpad([0-9])$/.exec(code))) return `num${m[1]}`;
  if (/^F([1-9]|1[0-9]|2[0-4])$/.test(code)) return code;
  return SPECIAL_KEYS[code] || '';
}

const keyLabel = (part) => KEY_LABELS[part] || (/^num[0-9]$/.test(part) ? `Num ${part.slice(3)}` : part);

// A key that works alone: it would not get in the way of typing.
const worksAlone = (key) => /^F([1-9]|1[0-9]|2[0-4])$/.test(key) || key === 'Scrolllock';

function showShortcut(accelerator, placeholder) {
  const field = $('shortcut-record');
  field.replaceChildren();
  if (!accelerator) {
    const span = document.createElement('span');
    span.textContent = placeholder || 'Not set';
    field.append(span);
    return;
  }
  accelerator.split('+').forEach((part, i) => {
    if (i) {
      const plus = document.createElement('span');
      plus.className = 'plus';
      plus.textContent = '+';
      field.append(plus);
    }
    const kbd = document.createElement('kbd');
    kbd.textContent = keyLabel(part);
    field.append(kbd);
  });
}

function shortcutWarning(text) {
  $('shortcut-warn').hidden = !text;
  $('shortcut-warn').querySelector('span').textContent = text || '';
}

const prettyShortcut = (accelerator) => accelerator.split('+').map(keyLabel).join(' + ');

// Ask main.js to use these keys. Returns true when Windows let Clarus have them.
async function useShortcut(accelerator) {
  const result = await api.setShortcut(accelerator);
  if (result && result.ok) return true;
  shortcutWarning(result && result.reason === 'invalid'
    ? `Clarus can't use ${prettyShortcut(accelerator)}. Pick other keys.`
    : `Windows or another app already uses ${prettyShortcut(accelerator)}. Pick other keys.`);
  return false;
}

const shortcutRecorder = { active: false };

function stopRecording(keepAccelerator) {
  shortcutRecorder.active = false;
  window.removeEventListener('keydown', onShortcutKey, true);
  window.removeEventListener('blur', cancelRecording);
  window.removeEventListener('mousedown', onShortcutMouse, true);
  $('shortcut-record').classList.remove('recording');
  if (!keepAccelerator) showShortcut(state.shortcut);
}

async function cancelRecording() {
  stopRecording(false);
  if (state.shortcut) await useShortcut(state.shortcut);   // the old keys work again
}

// A click anywhere else stops recording and keeps the old keys.
function onShortcutMouse(event) {
  if (!$('shortcut-record').contains(event.target)) cancelRecording();
}

async function onShortcutKey(event) {
  event.preventDefault();
  event.stopImmediatePropagation();
  if (event.repeat) return;
  if (event.key === 'Escape' && !event.ctrlKey && !event.altKey && !event.metaKey && !event.shiftKey) {
    shortcutWarning('');
    cancelRecording();
    return;
  }
  const mods = [];
  if (event.ctrlKey) mods.push('Ctrl');
  if (event.altKey) mods.push('Alt');
  if (event.shiftKey) mods.push('Shift');
  if (event.metaKey) mods.push('Super');
  const key = keyName(event.code);
  if (!key) {   // only modifiers so far: show them and wait for the key
    showShortcut(mods.join('+'), 'Press keys…');
    return;
  }
  const accelerator = [...mods, key].join('+');
  if (!worksAlone(key) && !mods.some((m) => m !== 'Shift')) {
    showShortcut(accelerator);
    shortcutWarning('Add Ctrl, Alt or the Windows key, so the keys don\'t get in the way of typing. F keys and Scroll Lock work alone.');
    return;   // keep listening
  }
  stopRecording(true);
  showShortcut(accelerator);
  shortcutWarning('');
  if (await useShortcut(accelerator)) {
    state.shortcut = accelerator;
    save();
  } else {
    showShortcut(state.shortcut);
    if (state.shortcut) await api.setShortcut(state.shortcut);   // keep the old keys working
  }
}

$('shortcut-record').addEventListener('click', async () => {
  if (shortcutRecorder.active) return;
  shortcutRecorder.active = true;
  await api.setShortcut('');   // so pressing the current keys records them instead of muting
  shortcutWarning('');
  $('shortcut-record').classList.add('recording');
  showShortcut('', 'Press keys…');
  window.addEventListener('keydown', onShortcutKey, true);
  window.addEventListener('blur', cancelRecording);
  window.addEventListener('mousedown', onShortcutMouse, true);
  $('shortcut-record').blur();   // so Space or Enter is recorded, not taken as a click
});

$('shortcut-clear').addEventListener('click', async () => {
  if (shortcutRecorder.active) stopRecording(true);
  state.shortcut = '';
  await api.setShortcut('');
  showShortcut('');
  shortcutWarning('');
  save();
});

$('rename-off').addEventListener('click', () => {
  state.cableNames = 'original';   // and do not rename it automatically again
  save();
  if (cableRenamed() || /^(micfog|micforge)/i.test(virtualMicName())) renameVirtualMic(true);   // older app names too
});

$('reset').addEventListener('click', () => {
  state.params = { ...DEFAULTS };
  state.profile = '';
  state.autoBack = null;
  sendAllParams();
  save();
  refreshers.forEach((fn) => fn());
});

// ---- start ----------------------------------------------------------------------------
(async () => {
  // ai.js is the next script; let it load before the saved settings are applied
  if (document.readyState === 'loading') await new Promise((r) => document.addEventListener('DOMContentLoaded', r, { once: true }));
  const saved = await api.loadSettings();
  for (const [param, value] of Object.entries(withCompAmount(saved.params, saved.compScale))) {
    if (param in DEFAULTS && typeof value === typeof DEFAULTS[param]) state.params[param] = value;
  }
  // Older versions had built-in voices (effects 0 to 15). They are gone, so a changer left on
  // one of them starts switched off instead of looking on while your normal voice goes out.
  if (state.params['changer.effect'] !== 16) {
    state.params['changer.effect'] = 16;
    state.params['changer.enabled'] = false;
  }
  if (typeof (saved.params || {})['ui.highpass'] === 'number') {   // older settings: Off, 75 or 150 Hz in one
    const hz = saved.params['ui.highpass'];
    state.params['lowcut.enabled'] = hz > 0;
    if (hz > 0) state.params['lowcut.freq'] = hz;
  }
  profilesLoad(saved);
  state.input = saved.input || '';
  state.output = saved.output || '';
  state.cableNames = saved.cableNames === 'original' ? 'original' : 'auto';
  state.renameDeclined = saved.renameDeclined === true;
  for (const [name, d] of Object.entries(saved.monitorDevices || {})) {
    if (d && typeof d.enabled === 'boolean' && typeof d.gain === 'number') state.monitorDevices[name] = { enabled: d.enabled, gain: d.gain };
  }
  if (typeof saved.monitorDevice === 'string' && saved.monitorDevice && !Object.keys(state.monitorDevices).length) {
    state.monitorDevices[saved.monitorDevice] = { enabled: true, gain: -6 };   // from 1.0.4/1.0.5
  }
  state.language = i18n.langs[saved.language] ? saved.language : '';
  await i18n.set(state.language);
  showLanguage();
  state.theme = saved.theme === 'light' ? 'light' : 'dark';
  state.accent = ACCENTS.includes(saved.accent) ? saved.accent : 'orange';
  state.compact = saved.compact === true;
  state.showScope = saved.scope !== false;
  state.autoRun = saved.autoRun !== false;
  state.micForAll = saved.micForAll !== false;
  state.recordRaw = saved.recordRaw === true;
  state.keepInTray = saved.keepInTray !== false;
  state.shortcut = typeof saved.shortcut === 'string' ? saved.shortcut : '';
  state.muteSound = saved.muteSound !== false;
  for (const page of PAGES) state.toursSeen[page] = (saved.toursSeen || {})[page] === true;
  if (saved.mixerTourSeen === true) state.toursSeen.mixer = true;   // 1.1.0 and older only had the Mixer's
  openToneOutput();
  state.startup = await api.getStartup();
  state.tracks = TRACKS.map((_, i) => {
    const t = (saved.tracks || [])[i] || {};
    const fresh = newTrack(i);
    return {
      name: typeof t.name === 'string' && t.name.trim() ? t.name.slice(0, 18) : fresh.name,
      icon: TRACK_ICONS.includes(t.icon) ? t.icon : fresh.icon,
      gain: typeof t.gain === 'number' ? Math.max(FADER.min, Math.min(FADER.max, t.gain)) : fresh.gain,
      mute: t.mute === true,
      send: t.send === true,
      listen: t.listen === true,
      output: typeof t.output === 'string' ? t.output : '',
      stream: t.stream === true,
      streamGain: typeof t.streamGain === 'number' ? Math.max(FADER.min, Math.min(FADER.max, t.streamGain)) : 0,
    };
  });
  const streamer = saved.streamer || {};
  state.streamer = { on: streamer.on === true, output: typeof streamer.output === 'string' ? streamer.output : '' };
  for (const [exe, a] of Object.entries(saved.apps || {})) {
    if (!a || typeof a.enabled !== 'boolean' || typeof a.gain !== 'number') continue;
    const track = Number.isInteger(a.track) && a.track >= 0 && a.track < TRACKS.length ? a.track : null;
    if (track !== null) {
      state.apps[exe] = { enabled: a.enabled, gain: a.gain, track };
      continue;
    }
    // A program from "App sound" (1.5.4 and older): its volume becomes the Music track's, and it stays in what others hear
    state.apps[exe] = { enabled: a.enabled, gain: 0, track: 1 };
    if (a.enabled && !saved.tracks && !state.tracks[1].send) {
      state.tracks[1].send = true;
      state.tracks[1].gain = Math.max(FADER.min, Math.min(FADER.max, a.gain));
    }
  }
  state.page = PAGES.includes(saved.page) ? saved.page : 'effects';
  const u = saved.updates || {};
  state.updates = {
    auto: u.auto !== false,
    installOnQuit: u.installOnQuit !== false,
    lastVersion: typeof u.lastVersion === 'string' ? u.lastVersion : '',
  };
  const p = saved.phone || {};
  state.phone = {
    enabled: p.enabled === true,
    code: typeof p.code === 'string' && /^\d{4}$/.test(p.code) ? p.code : newPhoneCode(),
    adbPath: typeof p.adbPath === 'string' ? p.adbPath : '',
    iproxyPath: typeof p.iproxyPath === 'string' ? p.iproxyPath : '',
    lastMic: typeof p.lastMic === 'string' ? p.lastMic : '',
  };
  if (state.input === PHONE_INPUT) state.phone.enabled = true;   // the phone is the mic, so it has to be able to connect
  api.phoneUsbWatch(state.phone.enabled, state.phone.adbPath, state.phone.iproxyPath);

  const version = await api.getVersion();
  $('version').textContent = version;
  if (state.updates.lastVersion && state.updates.lastVersion !== version) {
    setTimeout(() => toast(`Clarus is updated to ${version}`), 600);
  }
  if (state.updates.lastVersion !== version) { state.updates.lastVersion = version; save(); }
  state.update = (await api.updateGet()) || { status: 'idle' };
  sendUpdateSettings();
  showUpdate();

  aiLoad(saved);
  aiVoiceLoad(saved);
  buildCards();
  buildMixer();
  showPage(state.page);
  setInterval(() => {
    api.send({ cmd: 'listApps' });   // keep the list of playing programs fresh
    if (state.autoRun && !state.autoRunDone && !state.running) api.send({ cmd: 'listDevices' });   // still waiting for the mic
  }, 6000);
  showDevices();
  clearMeters();
  updateButtons();
  applyAppearance();
  showShortcut(state.shortcut);
  if (state.shortcut) useShortcut(state.shortcut);   // shows a warning if the keys are taken now
  api.ready();
})();
