// Clarus on Linux: the window is written for Windows, so here its texts say "Linux" instead.
// Loaded before i18n.js: the page's English is changed first, and the translations are
// changed the same way, so both still match. On Windows this only sets LINUX to false.
window.LINUX = /linux/i.test(navigator.userAgent) && !/android/i.test(navigator.userAgent);

if (window.LINUX) {
  const ATTRS = ['title', 'aria-label', 'placeholder', 'label'];
  // The key on the keyboard is still called the Windows key
  const say = (s) => s.replace(/\b(adb|iproxy)\.exe\b/g, '$1').replace(/Windows(?! key)/g, 'Linux');
  const skip = (el) => !el || !!el.closest('[translate="no"], script, style, textarea');

  const text = (node) => { const to = say(node.data); if (to !== node.data && !skip(node.parentElement)) node.data = to; };
  const attr = (el, name) => {
    const from = el.getAttribute(name);
    if (from && say(from) !== from && !skip(el)) el.setAttribute(name, say(from));
  };
  const visit = (node) => {
    if (node.nodeType === 3) { text(node); return; }
    if (node.nodeType !== 1) return;
    for (const name of ATTRS) attr(node, name);
    for (const child of node.childNodes) visit(child);
  };

  new MutationObserver((records) => {
    for (const r of records) {
      if (r.type === 'attributes') attr(r.target, r.attributeName);
      else if (r.type === 'characterData') text(r.target);
      else r.addedNodes.forEach(visit);
    }
  }).observe(document.documentElement, { subtree: true, childList: true, characterData: true, attributes: true, attributeFilter: ATTRS });

  // The translations, as i18n.js takes them in. The original keys stay for tr('... Windows ...').
  let i18n;
  Object.defineProperty(window, 'i18n', {
    configurable: true,
    get: () => i18n,
    set: (value) => {
      const add = value.add;
      value.add = (code, texts) => {
        const all = {};
        for (const [key, out] of Object.entries(texts)) {
          const to = /Windows key/.test(key) ? out : say(out);
          all[key] = to;
          all[say(key)] = to;
        }
        add(code, all);
      };
      i18n = value;
    },
  });
}
