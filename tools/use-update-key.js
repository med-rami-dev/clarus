// Puts your public update key into tauri.conf.json and turns on the update files
// (the .sig next to the installer), the same change the GitHub workflow makes.
// Used by release-local.ps1, which puts the file back the way it was afterwards,
// so this change is never committed.
// Reads CLARUS_PUBKEY (the text of clarus.key.pub) and CLARUS_RELEASES_REPO.
const fs = require('fs');
const path = require('path');

const pubkey = (process.env.CLARUS_PUBKEY || '').trim();
const repo = (process.env.CLARUS_RELEASES_REPO || '').trim();
if (!pubkey || !repo) {
  console.error('CLARUS_PUBKEY and CLARUS_RELEASES_REPO must be set.');
  process.exit(1);
}
const f = path.join(__dirname, '..', 'app', 'src-tauri', 'tauri.conf.json');
const c = JSON.parse(fs.readFileSync(f, 'utf8'));
c.plugins.updater.pubkey = pubkey;
c.plugins.updater.endpoints = [`https://github.com/${repo}/releases/latest/download/clarus-feed.json`];
c.bundle.createUpdaterArtifacts = true;
fs.writeFileSync(f, JSON.stringify(c, null, 2) + '\n');
console.log(`Update key set; updates come from ${repo}.`);
