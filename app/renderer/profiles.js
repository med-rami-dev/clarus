// The top of the Voice effects page: voice profiles (every step of the chain in one click),
// programs that switch the profile while they are open, Smart setup (a short mic test that
// shows what is wrong and sets everything), and a before / after recording of your voice.
'use strict';

const $el = (tag, cls, text) => {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text) e.textContent = text;
  return e;
};
const button = (cls, text, onClick) => {
  const b = $el('button', cls, text);
  b.addEventListener('click', onClick);
  return b;
};

// ---- a window on top of the page ------------------------------------------------------
function openDialog(title, onClose) {
  const dlg = $el('dialog', 'fx-dialog');
  let open = true;
  const close = () => {   // at once, so the next window can open right after
    if (!open) return;
    open = false;
    dlg.close();
    dlg.remove();
    if (onClose) onClose();
  };
  const head = $el('header');
  const h = $el('h2', '', title);
  const x = button('fx-close', '', close);
  x.append(uicon('cross-small'));
  x.setAttribute('aria-label', 'Close');
  head.append(h, x);
  const body = $el('div', 'fx-body');
  const foot = $el('footer');
  dlg.append(head, body, foot);
  dlg.addEventListener('close', close);   // Esc
  document.body.append(dlg);
  dlg.showModal();
  return { body, foot, close };
}

// ---- voice profiles ---------------------------------------------------------------------
// A profile sets every step but these: the mic gain and Room echo belong to your mic and
// room, the output volume to the mixer, and the noise removal quality to your PC.
const NOT_IN_PROFILE = /^(input\.gain|output\.gain|dereverb\.|denoise\.quality|changer\.)/;
const PROFILE_PARAMS = Object.keys(DEFAULTS).filter((p) => !NOT_IN_PROFILE.test(p));
const eqStyle = (name) => ({ 'eq.enabled': true, ...cardOf('eq').presets.find((p) => p.name === name).values });
const PROFILES = [
  { id: 'natural', name: 'Natural', hint: 'Your voice, only cleaner', values: {} },
  { id: 'games', name: 'Clear for games', hint: 'Cuts through game sound and music',
    values: { 'denoise.amount': 0.7, 'lowcut.freq': 100, 'gate.enabled': true, 'gate.threshold': -48, ...eqStyle('Clear for games'), 'ui.comp': 0.5 } },
  { id: 'podcast', name: 'Podcast', hint: 'Full and clean, like a podcast mic',
    values: { 'lowcut.freq': 80, 'gate.enabled': true, 'gate.threshold': -55, 'gate.range': 12, ...eqStyle('Podcast'), 'ui.comp': 0.5 } },
  { id: 'radio', name: 'Radio host', hint: 'Deep, warm and close',
    values: { ...eqStyle('Radio host'), 'deess.amount': 0.6, 'ui.comp': 1, 'limiter.threshold': -2 } },
  { id: 'noisy', name: 'Noisy room', hint: 'Fans, traffic, people around you',
    values: { 'denoise.amount': 0.9, 'lowcut.freq': 120, 'lowcut.steep': true, 'gate.enabled': true, 'gate.threshold': -42, 'gate.range': 24, ...eqStyle('Less boomy'), 'ui.comp': 0.25 } },
];
const allProfiles = () => [...PROFILES, ...state.profiles];
const profileOf = (id) => allProfiles().find((p) => p.id === id);
const profileValues = (p) => ({ ...Object.fromEntries(PROFILE_PARAMS.map((k) => [k, DEFAULTS[k]])), ...p.values });

const same = (a, b) => (typeof a === 'number' && typeof b === 'number' ? Math.abs(a - b) < 0.005 : a === b);
function profileMatches(p) {
  const values = profileValues(p);
  return Object.keys(values).every((k) => same(values[k], state.params[k]));
}

/** Everything a profile holds, as it is now. */
function captureProfile() {
  const values = Object.fromEntries(PROFILE_PARAMS.map((k) => [k, state.params[k]]));
  values['changer.enabled'] = state.params['changer.enabled'];
  return { values, aiVoice: { voice: state.aiVoice.voice, pitch: state.aiVoice.pitch } };
}

function applyProfile(p, byHand = true) {
  if (byHand) state.autoBack = null;   // your own pick stays when the program closes
  state.profile = p.id || '';
  if (p.aiVoice) Object.assign(state.aiVoice, p.aiVoice);
  setParams(profileValues(p));
}

/** A small window that asks for a name; `name` is there to start with. */
function askName(title, note, name, onName) {
  const d = openDialog(title);
  const input = $el('input', 'fx-name');
  input.type = 'text';
  input.maxLength = 24;
  input.placeholder = 'Name';
  input.value = name;
  input.setAttribute('aria-label', 'Name');
  const done = () => {
    const typed = input.value.trim();
    if (!typed) { input.focus(); return; }
    onName(typed);
    d.close();
  };
  input.addEventListener('keydown', (e) => { if (e.key === 'Enter') done(); });
  d.body.append(input);
  if (note) d.body.append($el('p', 'fx-fine', note));
  d.foot.append(button('primary', 'Save', done));
  input.focus();
  input.select();
}

function saveProfile() {
  const edited = state.profiles.find((p) => p.id === state.profile);   // changed one of your own: saving updates it
  askName('Save voice profile', 'Saves every step except Mic gain, Room echo and Output.', edited ? edited.name : '', (name) => {
    const old = state.profiles.find((p) => p.name.toLowerCase() === name.toLowerCase());
    const p = { id: old ? old.id : `my-${Date.now().toString(36)}`, name, ...captureProfile() };
    state.profiles = old ? state.profiles.map((x) => (x === old ? p : x)) : [...state.profiles, p];
    state.profile = p.id;
    save();
    showProfiles();
  });
}

function removeProfile(p) {
  state.profiles = state.profiles.filter((x) => x !== p);
  for (const [exe, id] of Object.entries(state.appProfiles)) if (id === p.id) delete state.appProfiles[exe];
  if (state.profile === p.id) state.profile = '';
  watchPrograms();
  save();
  showProfiles();
}

// ---- the bar -----------------------------------------------------------------------------
let profileMenu = null;

