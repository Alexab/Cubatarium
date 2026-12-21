#pragma once

namespace cutum
{
class UApplication;
class UCore;
class UDesktopPlatformWindow;

void RunSaveErrorUiProbe(UApplication &application, UCore &core,
                         UDesktopPlatformWindow &desktop);
} // namespace cutum
