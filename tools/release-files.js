// Writes clarus-feed.json (what installed Clarus reads to update itself)
// for a release built on your own PC.
// Used by release-local.ps1. Usage:
//   node tools/release-files.js <setup.exe> <setup.exe.sig> <releases repo> <out folder> [notes]
// The files are written without a byte order mark, so the updater can read them.
const fs = require('fs');
const path = require('path');

const [setup, sigFile, repo, outDir, notes] = process.argv.slice(2);
if (!setup || !sigFile || !repo || !outDir) {
  console.error('Usage: node release-files.js <setup.exe> <setup.exe.sig> <owner/repo> <out folder> [notes]');
  process.exit(1);
}
for (const f of [setup, sigFile]) {
  if (!fs.existsSync(f)) { console.error(`Not found: ${f}`); process.exit(1); }
}

const conf = JSON.parse(fs.readFileSync(path.join(__dirname, '..', 'app', 'src-tauri', 'tauri.conf.json'), 'utf8'));
const version = conf.version;
// GitHub stores release files with spaces turned into dots
const name = path.basename(setup).replace(/ /g, '.');
const url = `https://github.com/${repo}/releases/download/v${version}/${name}`;
const signature = fs.readFileSync(sigFile, 'utf8').trim();
const now = new Date();
const pubDate = now.toISOString().replace(/\.\d{3}Z$/, 'Z');

const entry = { signature, url };
const latestJson = {
  version,
  notes: notes || `Clarus ${version}`,
  pub_date: pubDate,
  platforms: {
    'windows-x86_64': entry,
    'windows-x86_64-nsis': entry,
  },
};
fs.mkdirSync(outDir, { recursive: true });
// Clarus reads clarus-feed.json (see FEED_FILE in updater.rs). The older names, latest.json
// (1.7.x) and clarus-update.json (the first 1.0.0 to 1.1.1), are no longer written: Clarus
// started again at 1.0.0, and those copies can't update to a lower number.
fs.writeFileSync(path.join(outDir, 'clarus-feed.json'), JSON.stringify(latestJson, null, 2) + '\n', 'utf8');

console.log(`Wrote clarus-feed.json for ${version} (${name})`);
