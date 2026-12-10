param(
    [string]$BuildExe = "$PSScriptRoot\..\..\out\build\windows-msvc-release\Release\yuki_windows.exe",
    [string]$OutDir   = "$PSScriptRoot\..\..\dist\Yuki",
    [switch]$CreateZip = $true
)

$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"
Add-Type -AssemblyName System.IO.Compression.FileSystem
Add-Type -AssemblyName System.IO.Compression

$resolvedExe = (Resolve-Path $BuildExe).Path
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

# Clean up any previously unlocked running backups
Get-ChildItem -Path $OutDir -Filter "Yuki.running_*.bak" -ErrorAction SilentlyContinue | ForEach-Object {
    Remove-Item -Force $_.FullName -ErrorAction SilentlyContinue
}

$targetExe = Join-Path $OutDir "Yuki.exe"
if (Test-Path $targetExe) {
    try {
        $fs = [IO.File]::OpenWrite($targetExe)
        $fs.Close()
    } catch {
        $bak = Join-Path $OutDir ("Yuki.running_" + (Get-Date -Format "HHmmss") + ".bak")
        Move-Item -Force $targetExe $bak
        Write-Output "Moved currently running Yuki.exe aside to $bak"
    }
}
Copy-Item -Force $resolvedExe $targetExe

$obsoleteGuide = Join-Path $OutDir "使用说明.txt"
if (Test-Path -LiteralPath $obsoleteGuide -PathType Leaf) {
    Remove-Item -LiteralPath $obsoleteGuide -Force
}

if ($CreateZip) {
    $zipPath = Join-Path (Split-Path -Parent $OutDir) "Yuki-Windows-x64-Portable.zip"
    if (Test-Path $zipPath) {
        Remove-Item -Force $zipPath
    }
    $zip = [System.IO.Compression.ZipFile]::Open($zipPath, [System.IO.Compression.ZipArchiveMode]::Create)
    try {
        [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $targetExe, "Yuki/Yuki.exe") | Out-Null
    } finally {
        $zip.Dispose()
    }
    Write-Output "Created portable archive: $zipPath"
}

$ver = (Get-Item $targetExe).VersionInfo
Write-Output ("Packaged Yuki.exe -> " + $targetExe)
Write-Output ("Product: " + $ver.ProductName + " | Version: " + $ver.FileVersion + " | Description: " + $ver.FileDescription)
