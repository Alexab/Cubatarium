#pragma once

#include "Core/Memory/StlSourceStorage.h"
#include "World/IO/AtomicWorldFile.h"
#include "Diagnostics/MemoryAccounting/CatalogFilesystemSourceEnvelope.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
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
#else
#include <sys/stat.h>
#if defined(__linux__)
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif
#endif

namespace cutum
{
// Owns one fresh sibling directory during a foreground save. Publishing that
// directory still leaves it provisional until the caller commits the locator.
class WorldSaveRelocation
{
public:
  WorldSaveRelocation(const std::filesystem::path &source,
                      const std::filesystem::path &chosen_parent)
  {
    namespace fs = std::filesystem;
    RequirePlainDirectory(source);
    RequirePlainDirectory(chosen_parent);
    Source = fs::canonical(source);
    SourceIdentity = GetIdentity(Source);
    Parent = fs::canonical(chosen_parent);
    for (auto ancestor = Parent; !ancestor.empty();)
    {
      if (fs::equivalent(Source, ancestor))
        throw fs::filesystem_error("Choose a folder outside the current world",
                                   chosen_parent, std::make_error_code(std::errc::invalid_argument));
      const auto next = ancestor.parent_path();
      if (next == ancestor)
        break;
      ancestor = next;
    }
    Destination = Parent / Source.filename();
    RequireAbsentDestination();

    static std::atomic<uint64_t> sequence{0};
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    Staging = Parent / (".cubatarium-save-" + std::to_string(nonce) + "-" +
                        std::to_string(++sequence));
    if (!fs::create_directory(Staging))
      throw fs::filesystem_error("Cannot reserve a new staging directory", Staging,
                                 std::make_error_code(std::errc::file_exists));
    Identity = GetIdentity(Staging);
    OwnsDirectory = true;
  }

  WorldSaveRelocation(const WorldSaveRelocation &) = delete;
  WorldSaveRelocation &operator=(const WorldSaveRelocation &) = delete;
  ~WorldSaveRelocation() { (void)Rollback(); }

  const std::filesystem::path &StagingPath() const noexcept { return Staging; }
  const std::filesystem::path &DestinationPath() const noexcept { return Destination; }

  bool TickCopy(int entries)
  {
    namespace fs = std::filesystem;
    if (Copied)
      return true;
    if (!CopyStarted)
    {
      if (!StillOwns(Staging) || GetIdentity(Source) != SourceIdentity)
        throw fs::filesystem_error("Staging directory was replaced", Staging,
                                   std::make_error_code(std::errc::state_not_recoverable));
      MaxPathUnits = Source.native().size();
      Cursor = fs::recursive_directory_iterator(Source);
      CopyStarted = true;
    }
    const fs::recursive_directory_iterator end;
    for (; Cursor != end && entries > 0; --entries, ++Cursor)
    {
      const auto &entry = *Cursor;
      const auto &path = entry.path();
      MaxPathUnits = std::max(MaxPathUnits, path.native().size());
      const auto target = Staging / path.lexically_relative(Source);
      const auto status = PlainEntryStatus(path);
      if (fs::is_directory(status))
      {
        MaxDepth = std::max(MaxDepth, static_cast<size_t>(Cursor.depth()) + 1);
        if (!fs::create_directory(target))
          throw fs::filesystem_error("Cannot copy a world directory", target,
                                     std::make_error_code(std::errc::file_exists));
      }
      else if (fs::is_regular_file(status))
      {
        if (!fs::copy_file(path, target) || !SameFileContents(path, target))
          throw fs::filesystem_error("Copied world file could not be verified", path, target,
                                     std::make_error_code(std::errc::io_error));
        // The source is retired after publication: copies must be on disk.
        if (const auto error = atomic_world_file_detail::FlushFileData(target))
          throw fs::filesystem_error("Copied world file could not be flushed", target, error);
      }
      else
      {
        throw fs::filesystem_error("Unsupported entry in the current world", path,
                                   std::make_error_code(std::errc::operation_not_supported));
      }
    }
    Copied = Cursor == end;
    return Copied;
  }

  void Publish()
  {
    namespace fs = std::filesystem;
    const auto &owned = Published ? Destination : Staging;
    if (!Copied || !StillOwns(owned) || GetIdentity(Source) != SourceIdentity)
      throw fs::filesystem_error("Staging is unavailable for publication", Staging,
                                 std::make_error_code(std::errc::state_not_recoverable));
    if (Published)
      return;
    RequireAbsentDestination();
#ifdef _WIN32
    if (!MoveFileExW(Staging.c_str(), Destination.c_str(), MOVEFILE_WRITE_THROUGH))
    {
      const auto error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
      // A competing creator may have claimed the destination after the check.
      // Report that actionable condition even if the rename returned access denied.
      RequireAbsentDestination();
      throw fs::filesystem_error("Cannot publish the relocated world", Staging, Destination,
                                 error);
    }
#elif defined(__linux__) && defined(SYS_renameat2)
    // Atomic, exclusive rename even if another creator claims the chosen name.
    constexpr unsigned rename_noreplace = 1;
    if (::syscall(SYS_renameat2, AT_FDCWD, Staging.c_str(), AT_FDCWD,
                  Destination.c_str(), rename_noreplace) != 0)
      throw fs::filesystem_error("Cannot publish the relocated world", Staging, Destination,
                                 std::error_code(errno, std::generic_category()));
#else
    throw fs::filesystem_error("Exclusive world directory rename is unavailable", Destination,
                               std::make_error_code(std::errc::operation_not_supported));
#endif
    Published = true;
  }

