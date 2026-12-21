#pragma once

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif

// GLFW can provide APIENTRY before the Windows SDK is included. Only
// discard GLFW's fallback, so the SDK defines the calling convention once.
#if defined(GLFW_APIENTRY_DEFINED) && !defined(_WINDOWS_)
#undef APIENTRY
#undef GLFW_APIENTRY_DEFINED
#endif
#include <windows.h>
#endif