function buildProfileBar() {
  const box = $el('section', 'fx-bar');
  box.setAttribute('aria-label', 'Voice profile');
  const top = $el('div', 'fx-bar-top');
  profileMenu = buildPresetMenu({
    label: 'Voice profile',
    list: allProfiles,
    current: () => {   // the one you picked, or any that is exactly how things are set now
      const picked = profileOf(state.profile);
      return picked && profileMatches(picked) ? picked : allProfiles().find(profileMatches);
    },
    isOwn: (p) => state.profiles.includes(p),
    pick: (p) => applyProfile(p),
    saveText: 'Save voice profile',
    save: saveProfile,
    removeText: (p) => `Remove ${p.name}`,
    remove: removeProfile,
  });
  const menu = $el('div', 'fx-pick');
  profileMenu.parts[0].prepend(uicon('microphone-alt'));
  menu.append($el('h2', 'group-title', 'Voice profile'), ...profileMenu.parts);
  const compare = button('fx-shine', '', () => openPreview());
  compare.append(uicon('solid-headphones'), $el('span', '', 'Before / after'));
  compare.title = 'Record yourself and compare';
  compare.setAttribute('aria-label', 'Before / after');   // small windows show only the icon
  top.append(menu, compare, buildTools());
  box.append(top);
  refreshers.push(showProfiles);
  return box;
}

// The Tools button and its menu: what each tool is called, and what it does in one line
const TOOLS = [
  ['solid-bolt', 'Smart setup', 'Sets everything for your voice after a short test', () => openMicTest()],
  ['solid-gamepad', 'Auto-switch', 'Pick a profile for Discord, OBS or a game', () => openAppProfiles()],
];
function buildTools() {
  const box = $el('div', 'fx-tools');
  const menu = $el('div', 'fx-menu');
  menu.setAttribute('role', 'menu');
  menu.hidden = true;
  const opener = button('fx-tools-open', '', () => show(menu.hidden));
  opener.append(uicon('settings-sliders'), $el('span', '', 'Tools'), uicon('angle-small-down', 'caret'));
  opener.setAttribute('aria-haspopup', 'menu');
  const items = TOOLS.map(([icon, name, hint, run]) => {
    const item = button('', '', () => { show(false); run(); });
    item.setAttribute('role', 'menuitem');
    const tile = $el('i', 'fx-menu-icon');
    tile.append(uicon(icon));
    const words = $el('span', 'fx-menu-words');
    words.append($el('b', '', name), $el('small', '', hint));
    item.append(tile, words);
    menu.append(item);
    return item;
  });
  const outside = (e) => { if (!box.contains(e.target)) show(false); };
  const show = (open) => {
    menu.hidden = !open;
    opener.setAttribute('aria-expanded', String(open));
    document[open ? 'addEventListener' : 'removeEventListener']('pointerdown', outside, true);
    if (open) items[0].focus({ preventScroll: true });
  };
  show(false);
  box.addEventListener('keydown', (e) => {
    if (menu.hidden) return;
    const at = items.indexOf(document.activeElement);
    if (e.key === 'Escape') { show(false); opener.focus(); }
    else if (e.key === 'ArrowDown') items[(at + 1) % items.length].focus();
    else if (e.key === 'ArrowUp') items[(at - 1 + items.length) % items.length].focus();
    else return;
    e.preventDefault();
    e.stopPropagation();
  });
  box.addEventListener('focusout', (e) => { if (e.relatedTarget && !box.contains(e.relatedTarget)) show(false); });
  box.append(opener, menu);
  return box;
}

function showProfiles() {
  if (profileMenu) profileMenu.show();
}

// ---- profiles that follow your programs ------------------------------------------------
// The engine looks every two seconds which of these programs are open (apps.watch).
let openNow = [];

function watchPrograms() {
  api.send({ cmd: 'apps.watch', names: Object.keys(state.appProfiles) });
}

function programsChanged(open) {
  const listed = open.filter((exe) => profileOf(state.appProfiles[exe]));
  const opened = listed.filter((exe) => !openNow.includes(exe));
  openNow = listed;
  const back = state.autoBack;
  if (opened.length) {
    const exe = opened[opened.length - 1];
    if (!back || back.exe !== exe) useForProgram(exe);
  } else if (back && !listed.includes(back.exe)) {
    if (listed.length) useForProgram(listed[listed.length - 1]);
    else {
      // changed by hand meanwhile: then it stays as you set it
      if (profileMatches(profileOf(back.used) || { values: {} })) applyProfile({ ...back.was, id: back.profile }, false);
      state.autoBack = null;
      save();
    }
  }
}

function useForProgram(exe) {
  const p = profileOf(state.appProfiles[exe]);
  const before = state.autoBack || { was: captureProfile(), profile: state.profile };
  applyProfile(p, false);
  state.autoBack = { exe, used: p.id, was: before.was, profile: before.profile };
  save();
  toast(`${exe}: ${state.profiles.includes(p) ? p.name : tr(p.name)}`);
}

function openAppProfiles() {
  const d = openDialog('Auto-switch');
  const list = $el('div', 'fx-rules');
  const fill = (select, choices, value) => {
    for (const [v, name] of choices) {
      const o = $el('option', '', name);
      o.value = v;
      select.append(o);
    }
    select.value = value;
  };
  const draw = () => {
    list.textContent = '';
    const exes = Object.keys(state.appProfiles).sort((a, b) => a.localeCompare(b));
    for (const exe of exes) {
      const row = $el('div', 'fx-rule');
      const name = $el('span', '', exe);
      name.translate = false;
      const pick = $el('select');
      pick.setAttribute('aria-label', `Profile for ${exe}`);
      fill(pick, allProfiles().map((p) => [p.id, p.name]), state.appProfiles[exe]);
      pick.addEventListener('change', () => {
        state.appProfiles[exe] = pick.value;
        if (state.autoBack && state.autoBack.exe === exe) useForProgram(exe);
        save();
      });
      const x = button('fx-chip-x', '', () => {
        delete state.appProfiles[exe];
        save();
        watchPrograms();
        draw();
      });
      x.append(uicon('cross-small'));
      x.setAttribute('aria-label', `Remove ${exe}`);
      row.append(name, pick, x);
      list.append(row);
    }
    const known = [...new Set([...state.runningApps, ...Object.keys(state.apps), 'Discord', 'obs64'])]
      .filter((exe) => exe !== SYSTEM && !(exe in state.appProfiles)).sort((a, b) => a.localeCompare(b));
    const add = $el('select', 'fx-rule-add');
    add.setAttribute('aria-label', 'Add a program');
    fill(add, [['', 'Add a program'], ...known.map((exe) => [exe, exe]), [':file', 'Browse…']], '');
    add.addEventListener('change', async () => {
      let exe = add.value;
      if (exe === ':file') {
        const path = await api.ai.pickProgram();
        const file = String(path || '').split(/[\\/]/).pop();
        exe = /\.exe$/i.test(file) ? file.slice(0, -4) : '';
      }
      if (exe) {
        const taken = Object.keys(state.appProfiles).find((k) => k.toLowerCase() === exe.toLowerCase());
        if (!taken) state.appProfiles[exe] = 'games';
        save();
        watchPrograms();
      }
      draw();
    });
    list.append(add);
  };
  draw();
  d.body.append($el('p', 'fx-lead', 'The profile is on while the program is open. Then your own settings come back.'), list);
  d.foot.append(button('primary', 'Done', d.close));
}