  void KeepAfterLocatorCommit() noexcept { OwnsDirectory = false; }

  bool Rollback() noexcept
  {
    namespace fs = std::filesystem;
    Cursor = {};
    if (!OwnsDirectory)
      return true;
    try
    {
      const auto &path = Published ? Destination : Staging;
      if (!StillOwns(path))
        return false;
      // Validate the owned root, and reject reparse points throughout the
      // tree before using a recursive operation on that resolved path.
      for (const auto &entry : fs::recursive_directory_iterator(path))
        (void)PlainEntryStatus(entry.path());
      std::error_code error;
      fs::remove_all(path, error);
      OwnsDirectory = bool(error);
      return !error;
    }
    catch (...)
    {
      return false;
    }
  }

  void InspectRequestedStorage(StlSourceStorage &storage) const noexcept
  {
    storage.Add(sizeof(*this));
    for (const auto *path : {&Source, &Parent, &Staging, &Destination})
      storage.Text(path->native());
    if (Cursor != std::filesystem::recursive_directory_iterator{})
    {
      const size_t path_units = std::max(MaxPathUnits, Cursor->path().native().size());
      const auto traversal = BoundCatalogFilesystemSource({path_units, MaxDepth, 0, true});
      storage.bytes.supported &= traversal.supported && !traversal.overflow;
      storage.Add(traversal.traversal_heap_upper);
    }
  }

private:
  using DirectoryIdentity = std::array<uint64_t, 2>;

  void RequireAbsentDestination() const
  {
    namespace fs = std::filesystem;
    std::error_code error;
    const auto status = fs::symlink_status(Destination, error);
    if (error && error != std::errc::no_such_file_or_directory)
      throw fs::filesystem_error("Cannot inspect the destination", Destination, error);
    if (status.type() != fs::file_type::not_found)
      throw fs::filesystem_error("A world already occupies the destination", Destination,
                                 std::make_error_code(std::errc::file_exists));
  }

  static std::filesystem::file_status PlainEntryStatus(const std::filesystem::path &path)
  {
    namespace fs = std::filesystem;
    const auto status = fs::symlink_status(path);
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
      throw fs::filesystem_error("Cannot inspect a world entry", path,
          std::error_code(static_cast<int>(GetLastError()), std::system_category()));
    const bool reparse = (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    constexpr bool reparse = false;
#endif
    if (reparse || fs::is_symlink(status))
      throw fs::filesystem_error("World folders cannot contain links or reparse points", path,
                                 std::make_error_code(std::errc::operation_not_supported));
    return status;
  }

  static void RequirePlainDirectory(const std::filesystem::path &path)
  {
    if (!std::filesystem::is_directory(PlainEntryStatus(path)))
      throw std::filesystem::filesystem_error("Expected a world directory", path,
          std::make_error_code(std::errc::not_a_directory));
  }

  static DirectoryIdentity GetIdentity(const std::filesystem::path &path)
  {
#ifdef _WIN32
    const HANDLE directory = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (directory == INVALID_HANDLE_VALUE)
      throw std::filesystem::filesystem_error("Cannot identify world directory", path,
          std::error_code(static_cast<int>(GetLastError()), std::system_category()));
    BY_HANDLE_FILE_INFORMATION info{};
    const BOOL ok = GetFileInformationByHandle(directory, &info);
    const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(directory);
    if (!ok)
      throw std::filesystem::filesystem_error("Cannot identify world directory", path,
          std::error_code(static_cast<int>(error), std::system_category()));
    if ((info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) !=
        FILE_ATTRIBUTE_DIRECTORY)
      throw std::filesystem::filesystem_error("Staging is not a plain directory", path,
          std::make_error_code(std::errc::not_a_directory));
    return {info.dwVolumeSerialNumber, (uint64_t{info.nFileIndexHigh} << 32) | info.nFileIndexLow};
#else
    struct stat info{};
    if (::lstat(path.c_str(), &info) != 0)
      throw std::filesystem::filesystem_error("Cannot identify world directory", path,
                                              std::error_code(errno, std::generic_category()));
    if (!S_ISDIR(info.st_mode))
      throw std::filesystem::filesystem_error("Staging is not a plain directory", path,
          std::make_error_code(std::errc::not_a_directory));
    return {static_cast<uint64_t>(info.st_dev), static_cast<uint64_t>(info.st_ino)};
#endif
  }

  bool StillOwns(const std::filesystem::path &path) const
  {
    return path.is_absolute() && path.parent_path() == Parent &&
           std::filesystem::canonical(path) == path && GetIdentity(path) == Identity;
  }

  static bool SameFileContents(const std::filesystem::path &source,
                               const std::filesystem::path &destination)
  {
    std::ifstream original(source, std::ios::binary);
    std::ifstream copy(destination, std::ios::binary);
    if (!original || !copy)
      return false;
    std::array<char, 32 * 1024> left, right;
    do
    {
      original.read(left.data(), left.size());
      copy.read(right.data(), right.size());
      if (original.bad() || copy.bad() || original.gcount() != copy.gcount() ||
          !std::equal(left.data(), left.data() + original.gcount(), right.data()))
        return false;
    } while (original && copy);
    return original.eof() && copy.eof();
  }

  std::filesystem::path Source, Parent, Staging, Destination;
  std::filesystem::recursive_directory_iterator Cursor;
  DirectoryIdentity Identity{};
  DirectoryIdentity SourceIdentity{};
  size_t MaxPathUnits{}, MaxDepth{};
  bool OwnsDirectory{}, CopyStarted{}, Copied{}, Published{};
};
} // namespace cutum
