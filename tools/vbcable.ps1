# Puts the official VB-CABLE driver package next to the app, so the Clarus installer
# can install the virtual mic. Used by build-installer.ps1:
#   . "$PSScriptRoot\tools\vbcable.ps1"
#   Get-VbCable
#
# VB-Audio allows the regular VB-CABLE package to be shipped "AS IS" with an app,
# free or sold, as long as people can see it is VB-Audio's donationware
# (https://vb-audio.com/Services/licensing.htm). So:
#   - only the regular VB-CABLE Driver Pack from VB-Audio's own server, never
#     VB-CABLE A+B or C+D
#   - every file exactly as it is in VB-Audio's zip: nothing renamed or changed
#   - the installer and Settings > Virtual mic show VB-Audio's credit
#
# Checks before anything is used:
#   - the setup programs must carry a valid Windows signature
#   - the zip's SHA-256 is written to tools\vbcable-pack.sha256 the first time; after
#     that a zip with a different SHA-256 is refused (delete the file on purpose
#     when VB-Audio releases a new pack and you move to it)
#
# If the download fails, the installer is still built, without VB-CABLE: Clarus then
# shows its "Get VB-CABLE" button, as before.

$script:VbCableUrl = "https://download.vb-audio.com/Download_CABLE/VBCABLE_Driver_Pack46.zip"

function Get-VbCable {
    $root = Split-Path $PSScriptRoot -Parent
    $dest = Join-Path $root "app\src-tauri\vbcable"
    $pinFile = Join-Path $PSScriptRoot "vbcable-pack.sha256"
    $cache = Join-Path $env:TEMP "clarus-vbcable"
    New-Item -ItemType Directory -Force $dest, $cache | Out-Null

    $zip = Join-Path $cache ([IO.Path]::GetFileName($script:VbCableUrl))
    if (-not (Test-Path $zip)) {
        Write-Host "Downloading VB-CABLE from VB-Audio: $script:VbCableUrl"
        try {
            Invoke-WebRequest -Uri $script:VbCableUrl -OutFile $zip -UseBasicParsing
        } catch {
            Remove-Item $zip -ErrorAction SilentlyContinue
            return (Skip-VbCable $dest "the download failed ($($_.Exception.Message))")
        }
    }

    $hash = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLower()
    $pinned = if (Test-Path $pinFile) { (Get-Content $pinFile -Raw).Trim().Split()[0].ToLower() } else { "" }
    if ($pinned -and $pinned -ne $hash) {
        Remove-Item $zip -ErrorAction SilentlyContinue
        return (Skip-VbCable $dest "the zip's SHA-256 ($hash) isn't the one recorded in tools\vbcable-pack.sha256 ($pinned)")
    }

    $tmp = Join-Path $cache "unpacked"
    Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
    Expand-Archive -Path $zip -DestinationPath $tmp -Force
    $setups = Get-ChildItem $tmp -Recurse -Filter "VBCABLE_Setup*.exe"
    if (-not $setups) { return (Skip-VbCable $dest "the zip has no VBCABLE_Setup program") }
    foreach ($s in $setups) {
        $sig = Get-AuthenticodeSignature $s.FullName
        if ($sig.Status -ne 'Valid') {
            return (Skip-VbCable $dest "$($s.Name) has no valid Windows signature ($($sig.Status))")
        }
        Write-Host "  $($s.Name) is signed by: $($sig.SignerCertificate.Subject)"
    }

    if (-not $pinned) {
        "$hash  $([IO.Path]::GetFileName($script:VbCableUrl))" | Set-Content $pinFile -Encoding ascii
        Write-Host "Recorded the VB-CABLE zip's SHA-256 in tools\vbcable-pack.sha256: $hash" -ForegroundColor Green
    }

    # the files exactly as VB-Audio ships them (setup programs, driver files, readme)
    Get-ChildItem $dest -Force | Remove-Item -Recurse -Force
    $top = Get-ChildItem $tmp
    $from = if ($top.Count -eq 1 -and $top[0].PSIsContainer) { $top[0].FullName } else { $tmp }
    Copy-Item (Join-Path $from "*") $dest -Recurse -Force
    "$hash  $([IO.Path]::GetFileName($script:VbCableUrl))" | Set-Content (Join-Path $dest "CLARUS-PACKAGE.sha256") -Encoding ascii
    Write-Host "VB-CABLE: included in the installer (SHA-256 $hash)" -ForegroundColor Green
    return $true
}

function Skip-VbCable([string]$dest, [string]$why) {
    Write-Warning "VB-CABLE is left out of the installer: $why. Clarus still offers its Get VB-CABLE button."
    Get-ChildItem $dest -Force -ErrorAction SilentlyContinue | Remove-Item -Recurse -Force
    # the installer build needs the folder to exist
    "VB-CABLE was not included in this build: $why" | Set-Content (Join-Path $dest "NOT-INCLUDED.txt") -Encoding utf8
    return $false
}