// ---- Smart setup: the mic test ----------------------------------------------------------
// 3 seconds of quiet, then 8 seconds of talking. The level and spectrum come from the meters
// (25 a second), the echo from the engine's room check, which listens to the same 8 seconds.
const QUIET_S = 3, TALK_S = 8;
const micTest = { active: false, phase: '', quiet: [], talk: [], room: null, dialog: null, timer: 0, began: 0 };

const pick = (list, part) => { const s = [...list].sort((a, b) => a - b); return s[Math.min(s.length - 1, Math.floor(part * s.length))]; };

// How a typical voice reads in the five Equalizer bands (dB, compared with the first three
// together), measured the way the engine draws its spectrum.
const VOICE_BANDS = [
  ['eq.low', 80, 190, -1], ['eq.mud', 200, 430, 4], ['eq.mid', 800, 1800, -4], ['eq.clarity', 2200, 4200, -11], ['eq.high', 6000, 11000, -19],
];

/** What the test heard: what is wrong, and the settings that suit this mic and voice. */
function micReport(quiet, talk, gain, room) {
  const noise = pick(quiet.map((m) => m.in - gain), 0.5);       // all levels here are the mic's own, before Mic gain
  const levels = talk.map((m) => m.in - gain);
  const voiced = talk.filter((m) => m.in - gain > Math.max(noise + 10, -70));
  if (voiced.length < 40) return { ok: false };
  const voice = voiced.map((m) => m.in - gain);
  const loud = pick(voice, 0.9);
  const soft = pick(voice, 0.15);
  const clips = levels.filter((db) => db > -0.3).length;
  const snr = loud - noise;
  const newGain = Math.max(-12, Math.min(30, Math.round((-12 - loud) * 2) / 2));
  const now = loud + gain;

  // tone: half of the difference to a typical voice, and nothing for a small one
  const power = (list, lo, hi) => {
    let sum = 0, n = 0;
    for (const m of list) (m.spec || []).forEach((db, i) => { if (BAND_HZ[i] >= lo && BAND_HZ[i] < hi) { sum += 10 ** (db / 10); n += 1; } });
    return n ? sum / n : 0;
  };
  const heard = VOICE_BANDS.map(([, lo, hi]) => 10 * Math.log10(Math.max(1e-12, power(voiced, lo, hi) - power(quiet, lo, hi))));
  const body = (heard[0] + heard[1] + heard[2]) / 3;
  const eq = {};
  VOICE_BANDS.forEach(([param, , , usual], i) => {
    const off = usual - (heard[i] - body);
    const most = param === 'eq.high' ? 3 : 4;
    eq[param] = Math.abs(off) < 3 ? 0 : Math.max(-most, Math.min(most, Math.round(off) / 2));
  });
  const tuned = { ...eqLook(eq), 'eq.enabled': Object.values(eq).some(Boolean) };

  const level = { 'input.gain': newGain };
  const clean = { 'denoise.enabled': true, 'denoise.amount': snr >= 40 ? 0.5 : snr >= 28 ? 0.7 : 0.85 };
  const gate = {
    'gate.enabled': snr < 45,
    'gate.threshold': Math.round(Math.max(-60, Math.min(-35, Math.min(-40, soft + newGain - 8)))),
    'gate.range': snr < 28 ? 24 : 14,
  };
  const echo = room && room.ok
    ? (room.littleEcho ? { 'dereverb.enabled': false } : { 'dereverb.enabled': true, 'dereverb.amount': Math.max(0, Math.min(1, room.amount)) })
    : {};
  const comp = { 'ui.comp': loud - soft > 12 ? 0.5 : 0.25 };

  const findings = [];
  findings.push(clips > 1
    ? { name: 'Clipping', state: 'bad', says: 'Your mic is too loud. Turn it down in Windows or on the mic.' }
    : { name: 'Clipping', state: 'good', says: 'Good' });
  findings.push(now > -4 ? { name: 'Mic level', state: 'bad', says: 'Too loud', fix: level }
    : now < -22 ? { name: 'Mic level', state: 'bad', says: 'Too quiet', fix: level }
      : { name: 'Mic level', state: 'good', says: 'Good' });
  const noisy = { ...clean, ...gate };
  const handled = Object.entries(noisy).every(([k, v]) => same(state.params[k], v));
  findings.push(snr >= 40 ? { name: 'Background noise', state: 'good', says: 'Good' }
    : { name: 'Background noise', state: snr >= 28 ? 'fair' : 'bad', says: snr >= 28 ? 'Some' : 'A lot', fix: handled ? null : noisy });
  findings.push(!room || !room.ok ? { name: 'Room echo', state: 'fair', says: 'Not measured' }
    : room.littleEcho ? { name: 'Room echo', state: 'good', says: 'Good' }
      : { name: 'Room echo', state: room.amount < 0.45 ? 'fair' : 'bad', says: room.amount < 0.45 ? 'Some' : 'A lot', fix: echo });

  return {
    ok: true, findings, clips, snr, noise, loud,
    values: {
      ...level, ...clean, ...gate, ...echo, ...tuned, ...comp,
      'lowcut.enabled': true, 'lowcut.freq': 80, 'deess.enabled': true, 'limiter.enabled': true,
    },
  };
}

