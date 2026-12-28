#include "App/Platform/DesktopPlatformPaths.h"

#include "App/Core.h"
#include "Core/Platform/GameDataRoot.h"

#include <fstream>
#include <sstream>

namespace cutum
{

std::filesystem::path UDesktopPlatformPaths::ProjectRoot() const
{
  if (!CachedRoot.empty())
  {
    return CachedRoot;
  }
  const auto exeDir = GetExecutableDirectory();
  const auto cwd = std::filesystem::current_path();
  for (const auto &start : {exeDir, cwd})
  {
    const auto root = FindProjectRoot(start);
    if (IsGameDataRoot(root))
    {
      CachedRoot = root;
      return CachedRoot;
    }
  }
  CachedRoot = exeDir;
  return CachedRoot;
}

std::filesystem::path UDesktopPlatformPaths::WritableRoot() const
{
  return GetExecutableDirectory();
}

std::filesystem::path UDesktopPlatformPaths::AssetRoot() const
{
  return ProjectRoot();
}

bool UDesktopPlatformPaths::AssetExists(const std::string &rel) const
{
  return std::filesystem::exists(ProjectRoot() / rel);
}

std::filesystem::path
UDesktopPlatformPaths::ResolveWritable(const std::string &rel) const
{
  return WritableRoot() / rel;
}

bool UDesktopPlatformPaths::ReadAssetText(const std::string &rel,
                                          std::string &out) const
{
  const auto path = ProjectRoot() / rel;
  std::ifstream file(path, std::ios::binary);
  if (!file)
  {
    return false;
  }
  std::ostringstream buffer;
  buffer << file.rdbuf();
  out = buffer.str();
  return true;
}

std::unique_ptr<std::istream>
UDesktopPlatformPaths::OpenAsset(const std::string &rel) const
{
  return std::make_unique<std::ifstream>((ProjectRoot() / rel).string(),
                                         std::ios::binary);
}

} // namespace cutum
