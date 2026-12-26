# Windows x64 distribution

Use Visual Studio 2022, Git with LFS, Python 3.10+, CMake and Actual Installer
10.7. The configure script honors VCPKG_ROOT and otherwise checks C:/vcpkg
then E:/vcpkg. Use the x64-windows-static triplet.

From a clean checkout with LFS assets materialized, run in PowerShell

```powershell
.\configure.ps1 -Config Release
cmake --build build/desktop-msvc --config Release --target Cubatarium --parallel 8
.\scripts\build\windows-installer.ps1
```

Setup installs for the current user in %APPDATA%\Cubatarium and registers
under HKCU. Its product ID is independent of the legacy all-users installation
in C:\Cubatarium. Leave the two directories separate. Saves are not migrated
automatically. The executable is bin\Cubatarium.exe. The setup file is
packaging/windows/installer/Cubatarium-<version>.exe. Use -StageOnly for
validation without compilation or -Gui to build manually in Actual Installer.

Build from a clean Git tree. CMake uses the upcoming project version when
it is newer than the latest reachable release tag. The application and its
Windows file properties keep the branch and commit until the release is tagged.
Match AppVersion in Cubatarium.aip to the CMake project version. Use the same
publisher and copyright from LICENSE in the installer and the application.
Run `python -B packaging/windows/installer/stage.py --check-config` to check
these settings. The local installer is unsigned. The command-line build
checks the Windows file properties of the resulting setup file and fills in
generic installer defaults before any signing step. For a GUI build, check
the setup file properties and run `python -B packaging/windows/installer/stamp_setup.py`
if they still show the default company. This script requires an unsigned
Actual Installer 10.7 output and preserves the payload bytes and offset. The staging script verifies static linkage,
copies tracked shaders, objects,
models, content, fonts and resource packs, rejects LFS pointers, adds the
default configuration, icon, license and third-party notices, then runs
scripts/doctor-windows.ps1. The objects directory supplies decoration data.
No legacy prefabs directory is required. Sound effects must match
packaging/audio/manifest.json. Install them with
`python -B tools/audio/sound_pack.py --install`. Both packages take the
18 original MP3 files directly from `packaging/audio/music/` (Git LFS).
`python -B tools/audio/music_pack.py --verify` checks each recording against
`packaging/audio/music.json` and verifies the menu and 17 biome playlists.
Missing or changed audio stops staging. Local files in `bin/audio/music/`,
worlds, runtime preferences, test data and development packs stay out of both packages.

Test with a writable installation directory on Windows 10 or 11 x64 with
OpenGL 3.3 Core. Check the actual renderer in bin/logs. A successful
--create-world run alone does not compile all shaders. Run tools/flight_sim_run.py
against the installed bin, check in-game frames and screenshots, then reload
the saved world. For hills seed 12347 use --cruise-eye-y 135 --level-forward
--pitch -20. The default autopilot can position the camera inside a slope.
Back up existing installations and saves before any upgrade.

## Isolated portable installation check

Use a clean Release checkout with a verified build record. Build the ZIP once,
then transfer the same file and the independently recorded archive SHA-256 to
each test machine with the matching checkout and Release runtime.

```powershell
python -B packaging/windows/installer/check_portable.py --prepare build/package15.zip
python -B packaging/windows/installer/check_portable.py --install build/package15.zip --sha256 $archiveSha256 --directory build/install15
```

The check requires new paths. It inventories the installed files against Git,
the pinned sounds and music, stock configuration and executable hash, then verifies
write access. It never writes registry keys or launches the game. Actual
Installer registration, shortcuts, upgrades and removal still require a
separate test in a disposable Windows environment.