function openMicTest() {
  const d = openDialog('Smart setup', () => {
    if (micTest.active) api.send({ cmd: 'roomcheck.cancel' });
    clearInterval(micTest.timer);
    Object.assign(micTest, { active: false, phase: '', dialog: null });
  });
  micTest.dialog = d;
  micTestStart();
}

function micTestStart(problem = '') {
  const { body, foot } = micTest.dialog;
  micTest.phase = 'start';
  body.textContent = '';
  foot.textContent = '';
  const lead = $el('p', problem ? 'fx-lead bad' : 'fx-lead',
    problem || (state.running ? 'Stay quiet for 3 seconds, then talk normally for 8.' : 'Press Enable Clarus first.'));
  body.append(lead);
  const go = button('primary', problem ? 'Try again' : 'Start test', () => {
    Object.assign(micTest, { active: true, phase: 'quiet', quiet: [], talk: [], room: null, began: performance.now(), gain: state.params['input.gain'] });
    micTestDraw();
    clearInterval(micTest.timer);
    micTest.timer = setInterval(micTestTick, 100);
  });
  go.disabled = !state.running;
  foot.append(go);
}

function micTestDraw() {
  const { body, foot } = micTest.dialog;
  body.textContent = '';
  foot.textContent = '';
  const quiet = micTest.phase === 'quiet';
  const box = $el('div', 'fx-listen');
  const ring = $el('div', 'fx-ring');
  ring.append(uicon(quiet ? 'volume-mute' : 'microphone'));
  const left = $el('output', 'fx-left');
  box.append(ring, $el('strong', '', quiet ? 'Stay quiet' : 'Now talk normally'), left);
  body.append(box);
  Object.assign(micTest, { ring, left });
}

function micTestTick() {
  if (!micTest.active) return;
  const seconds = (performance.now() - micTest.began) / 1000;
  const total = micTest.phase === 'quiet' ? QUIET_S : TALK_S;
  micTest.left.textContent = `${Math.max(0, Math.ceil(total - seconds))} s`;
  if (micTest.phase === 'quiet' && seconds >= QUIET_S) {
    Object.assign(micTest, { phase: 'talk', began: performance.now() });
    api.send({ cmd: 'roomcheck.start', seconds: TALK_S });
    micTestDraw();
  } else if (micTest.phase === 'talk' && ((seconds >= TALK_S && micTest.room) || seconds > TALK_S + 3)) {
    micTestResults();
  }
}

function micTestResults() {
  clearInterval(micTest.timer);
  api.send({ cmd: 'roomcheck.cancel' });
  Object.assign(micTest, { active: false, phase: 'results' });
  const r = micTest.quiet.length && micTest.talk.length ? micReport(micTest.quiet, micTest.talk, micTest.gain, micTest.room) : { ok: false };
  if (!r.ok) { micTestStart('Clarus heard too little talking.'); return; }
  micTest.report = r;
  const { body, foot, close } = micTest.dialog;
  body.textContent = '';
  foot.textContent = '';
  const list = $el('div', 'fx-findings');
  for (const f of r.findings) {
    const row = $el('div', `fx-finding ${f.state}`);
    const words = $el('div');
    words.append($el('strong', '', f.name), $el('span', '', f.says));
    row.append($el('i'), words);
    if (f.fix) {
      const fix = button('', 'Fix', () => {
        setParams(f.fix);
        fix.textContent = 'Done';
        fix.disabled = true;
      });
      row.append(fix);
    }
    list.append(row);
  }
  body.append(list);
  foot.append(button('', 'Test again', () => micTestStart()), button('primary', 'Apply settings', () => {
    state.profile = '';
    state.autoBack = null;
    setParams(r.values);
    close();
    toast('Clarus is set up for your voice');
  }));
}

// ---- before / after: the same few seconds of your voice, untouched and cleaned ----------
// Two waveforms on one scale, so the noise that went away is seen as well as heard.
const PREVIEW_S = 5;
const LIVE_BARS = 84;
const SHARE_TAG = '#ClarusMic';
const SIDES = [['before', 'Before'], ['after', 'After']];
const sample = { dialog: null, state: 'idle', buffers: null, pcm: null, rate: 0, peaks: null, playing: null, after: true, ctx: null, timer: 0,
  film: null, filmCanvas: null, mp4: null, mp4Url: '', levels: [], bars: [], lanes: null, stage: null, frame: 0, began: 0, shownAt: 0, startedAt: 0 };
const calm = () => matchMedia('(prefers-reduced-motion: reduce)').matches;

function openPreview() {
  sample.dialog = openDialog('Before / after', () => {
    if (sample.state === 'recording') api.send({ cmd: 'preview.cancel' });
    clearInterval(sample.timer);
    cancelAnimationFrame(sample.frame);
    stopSample();
    if (sample.ctx) sample.ctx.close().catch(() => {});
    // the recording is not kept
    Object.assign(sample, { dialog: null, state: 'idle', buffers: null, pcm: null, peaks: null, ctx: null, lanes: null, stage: null, left: null, film: null, filmCanvas: null });
    dropFilm();
  });
  sample.dialog.body.parentElement.classList.add('fx-compare');
  drawPreview();
}

function recordSample() {
  stopSample();
  dropFilm();
  Object.assign(sample, { state: 'recording', buffers: null, pcm: null, peaks: null, began: performance.now(), levels: Array(LIVE_BARS).fill(0), bars: Array(LIVE_BARS).fill(0) });
  api.send({ cmd: 'preview.start', seconds: PREVIEW_S });
  clearInterval(sample.timer);
  sample.timer = setInterval(() => {
    if (sample.state !== 'recording') { clearInterval(sample.timer); return; }
    const s = (performance.now() - sample.began) / 1000;
    if (s > PREVIEW_S + 4) { sample.state = 'idle'; clearInterval(sample.timer); drawPreview(); return; }
    if (sample.left) sample.left.textContent = `${Math.max(0, Math.ceil(PREVIEW_S - s))} s`;
  }, 100);
  drawPreview();
}

