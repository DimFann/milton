# SPDX-License-Identifier: GPL-3.0-or-later
<#
.SYNOPSIS
Build Milton for Windows. -Publish also builds Linux x64 in WSL and packages both.
.EXAMPLE
.\build.ps1 -Publish -Distribution Ubuntu
#>
param([switch]$Publish, [switch]$Run, [string]$Distribution)

$ErrorActionPreference = 'Stop'
Push-Location $PSScriptRoot
try {
    $version = (Get-Content -LiteralPath VERSION -Raw).Trim()
    $wslArgs = @()
    if ($Distribution) { $wslArgs = @('-d', $Distribution) }
    if ($Publish) {
        $arch = wsl.exe @wslArgs --exec uname -m
        if ($LASTEXITCODE -or $arch -ne 'x86_64') { throw 'Publishing requires an x64 Linux WSL distribution.' }
    }

    & .\build.bat
    if ($LASTEXITCODE) { throw 'Windows build failed.' }
    if ((Get-Item build\Milton.exe).VersionInfo.ProductVersion -ne $version) {
        throw 'The Windows executable does not match VERSION.'
    }

    if ($Publish) {
        # WSL inherits this script's working directory. Use the same build and
        # install rules as native Linux, including the verified dependency licenses.
        wsl.exe @wslArgs --exec bash build-lin.sh -DCMAKE_BUILD_TYPE=Release
        if ($LASTEXITCODE) { throw 'Linux build failed.' }
        cmake --install build\msvc-x64 --config Release --component Milton --prefix publish/windows-x64
        if ($LASTEXITCODE) { throw 'Windows install failed.' }
        wsl.exe @wslArgs --exec cmake --install build --component Milton --prefix publish/linux-x64
        if ($LASTEXITCODE) { throw 'Linux install failed.' }

        $common = @('VERSION', 'LICENSE.txt', 'THIRD_PARTY_NOTICES.txt', 'CREDITS.md',
                    'Carlito.ttf', 'Carlito.LICENSE', 'SDL3.LICENSE', 'imgui.LICENSE', 'milton_icon.ico')
        $winFiles = @('Milton.exe') + $common
        $linuxFiles = @('Milton') + $common
        foreach ($platform in 'windows-x64','linux-x64') {
            $dir = "publish/$platform"
            $files = if ($platform -eq 'windows-x64') { $winFiles } else { $linuxFiles }
            foreach ($file in $files) {
                if (!(Get-Item -LiteralPath "$dir/$file").Length) { throw "Empty file $dir/$file" }
            }
            if ((Get-Content "$dir/VERSION" -Raw).Trim() -ne $version) { throw "Stale $platform version." }
        }

        # Explicit entries prevent leftover files in publish/ from entering a release.
        $base = "publish/Milton-DF-v$version"
        $zip = "$base-win-x64.zip"
        $tar = "$base-linux-x64.tar.gz"
        $paths = $winFiles | ForEach-Object { "publish/windows-x64/$_" }
        Compress-Archive -LiteralPath $paths -DestinationPath $zip -Force
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $archive = [IO.Compression.ZipFile]::OpenRead((Resolve-Path $zip).Path)
        try {
            if (Compare-Object $winFiles $archive.Entries.FullName -CaseSensitive) { throw 'Unexpected Windows ZIP contents.' }
        } finally { $archive.Dispose() }

        # DrvFS may mark every file executable. Set archive modes explicitly.
        wsl.exe @wslArgs --exec grep -aFq "Milton (DF) v$version " publish/linux-x64/Milton
        if ($LASTEXITCODE) { throw 'The Linux executable does not match VERSION.' }
        $raw = "$base-linux-x64.tar"
        wsl.exe @wslArgs --exec tar -cf $raw --owner=0 --group=0 --mode=755 -C publish/linux-x64 Milton
        if ($LASTEXITCODE) { throw 'Linux executable packaging failed.' }
        wsl.exe @wslArgs --exec tar -rf $raw --owner=0 --group=0 --mode=644 -C publish/linux-x64 @common
        if ($LASTEXITCODE) { throw 'Linux resource packaging failed.' }
        wsl.exe @wslArgs --exec gzip -fn $raw
        if ($LASTEXITCODE) { throw 'Linux compression failed.' }
        $entries = wsl.exe @wslArgs --exec tar -tzf $tar
        if ($LASTEXITCODE -or (Compare-Object $linuxFiles $entries -CaseSensitive)) { throw 'Unexpected Linux archive contents.' }
        Write-Host "Built $zip and $tar"
    }

    if ($Run) { Start-Process -FilePath "$PSScriptRoot\build\Milton.exe" }
} finally { Pop-Location }
