#pragma once

#include <cerrno>
#include <filesystem>
#include <fstream>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#pragma push_macro("near")
#pragma push_macro("far")
#include <windows.h>
#pragma pop_macro("far")
#pragma pop_macro("near")
#endif

namespace cutum
{
template<class Write>
std::error_code WriteWorldFileAtomically(const std::filesystem::path &target,
                                         Write &&write)
{
  namespace fs = std::filesystem;
  std::error_code error;
  fs::create_directories(target.parent_path(), error);
  if (error)
    return error;
  auto temporary = target;
  temporary += ".tmp";
  const auto last_error = []() {
    return errno ? std::error_code(errno, std::generic_category())
                 : std::make_error_code(std::errc::io_error);
  };
  const auto cleanup = [&]() {
    std::error_code ignored;
    fs::remove(temporary, ignored);
  };
  {
    errno = 0;
    std::ofstream file(temporary, std::ios::binary);
    if (!file)
      return last_error();
    try
    {
      write(file);
      file.flush();
      if (!file.good())
        error = last_error();
      file.close();
      if (!error && file.fail())
        error = last_error();
    }
    catch (...)
    {
      file.close();
      cleanup();
      throw;
    }
  }
  if (!error)
  {
#ifdef _WIN32
    if (!MoveFileExW(temporary.c_str(), target.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
      error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
#else
    fs::rename(temporary, target, error);
#endif
  }
  if (error)
    cleanup();
  return error;
}
} // namespace cutum