/** A level from the engine's meters while recording: it goes in the bar for this moment. */
function sampleLevel(db) {
  const at = Math.floor((performance.now() - sample.began) / 1000 / PREVIEW_S * LIVE_BARS);
  if (at >= 0 && at < LIVE_BARS) sample.levels[at] = Math.max(sample.levels[at], Math.min(1, Math.max(0, (db + 60) / 60)));
}

function drawPreview() {
  if (!sample.dialog) return;
  const { body, foot } = sample.dialog;
  cancelAnimationFrame(sample.frame);
  body.textContent = '';
  foot.textContent = '';
  Object.assign(sample, { left: null, lanes: null, stage: null });
  if (sample.state === 'recording') {
    const box = $el('div', 'fx-stage');
    const line = $el('div', 'fx-stage-line');
    sample.left = $el('output', 'fx-left', `${PREVIEW_S} s`);
    line.append($el('i', 'fx-rec'), $el('strong', '', 'Say something'), sample.left);
    sample.stage = $el('canvas', 'fx-wave');
    box.append(line, sample.stage);
    body.append(box);
    animatePreview();
    return;
  }
  if (sample.state === 'filming') {
    const box = $el('div', 'fx-stage fx-film');
    const line = $el('div', 'fx-stage-line');
    sample.left = $el('output', 'fx-left', '0%');
    line.append($el('strong', '', 'Making the video…'), sample.left);
    sample.filmCanvas = $el('canvas');
    Object.assign(sample.filmCanvas, { width: FILM.w, height: FILM.h });
    box.append(sample.filmCanvas, line);
    body.append(box);
    const cancel = button('', 'Cancel', () => { Object.assign(sample, { state: 'ready', film: null }); drawPreview(); });
    foot.append(cancel);
    cancel.focus();
    return;
  }
  if (sample.state === 'watching') {
    const box = $el('div', 'fx-stage fx-film');
    const film = $el('video');
    Object.assign(film, { src: sample.mp4Url, controls: true, autoplay: true, disablePictureInPicture: true });
    film.setAttribute('controlslist', 'nodownload nofullscreen noplaybackrate noremoteplayback');
    box.append(film);
    body.append(box);
    const save = button('primary', '', () => downloadSample('video', sample.mp4, save, 'Save'));
    save.append(uicon('download'), $el('span', '', 'Save'));
    foot.append(button('', 'Back', () => { film.pause(); sample.state = 'ready'; drawPreview(); }), save);
    save.focus();
    return;
  }
  if (!sample.buffers) {
    const box = $el('div', 'fx-stage idle');
    const ring = $el('div', 'fx-ring');
    ring.append(uicon('microphone'));
    box.append(ring, $el('p', 'fx-lead', !state.running ? 'Press Enable Clarus first.' : state.muted ? 'Unmute your mic first.' : 'Say something for 5 seconds, then compare.'));
    body.append(box);
    const go = button('primary', 'Record', recordSample);
    go.disabled = !state.running || state.muted;
    foot.append(go);
    go.focus();
    return;
  }
  sample.lanes = SIDES.map(([side, name], i) => {
    const lane = $el('div', `fx-lane ${side}`);
    const head = $el('div', 'fx-lane-head');
    const choose = button('fx-lane-name', '', () => {});   // the click goes on to the lane
    choose.append(uicon(i ? 'sparkles' : 'microphone'), $el('span', '', name));
    const get = button('fx-get', '');
    get.append(uicon('download'), $el('span', '', 'Download'));
    get.addEventListener('click', (e) => { e.stopPropagation(); downloadSample(side, wavFile(sample.pcm[i], sample.rate), get); });
    const wave = $el('canvas', 'fx-wave');
    head.append(choose, get);
    lane.append(head, wave);
    lane.addEventListener('click', (e) => {
      const same = sample.after === (i === 1);
      sample.after = i === 1;
      if (e.target === wave && (same || !sample.playing)) {   // a place in the waveform: play from there
        const r = wave.getBoundingClientRect();
        playSample((e.clientX - r.left) / r.width * sample.buffers[0].duration);
      } else if (sample.playing) mixSample();
      showPreview();
    });
    return { lane, choose, wave };
  });
  body.append(...sample.lanes.map((l) => l.lane), shareIdea());
  sample.play = button('primary fx-play', '', () => { if (sample.playing) stopSample(); else playSample(); showPreview(); });
  foot.append(button('', 'Record again', recordSample), sample.play);
  showPreview();
  sample.play.focus();
}

/** Which one is heard, and whether it plays. The waveforms stay, so nothing jumps. */
function showPreview() {
  if (!sample.lanes) return;
  sample.lanes.forEach(({ lane, choose }, i) => {
    const on = sample.after === (i === 1);
    lane.classList.toggle('on', on);
    choose.setAttribute('aria-pressed', String(on));
  });
  if (sample.playing) sample.play.replaceChildren($el('span', '', 'Stop'));
  else sample.play.replaceChildren(uicon('play-alt'), $el('span', '', 'Play'));
  animatePreview();
}

/** Draws until nothing moves: the live bars, the waveforms growing in, the place it plays. */
function animatePreview() {
  cancelAnimationFrame(sample.frame);
  if (!sample.dialog) return;
  let moving = false;
  if (sample.stage) {
    const now = (performance.now() - sample.began) / 1000 / PREVIEW_S;
    sample.bars = sample.bars.map((h, i) => h + (sample.levels[i] - h) * (calm() ? 1 : 0.3));
    drawWave(sample.stage, sample.bars, Math.min(1, now), 1);
    moving = true;
  } else if (sample.lanes) {
    const grown = calm() ? 1 : Math.min(1, (performance.now() - sample.shownAt) / 600);
    const at = sample.playing ? Math.max(0, (sample.ctx.currentTime - sample.startedAt) / sample.buffers[0].duration) : -1;
    sample.lanes.forEach(({ wave }, i) => drawWave(wave, sample.peaks[i], at, grown));
    moving = grown < 1 || !!sample.playing;
  }
  if (moving) sample.frame = requestAnimationFrame(animatePreview);
}

