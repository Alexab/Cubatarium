# Dot-source this file from a PowerShell session before configuring Release.
# On the migration laptop supply -ToolchainRoot <migration folder>\payload\toolchain.
# Nothing is installed and no persistent environment variables are changed.
param(
    [string]$ToolchainRoot,
    [string]$VcpkgRoot = $env:VCPKG_ROOT,
    [string]$CMakeBin,
    [string]$PythonBin
)

$paths = @()
if ($ToolchainRoot) {
    $VcpkgRoot = Join-Path $ToolchainRoot 'vcpkg'
    $paths += Join-Path $ToolchainRoot 'bin'
}
if (-not $VcpkgRoot) {
    $VcpkgRoot = @('C:\vcpkg', 'C:\Projects\vcpkg', 'E:\vcpkg') |
        Where-Object { Test-Path -LiteralPath (Join-Path $_ 'scripts\buildsystems\vcpkg.cmake') } |
        Select-Object -First 1
}
if (-not $VcpkgRoot -or -not (Test-Path -LiteralPath (Join-Path $VcpkgRoot 'scripts\buildsystems\vcpkg.cmake'))) {
    throw 'Specify -VcpkgRoot pointing to the vcpkg installation.'
}
if (-not $CMakeBin -and -not (Get-Command cmake.exe -ErrorAction SilentlyContinue)) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        $install = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.CMake.Project -property installationPath
        if ($install) {
            $CMakeBin = Join-Path $install 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'
        }
    }
}
if ($CMakeBin) { $paths += $CMakeBin }
if ($PythonBin) { $paths += $PythonBin }
foreach ($directory in $paths) {
    if (-not (Test-Path -LiteralPath $directory -PathType Container)) {
        throw "Missing tool directory $directory"
    }
}
$env:VCPKG_ROOT = (Resolve-Path -LiteralPath $VcpkgRoot).Path
$env:PATH = ($paths + @($env:PATH)) -join ';'
Get-Command cmake.exe, ctest.exe, python.exe, git.exe -ErrorAction Stop | Select-Object Name, Source
