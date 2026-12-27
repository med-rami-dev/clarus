# Updates and releases

How installed copies update themselves, and how to publish a new version.

## How updates work

The code, the releases and the website all live in `med-rami-dev/clarus`. The
installed Clarus updates itself and downloads its extras (the graphics card speech
helper) from its releases. That name is set in one place, `RELEASES_REPO` in
`app/src-tauri/src/models.rs`; the release workflow reads it from there and
also writes it into the updater address in `tauri.conf.json`. The releases repo
has to be public, because installed copies download from it without signing
in. Every update is signed with your update key, and Clarus
deletes a download whose signature doesn't match, so nobody else can push an
update to your users.

- Clarus looks for a new version 20 seconds after it opens and then every 4
  hours, and downloads it quietly in the background.
- It **never restarts by itself**. When the download is done, an **Update
  ready** button shows in the top bar and in the tray menu. Settings >
  Updates shows the version and what's new, and **Update now** installs it.
  While the mic is live, Update now asks once more first, because the restart
  stops the mic and the sound Clarus moves for a few seconds.
- With **Install when I quit Clarus** on (the default), a downloaded update
  installs when you quit Clarus from the tray, and Clarus doesn't open again on
  its own.
- **Check for updates automatically** can be switched off; **Check for
  updates** in Settings still works.

## Releasing

Once, before your first release:

1. Make your update key on your own PC (skip if you already have one):
   `npx tauri signer generate -w %USERPROFILE%\.tauri\clarus.key` (run it in
   `app`). Pick a password. It writes `clarus.key` (private) and `clarus.key.pub`
   (public).
2. In this repo, open Settings > Secrets and variables > Actions:
   - secret `TAURI_SIGNING_PRIVATE_KEY`: the whole text of `clarus.key`
   - secret `TAURI_SIGNING_PRIVATE_KEY_PASSWORD`: its password
   - variable (Variables tab) `TAURI_UPDATER_PUBKEY`: the whole text of `clarus.key.pub`
   - secret `OLD_RELEASES_TOKEN`: a fine-grained token with Contents: Read and write on
     `clarus-releases` only (see "Clarus 1.0.0 and 1.0.1" below)
3. Keep `clarus.key` and its password somewhere safe besides your PC. If you
   lose them, copies already installed can never update again and people have
   to reinstall by hand. Never commit the key or put it in a zip.

Each release:

1. Set the same version in `app/src-tauri/tauri.conf.json`,
   `app/src-tauri/Cargo.toml` and `app/package.json`.
2. Commit, then push a tag with that number:
   `git tag v1.0.0 && git push origin v1.0.0`.
3. The workflow builds and signs the installer and
   publishes the release with:
   - `Clarus_<version>_x64-setup.exe`, the installer people download
   - `clarus-feed.json` and the `.sig` file, which installed Clarus reads to update
   - `clarus-ai-vulkan-win-x64.zip`, the graphics card speech helper that
     Clarus downloads when someone turns the graphics card on

**Clarus 1.0.0 and 1.0.1** look for updates in the older `med-rami-dev/clarus-releases`
repo. So each release also replaces `clarus-feed.json` in that repo's latest release; it
points those copies to the installer here. Keep that repo public, and don't publish new
releases in it.

An installed Clarus only takes a version higher than its own.

Clarus started again at 1.0.0 twice: after 1.7.33 and after 1.1.1. Copies from
before the last restart (1.7.x, and the first 1.0.0 to 1.1.1) won't update to the
new 1.0.0: uninstall them and install it by hand once. Each restart uses a new
update file name: 1.7.x read `latest.json`, the first 1.0.0 to 1.1.1 read
`clarus-update.json`, and Clarus now reads `clarus-feed.json`. Older releases
don't have that file, so they can never be offered to a new
install as an "update". When a release has no `clarus-feed.json`, Clarus just
says it's up to date.

Only the release marked "Latest" on GitHub is checked. Publish every Clarus
release with "Set as the latest release" ticked, and any other release (such as
`ai-voices`, the ready AI voices) with it unticked, or update checks find no
`clarus-feed.json` and stop offering updates.

## Releasing from your PC (no GitHub Actions)

If GitHub Actions can't run (for example, the account's billing is locked), build
and sign the release on your own PC instead. You need the update key from step 1
above (`%USERPROFILE%\.tauri\clarus.key` and `clarus.key.pub`); the token and the
repo secrets aren't used.

1. Set the same version in `app/src-tauri/tauri.conf.json`,
   `app/src-tauri/Cargo.toml` and `app/package.json`. It must be higher than the
   version people have installed.
2. In the project folder run
   `powershell -ExecutionPolicy Bypass -File release-local.ps1`.
   It asks for the key's password and a line on what's new, builds the signed
   installer, and puts every file the release needs in `release\v<version>`.
   `tauri.conf.json` is put back afterwards, so git shows no change.
3. If the GitHub CLI (`gh`) is installed and signed in, the script offers to
   publish the release for you. Otherwise open
   `https://github.com/med-rami-dev/clarus/releases/new`, make the tag
   `v<version>`, drag in every file from `release\v<version>`, and press
   **Publish release**. Then replace `clarus-feed.json` in the latest release of
   `clarus-releases` with the new one.

The first copy built with your key has to be installed by hand once (a copy built
without the key can't check signatures). After that, every release you publish
this way reaches installed copies as an update. You can switch the workflow off
in the code repo (Actions > Build (Windows) > ... > Disable workflow) so pushes
stop starting runs that fail.

A build without the key (a fork, a pull request, or `build-installer.ps1` without
`TAURI_SIGNING_PRIVATE_KEY` set) still works, but cannot update itself.

The Clarus that is running from the source folder (`npm run dev`,
`build-windows.ps1`) does not update itself.