/** Rounded bars. `at` (0 to 1) is the place in time, -1 for none; `grown` brings them in from the left. */
function drawWave(canvas, bars, at, grown) {
  const w = canvas.clientWidth, h = canvas.clientHeight, dpr = devicePixelRatio || 1;
  if (!w || !h) return;
  if (canvas.width !== Math.round(w * dpr) || canvas.height !== Math.round(h * dpr)) { canvas.width = Math.round(w * dpr); canvas.height = Math.round(h * dpr); }
  const g = canvas.getContext('2d');
  g.setTransform(dpr, 0, 0, dpr, 0, 0);
  g.clearRect(0, 0, w, h);
  g.fillStyle = getComputedStyle(canvas).color;
  const step = w / bars.length, thick = Math.max(1.5, step * 0.55);
  bars.forEach((v, i) => {
    const t = Math.max(0, Math.min(1, grown * 1.6 - i / bars.length * 0.6));
    const tall = Math.max(thick, v * (h - 4) * (1 - (1 - t) ** 3));
    g.globalAlpha = at < 0 || i / bars.length <= at ? 1 : 0.35;
    g.beginPath();
    g.roundRect(i * step + (step - thick) / 2, (h - tall) / 2, thick, tall, thick / 2);
    g.fill();
  });
  if (at < 0) return;
  g.globalAlpha = 1;
  g.fillStyle = getComputedStyle(canvas.parentElement).color;
  g.fillRect(Math.min(w - 2, at * w), 0, 2, h);
}

/** The loudest moment in each bar, both on the scale of the louder recording. */
function samplePeaks(pcms, count = LIVE_BARS) {
  const all = pcms.map((pcm) => Array.from({ length: count }, (_, i) => {
    let top = 0;
    for (let k = Math.floor(i * pcm.length / count); k < Math.floor((i + 1) * pcm.length / count); k++) top = Math.max(top, Math.abs(pcm[k]));
    return top / 32768;
  }));
  const loudest = Math.max(0.02, ...all.flat());
  return all.map((bars) => bars.map((v) => Math.sqrt(v / loudest)));   // the root keeps quiet noise in sight
}

/** A mono 16-bit WAV file. */
function wavFile(pcm, rate) {
  const bytes = new Uint8Array(44 + pcm.byteLength);
  const v = new DataView(bytes.buffer);
  const word = (at, s) => [...s].forEach((c, i) => v.setUint8(at + i, c.charCodeAt(0)));
  word(0, 'RIFF'); v.setUint32(4, 36 + pcm.byteLength, true); word(8, 'WAVEfmt ');
  v.setUint32(16, 16, true); v.setUint16(20, 1, true); v.setUint16(22, 1, true);
  v.setUint32(24, rate, true); v.setUint32(28, rate * 2, true); v.setUint16(32, 2, true); v.setUint16(34, 16, true);
  word(36, 'data'); v.setUint32(40, pcm.byteLength, true);
  bytes.set(new Uint8Array(pcm.buffer, pcm.byteOffset, pcm.byteLength), 44);
  return bytes;
}

/** Before, a short pause, then After: one file to post. */
function bothSamples() {
  const [before, after] = sample.pcm;
  const pause = Math.round(sample.rate * 0.5);
  const both = new Int16Array(before.length + pause + after.length);
  both.set(before);
  both.set(after, before.length + pause);
  return both;
}

/** A joke to play on friends with the After recording, and the tag to post it all under. */
function shareIdea() {
  const box = $el('div', 'fx-share');
  const tag = $el('b', 'fx-tag', SHARE_TAG);
  tag.translate = false;
  const copy = button('', 'Copy tag', async () => {
    try {
      await navigator.clipboard.writeText(SHARE_TAG);
      copy.textContent = 'Done';
      setTimeout(() => { copy.textContent = 'Copy tag'; }, 2000);
    } catch { getSelection().selectAllChildren(tag); }   // ready for Ctrl+C
  });
  const film = button('primary', '', filmSample);
  film.append(uicon('download'), $el('span', '', 'Save as video'));
  const both = button('', '', () => downloadSample('both', wavFile(bothSamples(), sample.rate), both, 'Save audio only'));
  both.append(uicon('download'), $el('span', '', 'Save audio only'));
  const top = $el('div', 'fx-share-actions');
  top.append(tag, copy);
  const actions = $el('div', 'fx-share-actions pick');
  actions.append(film, both);
  box.append($el('strong', '', 'Fun idea: tell your friends you got a new mic'), $el('p', '', 'Send them only the After recording. Then post both, with their reaction, under this tag. We want to see it!'), top, actions);
  return box;
}

function previewProblem(text) {
  const problem = $el('p', 'fx-lead bad', text);   // a toast would be behind this window
  problem.setAttribute('role', 'alert');
  sample.dialog.body.append(problem);
}

async function downloadSample(kind, data, get, label = 'Download') {
  sample.dialog.body.querySelector('.fx-lead.bad')?.remove();
  get.disabled = true;
  try {
    if (await api.savePreview(kind, data)) {
      get.classList.add('done');
      get.replaceChildren(uicon('check-circle'), $el('span', '', 'Done'));
      setTimeout(() => { get.classList.remove('done'); get.replaceChildren(uicon('download'), $el('span', '', label)); }, 2000);
    }
  } catch (err) {
    if (sample.dialog) previewProblem(`Could not write to ${err}`);
  }
  get.disabled = false;
}

// ---- the video: both recordings as a clip to post ----------------------------------------
// Drawn picture by picture and packed as an MP4 on this PC, faster than it plays. Upright,
// for TikTok, Reels and Shorts, with the words clear of the buttons those put at the bottom.
const FILM = { w: 1080, h: 1920, fps: 30, pause: 0.5, tail: 1.2, bars: 56 };
const smooth = (x) => { const t = Math.max(0, Math.min(1, x)); return t * t * (3 - 2 * t); };

