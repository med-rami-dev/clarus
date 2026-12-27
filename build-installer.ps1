# Builds Clarus and makes the Windows installer (Clarus_<version>_x64-setup.exe).
# Run from the project folder:
#   powershell -ExecutionPolicy Bypass -File build-installer.ps1
# Needs: Visual Studio 2022 Build Tools (Desktop development with C++), CMake, Git,
# Node.js 20+ and Rust (https://rustup.rs, the default "stable-msvc" toolchain).
#
# Releases are normally built by GitHub (see "Releasing" in README.md). A local build
# has no update signature unless TAURI_SIGNING_PRIVATE_KEY is set, which is fine for
# trying it out.
$ErrorActionPreference = 'Stop'

# Speech on the graphics card needs the Vulkan SDK. Asked first, so the question
# doesn't wait halfway through a long build. tools\vulkan-sdk.ps1 also finds an
# SDK installed after this window was opened, and offers to install it with winget.
. "$PSScriptRoot\tools\vulkan-sdk.ps1"
$script:haveVulkan = Use-VulkanSdk

# The High quality denoiser (DeepFilterNet) is built here with Visual Studio's own
# compiler, so it runs at full speed on this PC. The engine build copies it next to
# clarus_engine.exe. If this build fails, the copy that ships in the source is used.
Push-Location "$PSScriptRoot\engine\thirdparty\deepfilternet\clarus_df"
$dfTarget = Join-Path $env:SystemDrive "\cdf"
$env:CARGO_TARGET_DIR = $dfTarget
# Keeps your Windows user folder out of the DLL, which is committed. This replaces the
# flags in .cargo\config.toml, so the static runtime is repeated here.
$env:CARGO_ENCODED_RUSTFLAGS = @("-C", "target-feature=+crt-static", "--remap-path-prefix=$env:USERPROFILE=~") -join [char]0x1f
cargo build --release
$dfExit = $LASTEXITCODE
Remove-Item Env:\CARGO_TARGET_DIR
Remove-Item Env:\CARGO_ENCODED_RUSTFLAGS
if ($dfExit -eq 0 -and (Test-Path "$dfTarget\release\clarus_df.dll")) {
    Copy-Item "$dfTarget\release\clarus_df.dll" "..\bin\clarus_df.dll" -Force
} else {
    Write-Warning "The High quality denoiser did not build; using the copy that ships with the source."
}
Pop-Location

Push-Location "$PSScriptRoot\engine"
cmake -B build
if ($LASTEXITCODE -ne 0) { throw "CMake configure failed" }
cmake --build build --config Release
if ($LASTEXITCODE -ne 0) { throw "Engine build failed" }

# Live AI: a second copy of the speech helper for CPUs without AVX2, and the light translator
cmake -B build-ai-compat -DCLARUS_AI_LEVEL=compat
if ($LASTEXITCODE -ne 0) { throw "CMake configure (compatible AI helper) failed" }
cmake --build build-ai-compat --config Release --target clarus_ai
if ($LASTEXITCODE -ne 0) { throw "Compatible AI helper build failed" }

# Speech on the graphics card: built only when the Vulkan SDK is installed
# (https://vulkan.lunarg.com/sdk/home). Then the installer carries it and Clarus
# needs no download for it. Without the SDK this is skipped; Clarus then downloads
# clarus-ai-vulkan-win-x64.zip from its GitHub release, or runs speech on the CPU.
$script:gpuHelper = $false
if ($script:haveVulkan) {
    # Built in a short folder (C:\cav): ggml's Vulkan shader tool makes folders so
    # deep that inside a Desktop folder they pass Windows' 260-character path limit
    # (MSB6003 "Could not find a part of the path"). The result is copied back to
    # engine\build-ai-vulkan, where the app build looks for it.
    $vkBuild = Join-Path $env:SystemDrive "\cav"
    $vkSrc = (Get-Location).Path
    cmake -S $vkSrc -B $vkBuild -DCLARUS_AI_LEVEL=vulkan
    if ($LASTEXITCODE -ne 0) {
        # left over from another copy of the source, or from before the SDK was there: start fresh
        Remove-Item -Recurse -Force $vkBuild -ErrorAction SilentlyContinue
        cmake -S $vkSrc -B $vkBuild -DCLARUS_AI_LEVEL=vulkan
    }
    if ($LASTEXITCODE -eq 0) { cmake --build $vkBuild --config Release --target clarus_ai }
    $vkExe = $null
    if ($LASTEXITCODE -eq 0) {
        $vkExe = Get-ChildItem $vkBuild -Recurse -Filter "clarus_ai_vulkan.exe" -ErrorAction SilentlyContinue | Select-Object -First 1
    }
    if ($vkExe) {
        New-Item -ItemType Directory -Force "build-ai-vulkan\Release" | Out-Null
        Copy-Item $vkExe.FullName "build-ai-vulkan\Release\clarus_ai_vulkan.exe" -Force
        $script:gpuHelper = $true
    } else {
        Write-Warning "The graphics card speech helper did not build; Clarus still works, with speech on the CPU. The lines above say why."
    }
} else {
    Write-Host "Skipping the graphics card speech helper: no Vulkan SDK."
}
Pop-Location

# CTranslate2's build makes very deep folders, which break Windows' 260-character
# path limit inside a Desktop folder. So Rust builds it in a short folder, and the
# result is copied back to where the app build looks for it.
Push-Location "$PSScriptRoot\tools\clarus_mt"
$mtTarget = Join-Path $env:SystemDrive "\cmt"
$env:CARGO_TARGET_DIR = $mtTarget
cargo build --release
$mtExit = $LASTEXITCODE
Remove-Item Env:\CARGO_TARGET_DIR
if ($mtExit -ne 0) { throw "Translator build failed" }
New-Item -ItemType Directory -Force "target\release" | Out-Null
Copy-Item "$mtTarget\release\clarus_mt.exe" "target\release\clarus_mt.exe" -Force
Pop-Location

# The official VB-CABLE package for the virtual mic, installed by the Clarus installer
# (tools\vbcable.ps1 downloads it from VB-Audio and checks it)
. "$PSScriptRoot\tools\vbcable.ps1"
$script:vbCable = Get-VbCable

Push-Location "$PSScriptRoot\app"
npm install
if ($LASTEXITCODE -ne 0) { throw "npm install failed" }
npm run dist
if ($LASTEXITCODE -ne 0) { throw "Installer build failed" }
Pop-Location

$out = "$PSScriptRoot\app\src-tauri\target\release\bundle\nsis"
Write-Host ""
Write-Host "Done. The installer is in $out" -ForegroundColor Green
Get-ChildItem "$out\*.exe" | ForEach-Object { Write-Host "  $($_.FullName)" }
if ($script:vbCable) {
    Write-Host "VB-CABLE: included; the installer offers to install it when it's missing." -ForegroundColor Green
} else {
    Write-Host "VB-CABLE: not included; Clarus shows its Get VB-CABLE button instead." -ForegroundColor Yellow
}
if ($script:gpuHelper) {
    Write-Host "Graphics card speech helper: included, so Large v3 Turbo runs on the graphics card." -ForegroundColor Green
} else {
    Write-Host "Graphics card speech helper: not included, so captions run Whisper on the CPU." -ForegroundColor Yellow
}
