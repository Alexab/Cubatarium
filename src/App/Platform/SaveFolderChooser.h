#pragma once

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#pragma push_macro("near")
#pragma push_macro("far")
#include <windows.h>
#include <shobjidl.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>
#undef GLFW_EXPOSE_NATIVE_WIN32
#pragma pop_macro("far")
#pragma pop_macro("near")

#include <filesystem>
#include <memory>
#include <optional>
#include <system_error>

namespace cutum
{
inline std::optional<std::filesystem::path> ChooseDesktopSaveFolder(GLFWwindow *window)
{
  const auto check = [](HRESULT result, const char *operation) {
    if (FAILED(result))
      throw std::system_error(std::error_code(static_cast<int>(result), std::system_category()),
                              operation);
  };
  check(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE),
        "Initialize save folder chooser");
  struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
  const auto release = [](IUnknown *object) { object->Release(); };

  IFileDialog *raw_dialog = nullptr;
  check(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                         IID_PPV_ARGS(&raw_dialog)),
        "Create save folder chooser");
  const std::unique_ptr<IFileDialog, decltype(release)> dialog(raw_dialog, release);
  FILEOPENDIALOGOPTIONS options{};
  check(dialog->GetOptions(&options), "Read save folder chooser options");
  check(dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST),
        "Set save folder chooser options");
  check(dialog->SetTitle(L"Choose a folder for this world"), "Set save folder chooser title");
  const HRESULT chosen = dialog->Show(window ? glfwGetWin32Window(window) : nullptr);
  if (chosen == HRESULT_FROM_WIN32(ERROR_CANCELLED))
    return std::nullopt;
  check(chosen, "Show save folder chooser");

  IShellItem *raw_item = nullptr;
  check(dialog->GetResult(&raw_item), "Read chosen save folder");
  const std::unique_ptr<IShellItem, decltype(release)> item(raw_item, release);
  PWSTR raw_path = nullptr;
  check(item->GetDisplayName(SIGDN_FILESYSPATH, &raw_path), "Resolve chosen save folder");
  const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> path(raw_path, &CoTaskMemFree);
  return std::filesystem::path(path.get());
}
} // namespace cutum
#endif
