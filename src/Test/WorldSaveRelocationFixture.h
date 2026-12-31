#pragma once

#include "App/WorldLocationLocator.h"
#include "World/Persistence/WorldSaveRelocation.h"
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace cutum
{
template<class Require>
void TestWorldSaveRelocation(const std::filesystem::path &root, Require require)
{
  namespace fs = std::filesystem;
  const std::string name = "World_901";
  const auto source = root / "source" / name;
  const auto destination_parent = root / "destination";
  const auto destination = destination_parent / name;
  const auto unknown = fs::path("unknown") / "nested" / "asset.dat";
  require(fs::create_directories(source / unknown.parent_path()) &&
              fs::create_directory(destination_parent),
          "create isolated relocation fixture");
  const auto write = [&](const fs::path &file, const std::string &bytes) {
    std::ofstream output(file, std::ios::binary);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    output.close();
    require(output.good(), "write relocation fixture bytes");
  };
  const auto read = [&](const fs::path &file) {
    std::ifstream input(file, std::ios::binary);
    require(input.good(), "open relocation fixture bytes");
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  };
  std::string bytes(70000, 'x');
  bytes[32768] = '\0';
  bytes.back() = 'z';
  write(source / unknown, bytes);
  write(source / "empty-file", "");
  const auto config = root / "config.json";
  WriteWorldLocator(config, name, fs::canonical(source));

  const auto refused = [&](auto &&attempt, std::errc code) {
    try
    {
      attempt();
      return false;
    }
    catch (const std::system_error &error)
    {
      return error.code() == code;
    }
  };
  require(refused([&] { WorldSaveRelocation nested(source, source / "unknown"); },
                  std::errc::invalid_argument),
          "cannot relocate a world inside its own tree");

  fs::path interrupted_staging;
  {
    WorldSaveRelocation interrupted(source, destination_parent);
    interrupted_staging = interrupted.StagingPath();
    require(!interrupted.TickCopy(1) && fs::is_directory(interrupted_staging) &&
                !fs::exists(destination),
            "partial copy stays private while the copy owns it");
  }
  require(!fs::exists(interrupted_staging) && read(source / unknown) == bytes,
          "abandoned private copy retires without changing its source");

  {
    WorldSaveRelocation racing(source, destination_parent);
    while (!racing.TickCopy(1)) {}
    require(fs::create_directory(destination), "create concurrent destination fixture");
    write(destination / "existing", "keep existing");
    bool publication_refused = false;
    try { racing.Publish(); }
    catch (const fs::filesystem_error &) { publication_refused = true; }
    require(publication_refused && read(destination / "existing") == "keep existing",
            "exclusive publication cannot replace a destination created during staging");
    require(racing.Rollback() && read(destination / "existing") == "keep existing",
            "rollback preserves the independently created destination");
    require(fs::remove(destination / "existing") && fs::remove(destination),
            "retire owned concurrent destination fixture");
  }

  {
    WorldSaveRelocation rejected_locator(source, destination_parent);
    while (!rejected_locator.TickCopy(1)) {}
    rejected_locator.Publish();
    auto blocker = WorldLocatorFile(config, name);
    blocker += ".tmp";
    require(fs::create_directory(blocker), "create isolated temporary locator blocker");
    bool write_failed = false;
    try { WriteWorldLocator(config, name, rejected_locator.DestinationPath()); }
    catch (const fs::filesystem_error &) { write_failed = true; }
    require(write_failed && ReadWorldLocator(config, name) == fs::canonical(source) &&
                rejected_locator.Rollback() && !fs::exists(destination) &&
                read(source / unknown) == bytes && fs::remove(blocker),
            "late locator failure preserves the durable predecessor and retires the published copy");
  }

  {
    WorldSaveRelocation complete(source, destination_parent);
    while (!complete.TickCopy(1)) {}
    complete.Publish();
    WriteWorldLocator(config, name, complete.DestinationPath());
    complete.KeepAfterLocatorCommit();
  }
  require(ReadWorldLocator(config, name) == fs::canonical(destination) &&
              read(destination / unknown) == bytes && read(destination / "empty-file").empty() &&
              read(source / unknown) == bytes,
          "the persisted locator reopens the complete copied tree");
}
} // namespace cutum
