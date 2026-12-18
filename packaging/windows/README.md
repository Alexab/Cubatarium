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

The installer project specifies the package version and default destination
C:\Cubatarium. The executable is bin\Cubatarium.exe. The setup file is
packaging/windows/installer/Cubatarium-<version>.exe. Use -StageOnly for
validation without compilation or -Gui to build manually in Actual Installer.

The staging script verifies static linkage, copies tracked shaders, objects,
models, content, fonts and resource packs, rejects LFS pointers, adds the
default configuration, icon, license and third-party notices, then runs
scripts/doctor-windows.ps1. The objects directory supplies decoration data.
No legacy prefabs directory is required. Only locally installed sound effects
listed in content/audio/sounds.json are picked up. Review optional missing
sound warnings against content/audio/README.md. Never ship personal music,
worlds, runtime preferences, test data or development packs.

Test with a writable installation directory on Windows 10 or 11 x64 with
OpenGL 3.3 Core. Check the actual renderer in bin/logs. A successful
--create-world run alone does not compile all shaders. Run tools/flight_sim_run.py
against the installed bin, check in-game frames and screenshots, then reload
the saved world. Back up existing installations and saves before any upgrade.
