# Stage Cubatarium files and build Windows setup via Actual Installer.
param(
    [switch]$StageOnly,
    [switch]$SkipVerify,
    [switch]$Gui
)

$ErrorActionPreference = "Stop"
$installerDir = $PSScriptRoot
$repoRoot = (Resolve-Path (Join-Path $installerDir "..\..\..")).Path
$srcBin = Join-Path $repoRoot "bin"
$out = Join-Path $installerDir "InstallSources"
$outBin = Join-Path $out "bin"
$verifyScript = Join-Path $repoRoot "scripts\build\verify-windows-exe.ps1"
$doctorScript = Join-Path $repoRoot "scripts\doctor-windows.ps1"

if (-not (Test-Path (Join-Path $srcBin "Cubatarium.exe"))) {
    Write-Error "Release build not found: $srcBin\Cubatarium.exe. Run scripts\build\windows-configure.ps1 and cmake --build build\desktop-msvc --config Release first."
}

$builtExe = Join-Path $srcBin "Cubatarium.exe"
$versionInfo = (Get-Item -LiteralPath $builtExe).VersionInfo
$versionLine = Select-String -LiteralPath (Join-Path $repoRoot "build\desktop-msvc\generated\Version.h") -Pattern 'kCubatariumVersion = "([^"]+)"'
if (-not $versionLine -or $versionInfo.ProductVersion -cne $versionLine.Matches.Groups[1].Value -or
    -not $versionInfo.ProductVersion -or $versionInfo.ProductVersion.EndsWith("-dirty")) {
    throw "Rebuild Cubatarium in Release from a clean checkout before staging."
}
$project = Get-Content -LiteralPath (Join-Path $installerDir "Cubatarium.aip") -Encoding UTF8
if ($project -cnotcontains "CompanyName=$($versionInfo.CompanyName)" -or
    $project -cnotcontains "Copyright=$($versionInfo.LegalCopyright)") {
    throw "The executable and installer publishers differ."
}
& python -B (Join-Path $installerDir 'stage.py') --check-config
if ($LASTEXITCODE -ne 0) { throw "Invalid release configuration" }

if (-not $SkipVerify) {
    & $verifyScript -ExePath (Join-Path $srcBin "Cubatarium.exe")
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

# Fresh staging avoids stale logs/cache from prior doctor runs.
if (Test-Path $out) {
    if ((Get-Item -LiteralPath $out -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Invalid staging directory" }
    Remove-Item -LiteralPath $out -Recurse -Force
}
& python (Join-Path $installerDir 'stage.py')
if ($LASTEXITCODE -ne 0) { throw "Staging failed" }
function Assert-StagedRuntimeFiles {
    $required = @(
        "content\worldgen_refs.json",
        "content\types.json",
        "shaders\vshader_greedy.glsl",
        "shaders\vshader_cross_instanced.glsl",
        "content\object_features.json",
        "content\creature_food.json",
        "objects",
        "resource_packs",
        "fonts"
    )
    foreach ($rel in $required) {
        $path = Join-Path $outBin $rel
        if (-not (Test-Path $path)) {
            Write-Error "Staging incomplete: missing $rel under $outBin. Rebuild Release so CMake syncs bin/, then rerun prepare-installer."
        }
    }
}

Assert-StagedRuntimeFiles

& $doctorScript -BinDir $outBin

# Smoke tests create writable runtime junk next to the exe; do not ship it.
foreach ($junkName in @(".placeholder_cache", "logs", "cache", "worlds", "stall_log.txt", "cubatarium.log")) {
    $junkPath = Join-Path $outBin $junkName
    if (Test-Path $junkPath) {
        Remove-Item $junkPath -Recurse -Force
    }
}

Copy-Item (Join-Path $repoRoot "config.json.example") (Join-Path $outBin "config.json") -Force
if ($StageOnly) {
    Write-Host "Staging complete (StageOnly)."
    exit 0
}

$actinst = "C:\Program Files (x86)\Actual Installer\actinst.exe"
if (-not (Test-Path $actinst)) {
    Write-Error @"
Actual Installer not found: $actinst
Install from https://www.actualinstaller.com/ then rerun prepare-installer.ps1
"@
}

function Open-ActualInstallerGui {
    param([string]$ProjectPath)
    Write-Host @"
>> Open Actual Installer and click the green Build button.
   Project: $ProjectPath
   Output:  $installerDir\Cubatarium-<version>.exe
"@
    Start-Process -FilePath $actinst -ArgumentList @($ProjectPath) -WorkingDirectory $installerDir
}

$aipPath = Join-Path $installerDir "Cubatarium.aip"

if ($Gui) {
    Open-ActualInstallerGui -ProjectPath $aipPath
    exit 0
}

$buildStarted = Get-Date
Write-Host "Building setup with actinst /S (may not work on Actual Installer Free; use -Gui if needed) ..."
Push-Location $installerDir
try {
    # Pipe the GUI executable so PowerShell waits for its silent compiler.
    & $actinst /S $aipPath | Out-Host
    if ($LASTEXITCODE -ne 0) {
        throw "actinst.exe exited with code $LASTEXITCODE."
    }
}
finally {
    Pop-Location
}

$version = (Select-String -LiteralPath $aipPath -Pattern '^AppVersion=([0-9.]+)$').Matches.Groups[1].Value
$setup = Get-Item -LiteralPath (Join-Path $installerDir "Cubatarium-$version.exe") -ErrorAction SilentlyContinue
if ($setup -and $setup.LastWriteTime -ge $buildStarted) {
    # Actual Installer can leave generic file properties on the outer EXE.
    # Only update our unsigned installer and verify what Explorer will show.
    $properties = $setup.VersionInfo
    if ($properties.CompanyName -cne $versionInfo.CompanyName -or
        $properties.ProductVersion -cne $version -or
        $properties.LegalCopyright -cne $versionInfo.LegalCopyright) {
        & python -B (Join-Path $installerDir 'stamp_setup.py')
        if ($LASTEXITCODE -ne 0) { throw "Failed to stamp installer metadata" }
        $setup = Get-Item -LiteralPath $setup.FullName
        $properties = $setup.VersionInfo
    }
    if ($properties.CompanyName -cne $versionInfo.CompanyName -or
        $properties.ProductVersion -cne $version -or
        $properties.LegalCopyright -cne $versionInfo.LegalCopyright) {
        throw "The generated installer metadata does not match the project"
    }
    $sizeMb = [math]::Round($setup.Length / 1MB, 2)
    Write-Host ">> Setup created: $($setup.FullName) ($sizeMb MB)"
    exit 0
}

Write-Warning "actinst /S did not produce an updated setup executable (known issue with Actual Installer Free)."
throw "No new installer. Retry with -Gui."
