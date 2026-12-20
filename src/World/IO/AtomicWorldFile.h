#pragma once

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <system_error>
#include <utility>

#include "World/IO/WorldFileDurability.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#pragma push_macro("near")
#pragma push_macro("far")
#include <windows.h>
#pragma pop_macro("far")
#pragma pop_macro("near")
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace cutum
{
// The single temporary-file + replace implementation for world saves and
// other replace-in-place files. Every writer goes through here so that the
// durability policy cannot drift between copies.

namespace atomic_world_file_detail
{
inline std::error_code LastError() noexcept
{
  return errno ? std::error_code(errno, std::generic_category())
               : std::make_error_code(std::errc::io_error);
}

inline std::error_code FlushFileData(const std::filesystem::path &path) noexcept
{
#ifdef _WIN32
  // FlushFileBuffers flushes the file's cached data regardless of which
  // handle wrote it; it only needs a handle with write access.
  const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE)
    return std::error_code(static_cast<int>(GetLastError()), std::system_category());
  std::error_code error;
  if (!FlushFileBuffers(file))
    error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
  CloseHandle(file);
  return error;
#else
  const int fd = ::open(path.c_str(), O_WRONLY);
  if (fd < 0)
    return std::error_code(errno, std::generic_category());
  std::error_code error;
  if (::fsync(fd) != 0)
    error = std::error_code(errno, std::generic_category());
  ::close(fd);
  return error;
#endif
}

inline std::error_code ReplaceFile(const std::filesystem::path &temporary,
                                   const std::filesystem::path &target,
                                   WorldFileDurability durability) noexcept
{
#ifdef _WIN32
  DWORD flags = MOVEFILE_REPLACE_EXISTING;
  if (durability != WorldFileDurability::CacheOnly)
    flags |= MOVEFILE_WRITE_THROUGH;
  if (!MoveFileExW(temporary.c_str(), target.c_str(), flags))
    return std::error_code(static_cast<int>(GetLastError()), std::system_category());
  return {};
#else
  (void)durability;
  std::error_code error;
  std::filesystem::rename(temporary, target, error);
  return error;
#endif
}
} // namespace atomic_world_file_detail

/// Low-level form: the caller owns both paths and the target directory. It
/// allocates nothing besides the output stream, so worker probes that account
/// for the caller's path locals stay exact. On failure the temporary file is
/// removed and `failed_stage` names the step that failed.
template<class Write>
std::error_code WriteWorldFileAtomically(const std::filesystem::path &target,
                                         const std::filesystem::path &temporary,
                                         Write &&write,
                                         WorldFileDurability durability,
                                         WorldFileWriteStage *failed_stage = nullptr,
                                         const std::function<void()> &before_replace = {})
{
  namespace fs = std::filesystem;
  namespace detail = atomic_world_file_detail;
  WorldFileWriteStage stage = WorldFileWriteStage::None;
  std::error_code error;
  const auto cleanup = [&]() {
    std::error_code ignored;
    fs::remove(temporary, ignored);
  };
  {
    errno = 0;
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    if (!file)
    {
      if (failed_stage)
        *failed_stage = WorldFileWriteStage::Open;
      return detail::LastError();
    }
    try
    {
      write(static_cast<std::ostream &>(file));
      file.flush();
      if (!file.good())
      {
        error = detail::LastError();
        stage = WorldFileWriteStage::Write;
      }
      file.close();
      if (!error && file.fail())
      {
        error = detail::LastError();
        stage = WorldFileWriteStage::Write;
      }
    }
    catch (...)
    {
      file.close();
      cleanup();
      throw;
    }
  }
  if (!error && durability == WorldFileDurability::Flushed)
  {
    error = detail::FlushFileData(temporary);
    if (error)
      stage = WorldFileWriteStage::Flush;
  }
  // Publish dependencies only after the actual payload has closed and
  // (when requested) flushed. Never expose a payload whose preparation failed.
  if (!error && before_replace)
  {
    try
    {
      before_replace();
    }
    catch (...)
    {
      cleanup();
      throw;
    }
  }
  if (!error)
  {
    error = detail::ReplaceFile(temporary, target, durability);
    if (error)
      stage = WorldFileWriteStage::Replace;
  }
  if (error)
  {
    cleanup();
    if (failed_stage)
      *failed_stage = stage;
  }
  return error;
}

/// Ordinary form: creates the target directory and uses `<target>.tmp`.
template<class Write>
std::error_code WriteWorldFileAtomically(const std::filesystem::path &target,
                                         Write &&write,
                                         WorldFileDurability durability = WorldFileDurability::Ordered,
                                         WorldFileWriteStage *failed_stage = nullptr,
                                         const std::function<void()> &before_replace = {})
{
  namespace fs = std::filesystem;
  std::error_code error;
  fs::create_directories(target.parent_path(), error);
  if (error)
  {
    if (failed_stage)
      *failed_stage = WorldFileWriteStage::Directory;
    return error;
  }
  auto temporary = target;
  temporary += ".tmp";
  return WriteWorldFileAtomically(target, temporary, std::forward<Write>(write), durability,
                                  failed_stage, before_replace);
}

/// Byte-buffer convenience for writers that already hold the payload.
inline std::error_code WriteWorldFileBytesAtomically(const std::filesystem::path &target,
                                                     const void *bytes, size_t size,
                                                     WorldFileDurability durability,
                                                     WorldFileWriteStage *failed_stage = nullptr,
                                                     const std::function<void()> &before_replace = {})
{
  return WriteWorldFileAtomically(
      target,
      [&](std::ostream &output) {
        output.write(static_cast<const char *>(bytes), static_cast<std::streamsize>(size));
      },
      durability, failed_stage, before_replace);
}
} // namespace cutum
