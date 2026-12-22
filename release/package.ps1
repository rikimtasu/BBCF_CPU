[CmdletBinding()]
param([string]$OutputDirectory = $PSScriptRoot)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem

$root = Split-Path -Parent $PSScriptRoot
$dist = Join-Path $root 'dist'
$dll = Get-Item -LiteralPath (Join-Path $dist 'bbcf_cpu_ai_loader.dll')
$version = $dll.VersionInfo.ProductVersion
if ($version -notmatch '^\d+\.\d+(\.\d+)?$') { throw 'Build the versioned x86 loader with loader\build.bat first.' }
$fighters = @(Get-ChildItem -LiteralPath (Join-Path $dist 'fighters') -File -Filter '??.tsv' | Sort-Object Name)
if ($fighters.Count -ne 36) { throw 'Build the fighter plans for all 36 characters first.' }

$stage = Join-Path $root ('work\package-' + [guid]::NewGuid().ToString('N'))
$package = Join-Path $stage 'package'
$data = Join-Path $package 'BBCF_CPU_AI'
$name = "BBCF_CPU_AI_v${version}_Windows.zip"
try {
    [void][IO.Directory]::CreateDirectory((Join-Path $data 'fighters'))
    foreach ($f in $fighters) {
        Copy-Item -LiteralPath $f.FullName -Destination (Join-Path $data 'fighters')
    }
    $dest = [IO.Directory]::CreateDirectory((Join-Path $data 'data\Char'))
    foreach ($f in $fighters) {
        $pac = "char_$($f.BaseName)_scr.pac"
        Copy-Item -LiteralPath (Join-Path $dist "data\Char\$pac") -Destination $dest.FullName
    }
    Copy-Item -LiteralPath (Join-Path $dist 'char_tactics.tsv') -Destination $data
    $ghostProfiles = Join-Path $dist 'ghost_profiles.tsv'
    if (Test-Path -LiteralPath $ghostProfiles) {
        Copy-Item -LiteralPath $ghostProfiles -Destination $data
    }
    foreach ($file in @('README.txt','install.bat','uninstall.bat','setup.ps1')) {
        Copy-Item -LiteralPath (Join-Path $PSScriptRoot "windows\$file") -Destination $package
    }
    Copy-Item -LiteralPath $dll.FullName,(Join-Path $dist 'bbcf_cpu_ai.ini') -Destination $package
    $licenses = [IO.Directory]::CreateDirectory((Join-Path $package 'licenses'))
    Copy-Item -LiteralPath (Join-Path $root 'loader\imgui\LICENSE.txt') -Destination (Join-Path $licenses.FullName 'Dear-ImGui.txt')

    $archive = Join-Path $stage $name
    [IO.Compression.ZipFile]::CreateFromDirectory($package, $archive, [IO.Compression.CompressionLevel]::Optimal, $false)
    [void][IO.Directory]::CreateDirectory($OutputDirectory)
    Copy-Item -LiteralPath $archive -Destination (Join-Path $OutputDirectory $name) -Force
    Write-Output (Join-Path $OutputDirectory $name)
} finally {
    if ([IO.Directory]::Exists($stage)) { [IO.Directory]::Delete($stage, $true) }
}
