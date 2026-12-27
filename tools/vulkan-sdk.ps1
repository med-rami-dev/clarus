# Finds the Vulkan SDK for the graphics card speech helper (Whisper on the GPU),
# and offers to install it when it's missing. Used by build-installer.ps1,
# build-windows.ps1 and release-local.ps1:
#   . "$PSScriptRoot\tools\vulkan-sdk.ps1"
#   Use-VulkanSdk
# Afterwards $env:VULKAN_SDK is set if the SDK is there.
#
# Why this exists: installing the SDK sets VULKAN_SDK for new windows only, so a
# PowerShell window that was already open still didn't see it and the helper was
# skipped without much notice. This looks in the registry and in C:\VulkanSDK too.
#
# Set CLARUS_NO_VULKAN_PROMPT=1 to skip the question (for unattended builds).

function Test-VulkanSdk([string]$dir) {
    if (-not $dir) { return $false }
    return (Test-Path (Join-Path $dir "Bin\glslc.exe")) -and (Test-Path (Join-Path $dir "Include\vulkan\vulkan.h"))
}

function Find-VulkanSdk {
    if (Test-VulkanSdk $env:VULKAN_SDK) { return $env:VULKAN_SDK }
    foreach ($scope in 'Machine', 'User') {
        $v = [Environment]::GetEnvironmentVariable('VULKAN_SDK', $scope)
        if (Test-VulkanSdk $v) { return $v }
    }
    $root = Join-Path $env:SystemDrive "VulkanSDK"
    if (Test-Path $root) {
        # newest version first (folders are named like 1.4.335.0)
        $found = Get-ChildItem $root -Directory -ErrorAction SilentlyContinue |
            Sort-Object { try { [version]$_.Name } catch { [version]'0.0' } } -Descending |
            Where-Object { Test-VulkanSdk $_.FullName } | Select-Object -First 1
        if ($found) { return $found.FullName }
    }
    return $null
}

function Use-VulkanSdk {
    $sdk = Find-VulkanSdk
    if (-not $sdk -and -not $env:CLARUS_NO_VULKAN_PROMPT) {
        Write-Host ""
        Write-Host "The Vulkan SDK isn't installed." -ForegroundColor Yellow
        Write-Host "Without it, captions run Whisper on the CPU: Large v3 Turbo is replaced by Whisper Small and lines come late."
        Write-Host "With it, this build adds the graphics card speech helper, so Turbo runs on your graphics card."
        $winget = Get-Command winget -ErrorAction SilentlyContinue
        if ($winget) {
            $answer = Read-Host "Install the Vulkan SDK now with winget (free, from LunarG)? [y/N]"
            if ($answer -match '^(y|yes)$') {
                # winget shows the SDK's licence and asks you to agree itself
                & winget install --exact --id KhronosGroup.VulkanSDK | Out-Host
                $sdk = Find-VulkanSdk
                if (-not $sdk) {
                    Write-Warning "The Vulkan SDK still wasn't found. Close this window, open a new one and run the script again."
                }
            }
        } else {
            Write-Host "Get it from https://vulkan.lunarg.com/sdk/home (Windows installer), then run this script again in a new window."
        }
    }
    if ($sdk) {
        $env:VULKAN_SDK = $sdk
        if (-not ($env:Path -split ';' | Where-Object { $_ -eq (Join-Path $sdk 'Bin') })) {
            $env:Path = (Join-Path $sdk 'Bin') + ';' + $env:Path
        }
        Write-Host "Vulkan SDK: $sdk" -ForegroundColor Green
    }
    return [bool]$sdk
}
