# Builds ACS_TonkaPatch and packages a release zip with Ultimate ASI Loader.
param (
    [string]$Version,
    [switch]$NoLoader
)

$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot

$Name      = "ACS_TonkaPatch"
$ProxyName = "version"
$OutDir    = "build/x64/bin/Release"
$ZipFolder = "build/release_tmp"

if (-not $Version) {
    $cmake = Get-Content "CMakeLists.txt" -Raw
    if ($cmake -match 'VERSION\s+(\d+\.\d+\.\d+)') { $Version = $Matches[1] }
    else { Write-Error "Could not read the version from CMakeLists.txt"; exit 1 }
}
Write-Host "Building $Name $Version"

if (-not (Get-Command cmake -ErrorAction SilentlyContinue)) {
    $vsCmake = Join-Path ${env:ProgramFiles} "Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
    if (Test-Path $vsCmake) { $env:PATH = "$vsCmake;$env:PATH" }
    else { Write-Error "cmake not found; run from a VS developer prompt"; exit 1 }
}
cmake --preset windows-x64-release
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
cmake --build --preset windows-x64-release
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Remove-Item -Recurse -Force $ZipFolder -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Path $ZipFolder | Out-Null
Copy-Item "$OutDir/$Name.asi" $ZipFolder/
# DLAA loads the DLSS runtime from the ASI's own directory.
Copy-Item "$OutDir/nvngx_dlss.dll" $ZipFolder/
Copy-Item "$Name.ini" $ZipFolder/
New-Item -ItemType Directory -Path "$ZipFolder/licenses" | Out-Null
Copy-Item "licenses/*" "$ZipFolder/licenses/"

if (-not $NoLoader) {
    Write-Host "Downloading Ultimate ASI Loader (x64)..."
    $asiZip = "build/Ultimate-ASI-Loader_x64.zip"
    Invoke-WebRequest -Uri "https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases/latest/download/Ultimate-ASI-Loader_x64.zip" -OutFile $asiZip
    Expand-Archive -Force $asiZip -DestinationPath "build/asi_loader"
    Move-Item "build/asi_loader/dinput8.dll" "$ZipFolder/$ProxyName.dll" -Force
    Remove-Item -Recurse -Force $asiZip, "build/asi_loader"
}

$ZipPath = "build/${Name}_${Version}.zip"
Compress-Archive -Path "$ZipFolder/*" -DestinationPath $ZipPath -Force
Remove-Item -Recurse -Force $ZipFolder
Write-Host "Created $ZipPath"
