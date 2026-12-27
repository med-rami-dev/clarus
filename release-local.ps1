# Builds a signed Clarus release on your own PC and gets it ready for
# GitHub, so installed copies of Clarus can update to it. Use this
# instead of the GitHub workflow (it needs no GitHub Actions).
#
# Run from the project folder:
#   powershell -ExecutionPolicy Bypass -File release-local.ps1
#
# Needs everything build-installer.ps1 needs, plus your update key at
# %USERPROFILE%\.tauri\clarus.key and clarus.key.pub (or pass -KeyFile).
# Optional: the GitHub CLI (gh), signed in, to publish the release for you.
#
# What it does:
#   1. Checks the version is the same in tauri.conf.json, Cargo.toml and package.json.
#   2. Asks for the key's password and what's new in this version.
#   3. Puts your public key into tauri.conf.json for this build only (the file is
#      put back afterwards, so nothing changes in git) and runs build-installer.ps1.
#   4. Collects everything the release needs in release\v<version>:
#      the installer, its .sig, clarus-feed.json and, if the Vulkan SDK is
#      installed, clarus-ai-vulkan-win-x64.zip.
#   5. Publishes the release with gh if you say yes, or tells you how to upload it.
#   6. Puts clarus-feed.json in the old clarus-releases repo too: Clarus 1.0.0 and
#      1.0.1 only look for updates there.
param(
    [string]$Notes = "",
    [string]$KeyFile = "$env:USERPROFILE\.tauri\clarus.key",
    [switch]$NoPublish
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$confPath = Join-Path $root "app\src-tauri\tauri.conf.json"

# ---- 1. Version ----
$version = (Get-Content $confPath -Raw | ConvertFrom-Json).version
$cargoMatch = Select-String -Path (Join-Path $root "app\src-tauri\Cargo.toml") -Pattern '^version\s*=\s*"([^"]+)"' | Select-Object -First 1
$cargoVersion = $cargoMatch.Matches[0].Groups[1].Value
$pkgVersion = (Get-Content (Join-Path $root "app\package.json") -Raw | ConvertFrom-Json).version
if ($cargoVersion -ne $version -or $pkgVersion -ne $version) {
    throw "The version differs: tauri.conf.json $version, Cargo.toml $cargoVersion, package.json $pkgVersion. Set the same number in all three."
}

$repoMatch = Select-String -Path (Join-Path $root "app\src-tauri\src\models.rs") -Pattern 'pub const RELEASES_REPO: &str = "([^"]+)";' | Select-Object -First 1
if (-not $repoMatch) { throw "RELEASES_REPO not found in app\src-tauri\src\models.rs" }
$repo = $repoMatch.Matches[0].Groups[1].Value
$oldRepo = "med-rami-dev/clarus-releases"   # where Clarus 1.0.0 and 1.0.1 look for updates
$tag = "v$version"
Write-Host "Building Clarus $version for $repo (release $tag)" -ForegroundColor Cyan

# ---- 2. Key, password, notes ----
$pubFile = "$KeyFile.pub"
if (-not (Test-Path $KeyFile)) { throw "Update key not found: $KeyFile (see Releasing in README.md, or pass -KeyFile)" }
if (-not (Test-Path $pubFile)) { throw "Public key not found: $pubFile" }

$passwordFromUs = $false
if (-not $env:TAURI_SIGNING_PRIVATE_KEY_PASSWORD) {
    $secure = Read-Host "Password for your update key" -AsSecureString
    $bstr = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($secure)
    try { $env:TAURI_SIGNING_PRIVATE_KEY_PASSWORD = [Runtime.InteropServices.Marshal]::PtrToStringBSTR($bstr) }
    finally { [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($bstr) }
    $passwordFromUs = $true
}
if (-not $Notes) {
    $Notes = Read-Host "What's new in $version (one line, shown in Settings > Updates; Enter to skip)"
}
if (-not $Notes) { $Notes = "Clarus $version" }

# ---- 3. Build with the key ----
$env:TAURI_SIGNING_PRIVATE_KEY = (Get-Content $KeyFile -Raw).Trim()
$env:CLARUS_PUBKEY = (Get-Content $pubFile -Raw).Trim()
$env:CLARUS_RELEASES_REPO = $repo
$backup = "$confPath.release-backup"
Copy-Item $confPath $backup -Force
$start = Get-Date
try {
    node (Join-Path $root "tools\use-update-key.js")
    if ($LASTEXITCODE -ne 0) { throw "Could not set the update key in tauri.conf.json" }
    & (Join-Path $root "build-installer.ps1")
}
finally {
    Copy-Item $backup $confPath -Force
    Remove-Item $backup -Force
    Remove-Item Env:\TAURI_SIGNING_PRIVATE_KEY -ErrorAction SilentlyContinue
    Remove-Item Env:\CLARUS_PUBKEY -ErrorAction SilentlyContinue
    Remove-Item Env:\CLARUS_RELEASES_REPO -ErrorAction SilentlyContinue
    if ($passwordFromUs) { Remove-Item Env:\TAURI_SIGNING_PRIVATE_KEY_PASSWORD -ErrorAction SilentlyContinue }
}

# ---- 4. Collect the release files ----
$nsis = Join-Path $root "app\src-tauri\target\release\bundle\nsis"
$setup = Join-Path $nsis "Clarus_${version}_x64-setup.exe"
$sig = "$setup.sig"
if (-not (Test-Path $setup)) { throw "Installer not found: $setup" }
if (-not (Test-Path $sig)) { throw "No update signature ($sig). Check the key's password and that clarus.key is the right file." }
if ((Get-Item $sig).LastWriteTime -lt $start) { throw "The .sig is from an older build, not this one. Delete $nsis and run this again." }

$out = Join-Path $root "release\$tag"
if (Test-Path $out) { Remove-Item $out -Recurse -Force }
New-Item -ItemType Directory -Force $out | Out-Null
Copy-Item $setup $out
Copy-Item $sig $out
node (Join-Path $root "tools\release-files.js") $setup $sig $repo $out $Notes
if ($LASTEXITCODE -ne 0) { throw "Could not write clarus-feed.json" }

# The graphics card speech helper, for copies whose installer didn't carry it.
if ($env:VULKAN_SDK) {
    # build-installer.ps1 builds it in C:\cav (short paths) and copies it here
    $vk = Get-Item (Join-Path $root "engine\build-ai-vulkan\Release\clarus_ai_vulkan.exe") -ErrorAction SilentlyContinue
    if ($vk) {
        Compress-Archive -Path $vk.FullName -DestinationPath (Join-Path $out "clarus-ai-vulkan-win-x64.zip") -Force
    } else {
        Write-Warning "The graphics card speech helper wasn't built, so clarus-ai-vulkan-win-x64.zip is left out."
    }
} else {
    Write-Host "No Vulkan SDK: clarus-ai-vulkan-win-x64.zip is left out (optional)."
}

$files = Get-ChildItem $out | ForEach-Object { $_.FullName }
Write-Host ""
Write-Host "Release files are ready in $out" -ForegroundColor Green
Get-ChildItem $out | ForEach-Object { Write-Host "  $($_.Name)" }

# ---- 5. Publish ----
function Show-WebSteps {
    Write-Host ""
    Write-Host "To publish it on the GitHub website:" -ForegroundColor Cyan
    Write-Host "  1. Open https://github.com/$repo/releases/new"
    Write-Host "  2. Choose a tag: type $tag and pick 'Create new tag'. Title: Clarus $tag"
    Write-Host "  3. Drag in every file from $out"
    Write-Host "  4. Leave 'Set as the latest release' ticked and press Publish release."
    Write-Host "  5. Open https://github.com/$oldRepo/releases/latest, press Edit, and replace its"
    Write-Host "     clarus-feed.json with the new one, so Clarus 1.0.0 and 1.0.1 update too."
}

if ($NoPublish) { Show-WebSteps; exit 0 }
$gh = Get-Command gh -ErrorAction SilentlyContinue
if (-not $gh) { Write-Host "GitHub CLI (gh) not found."; Show-WebSteps; exit 0 }

$ErrorActionPreference = 'Continue'
& gh auth status 2>$null | Out-Null
if ($LASTEXITCODE -ne 0) { Write-Host "gh isn't signed in (run: gh auth login)."; Show-WebSteps; exit 0 }

$answer = Read-Host "Publish $tag to $repo now? Anyone can download it once it's published. (y/n)"
if ($answer -notmatch '^[Yy]') { Show-WebSteps; exit 0 }

& gh release view $tag --repo $repo 2>$null | Out-Null
if ($LASTEXITCODE -eq 0) {
    Write-Host "Release $tag already exists; replacing its files."
    & gh release upload $tag @files --clobber --repo $repo
} else {
    & gh release create $tag @files --repo $repo --title "Clarus $tag" --notes $Notes --target main --latest
}
if ($LASTEXITCODE -ne 0) { Write-Warning "Publishing failed; you can upload the files by hand."; Show-WebSteps; exit 1 }
Write-Host "Published: https://github.com/$repo/releases/tag/$tag" -ForegroundColor Green

# ---- 6. Tell Clarus 1.0.0 and 1.0.1 ----
$oldTag = & gh release view --repo $oldRepo --json tagName --jq .tagName
if ($LASTEXITCODE -eq 0 -and $oldTag) {
    & gh release upload $oldTag (Join-Path $out "clarus-feed.json") --clobber --repo $oldRepo
}
if ($LASTEXITCODE -ne 0 -or -not $oldTag) {
    Write-Warning "Could not update clarus-feed.json in $oldRepo, so Clarus 1.0.0 and 1.0.1 won't see this version. Run this script again, or replace the file by hand in its latest release."
    exit 1
}
Write-Host "Clarus 1.0.0 and 1.0.1 will update to it too." -ForegroundColor Green
