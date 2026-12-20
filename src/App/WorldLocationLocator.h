#pragma once

#include "World/IO/AtomicWorldFile.h"
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>

namespace cutum
{
inline std::filesystem::path WorldLocatorDirectory(const std::filesystem::path &config)
{
  auto directory = config;
  directory += ".world-locations";
  return directory;
}

inline std::filesystem::path WorldLocatorFile(const std::filesystem::path &config,
                                               const std::string &name)
{
  const auto leaf = std::filesystem::u8path(name);
  if (config.empty() || leaf.empty() || leaf != leaf.filename() ||
      leaf == "." || leaf == "..")
    throw std::invalid_argument("Invalid saved world name or configuration path");
  auto file = leaf;
  file += ".json";
  return WorldLocatorDirectory(config) / file;
}

inline std::optional<std::filesystem::path>
ReadWorldLocator(const std::filesystem::path &config, const std::string &name)
{
  namespace fs = std::filesystem;
  if (config.empty())
    return std::nullopt;
  const auto file = WorldLocatorFile(config, name);
  std::error_code error;
  const auto status = fs::symlink_status(file, error);
  if (status.type() == fs::file_type::not_found &&
      (!error || error == std::errc::no_such_file_or_directory))
    return std::nullopt;
  if (error)
    throw fs::filesystem_error("Cannot read the saved world location", file, error);
  if (!fs::is_regular_file(status))
    throw std::runtime_error("The saved world location record is invalid");
  errno = 0;
  std::ifstream input(file, std::ios::binary);
  if (!input)
    throw fs::filesystem_error("Cannot open the saved world location", file,
        errno ? std::error_code(errno, std::generic_category())
              : std::make_error_code(std::errc::io_error));
  const auto record = nlohmann::json::parse(input);
  const auto location = fs::u8path(record.at("folder").get<std::string>());
  if (record.at("version") != 1 || record.at("world") != name ||
      !location.is_absolute() || location.filename() != fs::u8path(name))
    throw std::runtime_error("The saved world location record is invalid");
  return location;
}

inline void WriteWorldLocator(const std::filesystem::path &config,
                              const std::string &name,
                              const std::filesystem::path &location)
{
  const auto file = WorldLocatorFile(config, name);
  const nlohmann::json record{{"version", 1}, {"world", name},
                              {"folder", location.u8string()}};
  const auto error = WriteWorldFileAtomically(file, [&](std::ostream &output) {
    output << record.dump();
  }, WorldFileDurability::Flushed);
  if (error)
    throw std::filesystem::filesystem_error("Cannot update the game's saved world locations",
                                            file, error);
}

template<class Visitor>
void ForEachWorldLocatorName(const std::filesystem::path &config, Visitor &&visit)
{
  namespace fs = std::filesystem;
  if (config.empty())
    return;
  const auto directory = WorldLocatorDirectory(config);
  if (!fs::exists(directory))
    return;
  for (const auto &entry : fs::directory_iterator(directory))
  {
    const auto &path = entry.path();
    if (path.extension() == ".json" && entry.is_regular_file())
      visit(path.stem().u8string());
  }
}
} // namespace cutum