/** One picture, `t` seconds in. `look` has the bars, the length of a recording, the names and the colour. */
function filmFrame(g, t, look) {
  const { w, h } = FILM;
  const { peaks, length, names, accent } = look;
  const turn = smooth((t - length) / FILM.pause);   // 0: Before is heard, 1: After
  const end = smooth((t - length * 2 - FILM.pause) / 0.4);
  g.globalAlpha = 1;
  g.fillStyle = '#08090a';
  g.fillRect(0, 0, w, h);
  g.textAlign = 'center';
  g.direction = 'ltr';
  g.fillStyle = '#a4a9b2';
  g.font = '600 46px Inter, Rubik, sans-serif';
  g.fillText('Clarus', w / 2, 290);
  g.save();
  g.translate(w / 2, 400);
  g.scale(1 + end * 0.1, 1 + end * 0.1);
  g.fillStyle = accent;
  g.font = '800 104px Inter, Rubik, sans-serif';
  g.fillText(SHARE_TAG, 0, 0);
  g.restore();

  peaks.forEach((bars, side) => {
    const on = side ? turn : 1 - turn;
    const at = (t - side * (length + FILM.pause)) / length;   // 0 to 1 while this one is heard
    const live = at >= 0 && at <= 1;
    const x = 70, y = 500 + side * 490, wide = w - 140, tall = 440;
    g.globalAlpha = 1;
    g.fillStyle = '#17181a';
    g.beginPath(); g.roundRect(x, y, wide, tall, 44); g.fill();
    g.globalAlpha = on;
    g.strokeStyle = accent;
    g.lineWidth = 5;
    g.beginPath(); g.roundRect(x, y, wide, tall, 44); g.stroke();
    g.globalAlpha = 0.5 + 0.5 * on;
    g.fillStyle = '#f2f4f6';
    g.font = '700 60px Inter, Rubik, sans-serif';
    g.fillText(names[side], w / 2, y + 92);

    const left = x + 50, room = wide - 100, middle = y + 265, step = room / bars.length, thick = step * 0.56;
    const now = at * bars.length;
    const loud = live ? bars[Math.min(bars.length - 1, Math.floor(now))] : 0;
    g.fillStyle = side ? accent : '#c3c8d0';
    bars.forEach((v, i) => {
      const grown = smooth(t * 2 - i / bars.length);
      const swell = live ? 1 + 0.45 * loud * Math.exp(-(((i - now) / 3) ** 2)) : 1;   // the bars rise as the voice passes
      const high = Math.max(thick, Math.min(270, v * 200 * swell * grown));
      g.globalAlpha = (0.45 + 0.55 * on) * (i <= now ? 1 : 0.35);
      g.beginPath(); g.roundRect(left + i * step + (step - thick) / 2, middle - high / 2, thick, high, thick / 2); g.fill();
    });
    if (!live) return;
    g.globalAlpha = 1;
    g.fillStyle = '#ffffff';
    g.beginPath(); g.roundRect(left + at * room - 3, middle - 145, 6, 290, 3); g.fill();
  });
  g.globalAlpha = 1;
}

/** The MP4 as bytes, or null when `going` says to stop. */
async function makeFilm(canvas, going, progress) {
  const { w, h, fps } = FILM;
  const { pcm, rate } = sample;
  const length = pcm[0].length / rate;
  const total = length * 2 + FILM.pause + FILM.tail;
  const look = { peaks: samplePeaks(pcm, FILM.bars), length, names: SIDES.map(([, name]) => tr(name)), accent: getComputedStyle(document.body).getPropertyValue('--accent').trim() };
  await Promise.all(['600 46px Inter', '700 60px Inter', '800 104px Inter', '600 60px Rubik'].map((font) => document.fonts.load(font, look.names.join('') + SHARE_TAG)));

  const mixer = new OfflineAudioContext(2, Math.ceil(total * 48000), 48000);
  const source = mixer.createBufferSource();
  source.buffer = sampleBuffer(mixer, bothSamples(), rate);
  source.connect(mixer.destination);
  source.start();
  const sound = await mixer.startRendering();
  if (!going()) return null;

  const muxer = new Mp4Muxer.Muxer({
    target: new Mp4Muxer.ArrayBufferTarget(), fastStart: 'in-memory',
    video: { codec: 'avc', width: w, height: h, frameRate: fps }, audio: { codec: 'aac', numberOfChannels: 2, sampleRate: 48000 },
  });
  let problem = null;
  const error = (err) => { problem = err; };
  const video = new VideoEncoder({ output: (chunk, meta) => muxer.addVideoChunk(chunk, meta), error });
  const audio = new AudioEncoder({ output: (chunk, meta) => muxer.addAudioChunk(chunk, meta), error });
  try {
    video.configure({ codec: 'avc1.640028', width: w, height: h, framerate: fps, bitrate: 3e6 });
    audio.configure({ codec: 'mp4a.40.2', numberOfChannels: 2, sampleRate: 48000, bitrate: 160000 });
    const [l, r] = [sound.getChannelData(0), sound.getChannelData(1)];
    for (let at = 0; at < sound.length; at += 4800) {
      const n = Math.min(4800, sound.length - at);
      const data = new Float32Array(n * 2);
      data.set(l.subarray(at, at + n));
      data.set(r.subarray(at, at + n), n);
      const block = new AudioData({ format: 'f32-planar', sampleRate: 48000, numberOfFrames: n, numberOfChannels: 2, timestamp: Math.round(at / 48000 * 1e6), data });
      audio.encode(block);
      block.close();
    }
    const g = canvas.getContext('2d');
    const frames = Math.round(total * fps);
    for (let f = 0; f < frames; f++) {
      filmFrame(g, f / fps, look);
      const frame = new VideoFrame(canvas, { timestamp: Math.round(f / fps * 1e6), duration: Math.round(1e6 / fps) });
      video.encode(frame, { keyFrame: f % (fps * 2) === 0 });
      frame.close();
      progress(f / frames);
      do await new Promise((next) => { setTimeout(next); }); while (video.encodeQueueSize > 4 && !problem && going());
      if (problem) throw problem;
      if (!going()) return null;
    }
    await Promise.all([video.flush(), audio.flush()]);
    if (problem) throw problem;
    if (!going()) return null;
    muxer.finalize();
    return new Uint8Array(muxer.target.buffer);
  } finally {
    for (const coder of [video, audio]) if (coder.state !== 'closed') coder.close();
  }
}

