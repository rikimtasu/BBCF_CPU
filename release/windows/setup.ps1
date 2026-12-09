[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet('Install','Uninstall')][string]$Action,
    [Parameter(Position=0)][string]$GameDir
)
$ErrorActionPreference = 'Stop'

function Find-SteamGame {
    $steam = (Get-ItemProperty 'HKCU:\Software\Valve\Steam' -ErrorAction SilentlyContinue).SteamPath
    if (!$steam) { $steam = Join-Path ${env:ProgramFiles(x86)} 'Steam' }
    $libraries = @($steam)
    $vdf = Join-Path $steam 'steamapps\libraryfolders.vdf'
    if (Test-Path -LiteralPath $vdf) {
        foreach ($line in [IO.File]::ReadAllLines($vdf)) {
            if ($line -match '^\s*"path"\s+"([^"]+)"') { $libraries += $Matches[1].Replace('\\','\') }
        }
    }
    foreach ($library in $libraries) {
        $folder = Join-Path $library 'steamapps\common\BlazBlue Centralfiction'
        if (Test-Path -LiteralPath (Join-Path $folder 'BBCF.exe') -PathType Leaf) { return $folder }
    }
}

function Test-CpuLoader([string]$path) {
    if (![IO.File]::Exists($path)) { return $false }
    $info = [Diagnostics.FileVersionInfo]::GetVersionInfo($path)
    if ($info.ProductName -eq 'BBCF CPU AI' -and $info.OriginalFilename -eq 'bbcf_cpu_ai_loader.dll') { return $true }
    # The three preceding Windows releases had no version resource.
    $legacy = @('8C54EDB3D776DA1D3570EA522520663730511DFE015C1B9E0939A114413C99CF',
                '8A15EF4A09C73227EA2E7F05A99708B18302F706BC6F1AB55E8D748D9CA75B43',
                '81E6AE6D1847C8A90515EE06D254C2FEFB8C223B51EFBE1E542D94F0FBD2A8B1')
    $sha = [Security.Cryptography.SHA256]::Create()
    $stream = [IO.File]::OpenRead($path)
    try { $digest = [BitConverter]::ToString($sha.ComputeHash($stream)).Replace('-','') }
    finally { $stream.Dispose(); $sha.Dispose() }
    return $digest -in $legacy
}

function Read-Setting([string]$path, [string]$key, [string]$default) {
    if ([IO.File]::Exists($path)) {
        $match = [regex]::Match([IO.File]::ReadAllText($path), "(?im)^[ \t]*$key[ \t]*=[ \t]*([^\r\n;]*)")
        if ($match.Success) { return $match.Groups[1].Value.Trim() }
    }
    return $default
}

function Set-Wrapper([string]$path, [string]$value) {
    $reader = [IO.StreamReader]::new($path, [Text.UTF8Encoding]::new($false), $true)
    try { $text = $reader.ReadToEnd(); $encoding = $reader.CurrentEncoding } finally { $reader.Dispose() }
    $pattern = [regex]'(?im)^[ \t]*DinputDllWrapper[ \t]*=[^\r\n]*'
    $line = "DinputDllWrapper = $value"
    if ($pattern.IsMatch($text)) { $text = $pattern.Replace($text, { $line }, 1) }
    elseif ($text -match '(?im)^\[Settings\][ \t]*\r?$') {
        $text = [regex]::Replace($text, '(?im)^\[Settings\][ \t]*\r?$', { "[Settings]`r`n$line" })
    } else { $text += "`r`n[Settings]`r`n$line`r`n" }
    [IO.File]::WriteAllText($path, $text, $encoding)
}

if (!$GameDir) {
    $detected = Find-SteamGame
    if ($detected) {
        $GameDir = Read-Host "BBCF folder (press Enter for $detected)"
        if (!$GameDir) { $GameDir = $detected }
    } else { $GameDir = Read-Host 'Enter the Steam folder containing BBCF.exe' }
}
$GameDir = (Get-Item -LiteralPath $GameDir.Trim().Trim('"')).FullName
if (!(Test-Path -LiteralPath (Join-Path $GameDir 'BBCF.exe') -PathType Leaf)) { throw 'BBCF.exe was not found in the selected folder.' }
if (Get-Process -Name BBCF,BBCF_IM_4GB -ErrorAction SilentlyContinue) { throw 'Close BBCF before changing the installation.' }

$ini = Join-Path $GameDir 'bbcf_cpu_ai.ini'
$settings = Join-Path $GameDir 'settings.ini'
$modDir = Read-Setting $ini 'ModDir' 'BBCF_CPU_AI'
$modDir = [IO.Path]::GetFullPath([IO.Path]::Combine($GameDir, $modDir)).TrimEnd('\')
$vanillaData = Join-Path $GameDir 'data'
if ($modDir -eq $GameDir -or $modDir -eq $vanillaData -or $modDir.StartsWith("$vanillaData\",[StringComparison]::OrdinalIgnoreCase)) { throw 'ModDir must point to a separate mod folder.' }
$backup = Join-Path $modDir 'settings.ini.pre_cpu_ai.bak'
$wrapper = 'bbcf_cpu_ai_loader.dll'
$companion = Join-Path $GameDir $wrapper
$dinput = Join-Path $GameDir 'dinput8.dll'
$payload = Join-Path $PSScriptRoot 'BBCF_CPU_AI'
$files = @(Get-ChildItem -LiteralPath $payload -Recurse -File)

if ($Action -eq 'Install') {
    $chained = [IO.File]::Exists($dinput) -and !(Test-CpuLoader $dinput)
    if ($chained -and (!([IO.File]::Exists($settings)) -or
        (!(Test-Path -LiteralPath (Join-Path $GameDir 'BBCF_IM')) -and !(Read-Setting $settings 'DinputDllWrapper' '')))) {
        throw 'An existing dinput8.dll belongs to another mod. It has not been overwritten.'
    }
    foreach ($file in $files) {
        $dest = Join-Path $modDir $file.FullName.Substring($payload.Length+1)
        [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($dest))
        [IO.File]::Copy($file.FullName, $dest, $true)
    }
    if (![IO.File]::Exists($ini)) { [IO.File]::Copy((Join-Path $PSScriptRoot 'bbcf_cpu_ai.ini'), $ini) }
    if ($chained) {
        if (![IO.File]::Exists($backup)) { [IO.File]::Copy($settings, $backup) }
        [IO.File]::Copy((Join-Path $PSScriptRoot $wrapper), $companion, $true)
        if ((Read-Setting $settings 'DinputDllWrapper' '') -ne $wrapper) { Set-Wrapper $settings $wrapper }
        Write-Host 'Installed alongside BBCF-Improvement-Mod.'
    } else {
        [IO.File]::Copy((Join-Path $PSScriptRoot $wrapper), $dinput, $true)
        Write-Host 'Installed the standalone CPU AI loader.'
    }
} else {
    if ((Read-Setting $settings 'DinputDllWrapper' '') -eq $wrapper) {
        $previous = Read-Setting $backup 'DinputDllWrapper' 'none'
        if ($previous -eq $wrapper) { $previous = 'none' }
        Set-Wrapper $settings $previous
    }
    foreach ($dll in @($companion, $dinput)) {
        if (Test-CpuLoader $dll) { [IO.File]::Delete($dll) }
    }
    foreach ($file in $files) {
        $dest = Join-Path $modDir $file.FullName.Substring($payload.Length+1)
        if ([IO.File]::Exists($dest)) { [IO.File]::Delete($dest) }
    }
    Write-Host 'Removed the loader and packaged AI data. Your config, log and settings backup remain.'
}
