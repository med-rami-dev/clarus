// window.clarus: the only way the page talks to the rest of Clarus. It used to come
// from Electron's preload script; with Tauri it is built on Tauri's invoke (call a
// Rust command) and listen (receive an event). The page itself did not change.
(() => {
  const { invoke } = window.__TAURI__.core;
  const { listen } = window.__TAURI__.event;

  // Events sent before their handler is attached would be lost, so ready() waits
  // for every listener first.
  const listening = [];
  const on = (name, handler) => {
    listening.push(listen(name, (event) => handler(event.payload)));
  };
  const fire = (command, args) => { invoke(command, args).catch((err) => console.error(command, err)); };

  window.clarus = {
    ready: async () => { await Promise.all(listening); fire('renderer_ready'); },
    send: (command) => fire('engine_command', { command }),
    restartEngine: () => invoke('engine_restart'),
    openLogs: () => fire('open_folder', { which: 'logs' }),
    onEvent: (handler) => on('engine-event', handler),
    loadSettings: () => invoke('settings_load'),
    saveSettings: (settings) => fire('settings_save', { settings }),
    setMode: (mode) => fire('set_mode', { mode }),
    setTheme: (theme) => fire('set_theme', { theme }),
    setTexts: (texts) => fire('set_texts', { texts }),   // the tray menu and file windows, in the chosen language
    setAccent: (accent) => fire('set_accent', { accent }),
    openCablePage: () => fire('open_link', { name: 'cable' }),
    openLink: (name) => fire('open_link', { name }),
    renameCable: (restore) => invoke('cable_rename', { restore: !!restore }),
    cableBundled: () => invoke('cable_bundled'),
    installCable: () => invoke('cable_install'),
    getStartup: () => invoke('startup_get'),
    setStartup: (enabled) => fire('startup_set', { enabled: !!enabled }),
    setTray: (enabled) => fire('tray_set', { enabled: !!enabled }),
    getVersion: () => invoke('app_version'),
    chooseRecordPath: () => invoke('choose_record_path'),
    savePreview: (kind, data) => invoke('preview_save', { kind, data: Array.from(data) }),   // false when you cancel
    setShortcut: (accelerator) => invoke('shortcut_set', { accelerator: accelerator || '' }),
    onToggleMute: (handler) => on('toggle-mute', () => handler()),
    sendMuteState: (state) => fire('mute_state', { muted: !!(state && state.muted), running: !!(state && state.running) }),
    phoneUsbWatch: (on_, adbPath, iproxyPath) => fire('phone_usb_watch', { on: !!on_, adbPath: adbPath || '', iproxyPath: iproxyPath || '' }),
    onPhoneUsb: (handler) => on('phone-usb', handler),
    pickAdb: () => invoke('pick_adb'),
    pickIproxy: () => invoke('pick_iproxy'),
    installPhoneApp: (serial) => invoke('phone_install_app', { serial: String(serial || '') }),
    updateGet: () => invoke('update_get'),
    updateConfigure: (config) => fire('update_config', { config: config || {} }),
    updateCheck: () => fire('update_check'),
    updateInstall: () => fire('update_install'),
    onUpdate: (handler) => on('update-state', handler),
    onShowUpdates: (handler) => on('show-updates', () => handler()),
    // AI voices: the RVC voice files you add (voices.rs)
    voices: {
      list: () => invoke('voices_list'),
      add: () => invoke('voices_add'),
      remove: (name) => invoke('voices_remove', { name: String(name || '') }),
      paths: (name) => invoke('voices_paths', { name: String(name || '') }),
    },
    // Live AI: translated captions and voice commands (ai.rs, models.rs)
    ai: {
      hardware: () => invoke('ai_hardware'),
      warnings: (whisper, translator, gpu) => invoke('ai_warnings', { whisper, translator, gpu: !!gpu }),
      languages: () => invoke('ai_languages'),
      engineReady: () => fire('ai_engine_ready'),
      models: () => invoke('models_list'),
      download: (id) => fire('model_download', { id }),
      cancel: (id) => fire('model_cancel', { id }),
      remove: (id) => invoke('model_delete', { id }),
      captionsStart: (cfg) => invoke('captions_start', { cfg }),
      captionsStop: (keepTranslator) => fire('captions_stop', { keepTranslator: !!keepTranslator }),
      captionsSkip: (game, own) => fire('captions_skip', { game: !!game, own: String(own || '') }),
      overlay: (look) => invoke('captions_overlay', { look }),
      testLine: (look) => invoke('captions_test_line', { look }),
      wakeStart: (cfg) => invoke('wake_start', { cfg }),
      wakeStop: () => fire('wake_stop'),
      wakeAction: (action) => fire('wake_action', { action }),
      hasVoice: () => invoke('wake_has_voice'),
      commands: () => invoke('commands_load'),
      openCommands: () => fire('commands_open'),
      sounds: () => invoke('sounds_list'),
      notePath: (kind) => invoke('notes_path', { kind: kind || 'note' }),
      openFolder: (which) => fire('open_folder', { which }),
      pickProgram: () => invoke('program_pick'),
      openProgram: (path) => invoke('program_open', { path }),
      media: (what, player) => invoke('media_control', { what, player: String(player || '') }),
      onEvent: (handler) => on('ai-event', handler),
      onCaption: (handler) => on('caption', handler),
      onProgress: (handler) => on('model-progress', handler),
      onOverlayReady: (handler) => on('overlay-ready', () => handler()),
    },
  };
})();
