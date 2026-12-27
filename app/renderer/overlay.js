// The captions overlay: a see-through window on top of the game. Clicks pass
// through it (the app sets that), except while you arrange it.
(() => {
  const { listen, emit } = window.__TAURI__.event;
  const { invoke } = window.__TAURI__.core;
  const look = { size: 'm', background: 'none', original: false, lines: 3, seconds: 8, arrange: false, showLang: true };
  const shown = [];   // { el, timer }

  function applyLook() {
    document.body.className = `size-${look.size} bg-${look.background}${look.arrange ? ' arrange' : ''}`;
    if (look.arrange && !shown.length) add({ text: 'Your teammates’ words appear here', lang: 'en', original: null }, true);
    trim();
  }

  function drop(item) {
    clearTimeout(item.timer);
    item.el.classList.add('gone');
    if (item.id) item.gone = true;
    const i = shown.indexOf(item);
    if (i >= 0) shown.splice(i, 1);
    setTimeout(() => item.el.remove(), 650);
  }

  // Each line has an id: while the person talks it shows the words so far
  // ("live", slightly dimmer) and is updated in place; the finished line
  // replaces it, translated. A finished line is never changed again.
  const byId = new Map();   // id -> item

  function fill(el, c) {
    el.textContent = '';
    if (look.showLang && c.lang && c.original) {
      const tag = document.createElement('span');
      tag.className = 'lang';
      tag.textContent = String(c.lang).toUpperCase();
      el.append(tag);
    }
    el.append(document.createTextNode(c.text || ''));
    if (look.original && c.original) {
      const o = document.createElement('span');
      o.className = 'orig';
      o.textContent = c.original;
      el.append(o);
    }
  }

  // Time to read a finished line: a short line still gets over a second, a long one up to
  // 12 seconds. A line is never taken down before that, even when newer lines come in.
  function readMs(text) {
    return Math.min(12000, 1200 + 65 * String(text || '').length);
  }

  function life(item, c) {
    clearTimeout(item.timer);
    if (item.final) {
      const read = readMs(c.text);
      item.readUntil = Date.now() + read;
      item.timer = setTimeout(() => drop(item), Math.max(read, Math.max(3, look.seconds) * 1000));
    } else {
      item.timer = setTimeout(() => drop(item), 15000);   // a live line that never gets finished goes away by itself
    }
  }

  // Keep at most look.lines on screen, but let the oldest stay until it has been read: up to
  // two extra lines wait (dimmed) and roll off one by one, instead of vanishing mid-sentence.
  let trimTimer = 0;
  function trim() {
    clearTimeout(trimTimer);
    const now = Date.now();
    for (const item of [...shown]) {
      if (shown.length <= look.lines) break;
      if (item.final && now >= (item.readUntil || 0)) drop(item);
    }
    while (shown.length > look.lines + 2) drop(shown[0]);
    if (shown.length > look.lines) {
      const next = Math.min(...shown.filter((i) => i.final).map((i) => i.readUntil || now));
      trimTimer = setTimeout(trim, Math.max(100, (Number.isFinite(next) ? next : now + 1000) - now + 20));
    }
    shown.forEach((s, i) => s.el.classList.toggle('old', i < shown.length - 1));
  }

  function add(c, sample) {
    const el = document.createElement('div');
    el.className = 'line';
    fill(el, c);
    document.body.append(el);
    const item = { el, timer: 0, id: c.id, final: c.final !== false, readUntil: 0 };
    if (!sample) life(item, c);
    shown.push(item);
    if (c.id) byId.set(c.id, item);
    trim();
    return item;
  }

  function show(c) {
    const item = c.id ? byId.get(c.id) : null;
    if (item && shown.includes(item)) {
      if (item.final) return;                       // late live words for a finished line
      if (c.final !== false && !c.text) { drop(item); return; }   // turned out to be nothing
      item.final = c.final !== false;
      fill(item.el, c);
      item.el.classList.toggle('live', !item.final);
      life(item, c);
      trim();
      return;
    }
    if (item) {
      // a finished line whose live words timed out (a long sentence) still shows
      if (item.final || c.final === false) return;  // already shown and gone
      byId.delete(c.id);
    }
    if (!c.text) return;
    const fresh = add(c);
    fresh.el.classList.toggle('live', !fresh.final);
    if (byId.size > 200) byId.delete(byId.keys().next().value);
  }

  listen('caption', (e) => {
    if (look.arrange) { for (const s of [...shown]) drop(s); look.arrange = false; applyLook(); }
    show(e.payload || {});
  });
  // Captions started again (a setting changed, a voice command, off and on):
  // line numbers start again from 1, so forget the old ones. Without this, every
  // line after a restart matched a line already shown and gone, and never showed.
  listen('caption-reset', () => {
    for (const s of [...shown]) drop(s);
    byId.clear();
  });
  listen('caption-look', (e) => {
    const was = look.arrange;
    Object.assign(look, e.payload || {});
    if (was && !look.arrange) for (const s of [...shown]) drop(s);
    applyLook();
  });
  document.addEventListener('mousedown', (e) => {
    if (look.arrange && e.button === 0) invoke('overlay_drag').catch(() => {});
  });
  applyLook();
  emit('overlay-ready');
})();
