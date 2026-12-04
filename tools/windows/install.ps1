# Guitar Hero: Stage Dive for Windows: install (or update) and start it, in one line from PowerShell:
#   irm https://github.com/davirazuk/ghvita/releases/download/windows/install.ps1 | iex
# PowerShell fetches the zip itself, so the files aren't tagged "downloaded from the internet" the way a browser tags
# them, and Windows opens the game straight away instead of stopping it as an unrecognised app.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'      # (the progress bar makes Invoke-WebRequest many times slower)
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$url  = 'https://github.com/davirazuk/ghvita/releases/download/windows/GHVita-windows.zip'
$root = Join-Path $env:LOCALAPPDATA 'GHVita'
$zip  = Join-Path $env:TEMP 'GHVita-windows.zip'
$exe  = Join-Path $root 'GHVita\GHVita.exe'

Write-Host 'Stage Dive: downloading the game (a few hundred MB, once; it updates itself after this)...'
Invoke-WebRequest -Uri $url -OutFile $zip -UseBasicParsing

Get-Process GHVita -ErrorAction SilentlyContinue | Stop-Process -Force
New-Item -ItemType Directory -Force -Path $root | Out-Null
Write-Host 'Stage Dive: unpacking...'
# songs, saves and settings in GHVita\data stay as they are: only the game's own files are written over
Expand-Archive -Path $zip -DestinationPath $root -Force
Remove-Item $zip -Force -ErrorAction SilentlyContinue
# (a copy unzipped by hand from a browser download carries the tag: off it, so this copy opens too)
Get-ChildItem -Path $root -Recurse -File | Unblock-File -ErrorAction SilentlyContinue

# Start menu and desktop shortcuts
$shell = New-Object -ComObject WScript.Shell
foreach ($dir in @([Environment]::GetFolderPath('Programs'), [Environment]::GetFolderPath('Desktop'))) {
    $lnk = $shell.CreateShortcut((Join-Path $dir 'Guitar Hero Stage Dive.lnk'))
    $lnk.TargetPath = $exe
    $lnk.WorkingDirectory = Split-Path $exe
    $lnk.IconLocation = $exe
    $lnk.Save()
}

Write-Host "Stage Dive: installed in $root (shortcuts on the desktop and in the Start menu). Starting it..."
Start-Process -FilePath $exe -WorkingDirectory (Split-Path $exe)
