// Finds the compiled engine under ../engine/build and copies it to ./engine-bin
const fs = require('fs');
const path = require('path');

const buildDir = path.join(__dirname, '..', '..', 'engine', 'build');
const names = ['clarus_engine.exe', 'clarus_engine'];

function find(dir) {
  if (!fs.existsSync(dir)) return null;
  for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
    const full = path.join(dir, entry.name);
    if (entry.isDirectory()) {
      const hit = find(full);
      if (hit) return hit;
    } else if (names.includes(entry.name)) {
      return full;
    }
  }
  return null;
}

const engine = find(buildDir);
const exe = (n) => (process.platform === 'win32' ? `${n}.exe` : n);
if (!engine) {
  console.error('Engine not found. Build it first (see docs/DEVELOPMENT.md).');
  process.exit(1);
}

const outDir = path.join(__dirname, '..', 'engine-bin');
fs.mkdirSync(outDir, { recursive: true });
fs.copyFileSync(engine, path.join(outDir, path.basename(engine)));
console.log('Copied', engine, '->', outDir);

// DeepFilterNet ("High quality" noise removal) is a library the engine loads at
// run time. CMake puts it next to the engine; copy it from there, or from the
// ready-built one in engine/thirdparty/deepfilternet/bin.
const dfName = process.platform === 'win32' ? 'clarus_df.dll' : 'libclarus_df.so';
const dfCandidates = [
  path.join(path.dirname(engine), dfName),
  path.join(__dirname, '..', '..', 'engine', 'thirdparty', 'deepfilternet', 'bin', dfName),
];
const df = dfCandidates.find((p) => fs.existsSync(p));
if (df) {
  fs.copyFileSync(df, path.join(outDir, dfName));
  console.log('Copied', df, '->', outDir);
} else {
  console.warn(`${dfName} not found, "High quality" noise removal will not be available.`);
}

// The AI voices engine (rvc-native, MIT) is another library the engine loads at run
// time. A ready-built clarus_rvc.dll is in engine/thirdparty/rvc-native/bin; on Linux
// build-so.sh there makes libclarus_rvc.so.
{
  const rvcName = process.platform === 'win32' ? 'clarus_rvc.dll' : 'libclarus_rvc.so';
  const rvcCandidates = [
    path.join(path.dirname(engine), rvcName),
    path.join(__dirname, '..', '..', 'engine', 'thirdparty', 'rvc-native', 'bin', rvcName),
  ];
  const rvc = rvcCandidates.find((p) => fs.existsSync(p));
  if (rvc) {
    fs.copyFileSync(rvc, path.join(outDir, rvcName));
    console.log('Copied', rvc, '->', outDir);
  } else {
    console.warn(`${rvcName} not found, AI voices will not be available.`);
  }
}

// The Clarus Mic phone app goes next to the engine. The engine serves it to the
// phone's browser, and the USB card can install it.
const apk = path.join(__dirname, '..', '..', 'phone-app', 'clarus-mic.apk');
if (fs.existsSync(apk)) {
  const apkDir = path.join(outDir, 'phone-app');
  fs.mkdirSync(apkDir, { recursive: true });
  fs.copyFileSync(apk, path.join(apkDir, 'clarus-mic.apk'));
  console.log('Copied', apk, '->', apkDir);
} else {
  console.warn('phone-app/clarus-mic.apk not found, the Phone mic page will have no app to offer.');
}

// Live captions and voice commands: the AI helper (two builds: AVX2 for most PCs,
// and a compatible one for CPUs without AVX2), the light translator, and the
// "Clarus" wake word with the default command list. The bigger models download
// the first time they are used, so they are not here.
const engineRoot = path.join(__dirname, '..', '..', 'engine');
for (const name of ['clarus_ai', 'clarus_ai_compat']) {
  const hit = ['build', 'build-ai-compat'].map((d) => find2(path.join(engineRoot, d), exe(name))).find(Boolean);
  if (hit) {
    fs.copyFileSync(hit, path.join(outDir, exe(name)));
    console.log('Copied', hit, '->', outDir);
  } else {
    console.warn(`${exe(name)} not found, live captions and voice commands will not work on ${name === 'clarus_ai' ? 'most PCs' : 'CPUs without AVX2'}.`);
  }
}
// Optional: the graphics card speech helper, if build-ai-vulkan was built (needs the
// Vulkan SDK). With it the installer needs no download for speech on the GPU.
{
  // build-installer.ps1 builds it in C:\cav (short paths) and copies it to build-ai-vulkan\Release
  const direct = path.join(engineRoot, 'build-ai-vulkan', 'Release', exe('clarus_ai_vulkan'));
  const vk = fs.existsSync(direct) ? direct : find2(path.join(engineRoot, 'build-ai-vulkan'), exe('clarus_ai_vulkan'));
  const dest = path.join(outDir, exe('clarus_ai_vulkan'));
  if (vk) {
    fs.copyFileSync(vk, dest);
    console.log('Copied', vk, '->', outDir);
  } else if (fs.existsSync(dest)) {
    fs.rmSync(dest); // an old copy from an earlier build
  }
}
const mt = path.join(__dirname, '..', '..', 'tools', 'clarus_mt', 'target', 'release', exe('clarus_mt'));
if (fs.existsSync(mt)) {
  fs.copyFileSync(mt, path.join(outDir, exe('clarus_mt')));
  console.log('Copied', mt, '->', outDir);
} else {
  console.warn(`${exe('clarus_mt')} not found (cargo build --release in tools/clarus_mt), the light translator will not work.`);
}
const wwSrc = path.join(__dirname, '..', '..', 'engine', 'models', 'wakeword');
const wwDir = path.join(outDir, 'wakeword');
fs.mkdirSync(wwDir, { recursive: true });
for (const f of ['oww_base.bin', 'clarus_ww.bin', 'commands.json']) {
  fs.copyFileSync(path.join(wwSrc, f), path.join(wwDir, f));
}
console.log('Copied the wake word ->', wwDir);

function find2(dir, file) {
  if (!fs.existsSync(dir)) return null;
  for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
    const full = path.join(dir, entry.name);
    if (entry.isDirectory()) {
      const hit = find2(full, file);
      if (hit) return hit;
    } else if (entry.name === file) {
      return full;
    }
  }
  return null;
}