/** Forgets the video: it is only kept while this window is open. */
function dropFilm() {
  if (sample.mp4Url) URL.revokeObjectURL(sample.mp4Url);
  Object.assign(sample, { mp4: null, mp4Url: '' });
}

/** Makes the video, or takes the one already made, and shows it before you save it. */
async function filmSample() {
  stopSample();
  sample.ctx.suspend().catch(() => {});   // so it does not compete with the video's sound; playSample wakes it
  if (sample.mp4) { sample.state = 'watching'; drawPreview(); return; }
  const job = {};
  const going = () => sample.film === job;
  Object.assign(sample, { state: 'filming', film: job });
  drawPreview();
  let mp4 = null, failed = false;
  try {
    mp4 = await makeFilm(sample.filmCanvas, going, (part) => { if (going()) sample.left.textContent = `${Math.round(part * 100)}%`; });
  } catch (err) {
    console.error('video', err);
    failed = true;
  }
  if (!going()) return;   // cancelled or closed
  Object.assign(sample, { state: mp4 ? 'watching' : 'ready', film: null });
  if (mp4) Object.assign(sample, { mp4, mp4Url: URL.createObjectURL(new Blob([mp4], { type: 'video/mp4' })) });
  drawPreview();
  if (failed) previewProblem('The video could not be made. Save the audio instead.');
}

function decodeSample(base64) {
  const bytes = Uint8Array.from(atob(base64), (c) => c.charCodeAt(0));
  return new Int16Array(bytes.buffer, 0, bytes.length >> 1);
}
function sampleBuffer(ctx, pcm, rate) {
  const buffer = ctx.createBuffer(1, pcm.length, rate);
  const out = buffer.getChannelData(0);
  for (let i = 0; i < pcm.length; i++) out[i] = pcm[i] / 32768;
  return buffer;
}

// Both play together and only one is heard, so switching never loses your place
function playSample(from = 0) {
  stopSample();
  const { ctx, buffers } = sample;
  ctx.resume().catch(() => {});   // closed meanwhile
  const parts = buffers.map((buffer) => {
    const source = ctx.createBufferSource();
    const gain = ctx.createGain();
    source.buffer = buffer;
    source.connect(gain).connect(ctx.destination);
    return { source, gain };
  });
  sample.playing = parts;
  sample.startedAt = ctx.currentTime - from;
  parts.forEach(({ gain }, i) => { gain.gain.value = (i === 1) === sample.after ? 1 : 0; });
  parts[0].source.onended = () => { if (sample.playing === parts) { sample.playing = null; showPreview(); } };
  parts.forEach(({ source }) => source.start(0, from));
}
function mixSample() {
  sample.playing.forEach(({ gain }, i) => gain.gain.setTargetAtTime((i === 1) === sample.after ? 1 : 0, sample.ctx.currentTime, 0.01));
}
function stopSample() {
  const parts = sample.playing;
  sample.playing = null;
  if (parts) parts.forEach(({ source }) => { try { source.stop(); } catch { /* not started */ } });
}

// ---- engine events -------------------------------------------------------------------
function profilesEvent(msg) {
  switch (msg.event) {
    case 'ready':
      watchPrograms();
      break;
    case 'apps':
      if (msg.open) programsChanged(msg.open);
      break;
    case 'meters':
      if (sample.stage) sampleLevel(msg.in);
      if (micTest.active && msg.specIn) {
        // the first moment of each part still has the last one in it
        if ((performance.now() - micTest.began) / 1000 > 0.4) micTest[micTest.phase].push({ in: msg.in, spec: msg.specIn });
        if (micTest.ring) micTest.ring.style.setProperty('--level', String(Math.max(0, Math.min(1, (msg.in + 60) / 60))));
      }
      break;
    case 'roomcheck.done':
      if (micTest.active) micTest.room = msg;
      break;
    case 'preview':
      if (sample.state !== 'recording' || !sample.dialog) break;
      sample.ctx = sample.ctx || new AudioContext();
      sample.pcm = [msg.raw, msg.clean].map(decodeSample);
      Object.assign(sample, { state: 'ready', after: true, rate: msg.rate, shownAt: performance.now(), peaks: samplePeaks(sample.pcm), buffers: sample.pcm.map((pcm) => sampleBuffer(sample.ctx, pcm, msg.rate)) });
      playSample();
      drawPreview();
      break;
    case 'stopped':
    case 'engineExit':
      if (micTest.active) {
        clearInterval(micTest.timer);
        micTest.active = false;
        micTestStart('The mic stopped. Try again.');
      }
      if (sample.state === 'recording') { sample.state = 'idle'; setTimeout(drawPreview); }
      break;
    default:
      break;
  }
}

// ---- saved settings --------------------------------------------------------------------
function profilesLoad(saved) {
  const goodValues = (v) => Object.fromEntries(Object.entries(withCompAmount(v, saved.compScale)).filter(([k, x]) => k in DEFAULTS && typeof x === typeof DEFAULTS[k]));
  const goodVoice = (a) => (a && typeof a.voice === 'string' && Number.isFinite(a.pitch) ? { voice: a.voice, pitch: a.pitch } : undefined);
  const good = (p) => ({ values: goodValues(p.values), aiVoice: goodVoice(p.aiVoice) });
  state.profiles = (Array.isArray(saved.profiles) ? saved.profiles : [])
    .filter((p) => p && typeof p.id === 'string' && typeof p.name === 'string')
    .map((p) => ({ id: p.id, name: p.name.slice(0, 24), ...good(p) }));
  state.eqPresets = (Array.isArray(saved.eqPresets) ? saved.eqPresets : [])
    .filter((p) => p && typeof p.id === 'string' && typeof p.name === 'string')
    .map((p) => ({ id: p.id, name: p.name.slice(0, 24), values: eqLook(goodValues(p.values)) }));
  state.profile = profileOf(saved.profile) ? saved.profile : '';
  state.appProfiles = Object.fromEntries(Object.entries(saved.appProfiles || {}).filter(([, id]) => profileOf(id)));
  const b = saved.autoBack;
  state.autoBack = b && b.was && typeof b.exe === 'string' ? { exe: b.exe, used: String(b.used), profile: String(b.profile || ''), was: good(b.was) } : null;
  state.voiceRiskRead = saved.voiceRiskRead === true;
}
