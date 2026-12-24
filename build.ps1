# Build BloodKnob on Windows: locates VS (vswhere), sets LIB/INCLUDE, builds with Blood.
#Requires -Version 7
$ErrorActionPreference = 'Stop'
$pf86 = [Environment]::GetFolderPath('ProgramFilesX86')
$pf = [Environment]::GetFolderPath('ProgramFiles')
$vswhere = "$pf86\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -property installationPath
if (-not $vs) {
  $cand = Get-ChildItem "$pf\Microsoft Visual Studio\*\*" -Directory -ErrorAction SilentlyContinue | Where-Object { Test-Path "$($_.FullName)\VC\Tools\MSVC" } | Select-Object -First 1
  if ($cand) { $vs = $cand.FullName }
}
if (-not $vs) { $cand2 = Get-ChildItem "$pf86\Microsoft Visual Studio\*\*" -Directory -ErrorAction SilentlyContinue | Where-Object { Test-Path "$($_.FullName)\VC\Tools\MSVC" } | Select-Object -First 1; if ($cand2) { $vs = $cand2.FullName } }
if (-not $vs) { throw "Visual Studio con herramientas C++ no encontrado (vswhere)." }
$msvc = Get-ChildItem "$vs\VC\Tools\MSVC" | Sort-Object Name -Descending | Select-Object -First 1
$sdk = Get-ChildItem "$pf86\Windows Kits\10\Include" | Sort-Object Name -Descending | Select-Object -First 1
$env:LIB = "$($msvc.FullName)\lib\x64;$pf86\Windows Kits\10\Lib\$($sdk.Name)\ucrt\x64;$pf86\Windows Kits\10\Lib\$($sdk.Name)\um\x64"
$env:INCLUDE = "$($msvc.FullName)\include;$pf86\Windows Kits\10\Include\$($sdk.Name)\ucrt;$pf86\Windows Kits\10\Include\$($sdk.Name)\um;$pf86\Windows Kits\10\Include\$($sdk.Name)\shared;$pf86\Windows Kits\10\Include\$($sdk.Name)\winrt;$pf86\Windows Kits\10\Include\$($sdk.Name)\cppwinrt"
$env:Path = "$env:LOCALAPPDATA\Programs\Blood\bin;C:\Program Files\LLVM\bin;$env:Path"
if (-not (Get-Command blood -ErrorAction SilentlyContinue)) { throw "blood no esta en PATH. Instala Blood 0.0.22 (tools/install/install.ps1 del repo anomalyco/blood)." }
$out = if ($args.Count -gt 0) { $args[0] } else { "dist\BloodKnob.exe" }
New-Item -ItemType Directory -Force (Split-Path $out) | Out-Null
blood pkg lock
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
blood test
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
blood build bloodknob.main -o $out
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
Write-Host "OK -> $out"