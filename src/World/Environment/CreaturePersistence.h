#ifndef CREATUREPERSISTENCE_H
#define CREATUREPERSISTENCE_H

#include <map>
#include <memory>
#include <nlohmann/json_fwd.hpp>
#include <string>

namespace cutum
{

class UUser;
class UWorld;
class UWorldEnvironment;

/// Serializes and restores non-player creatures, groups, ecology, survival,
/// and world physical items inside creatures.json.
class UCreaturePersistence
{
public:
  static void LoadCreatures(UWorld &owner, UWorldEnvironment &environment,
                            const std::string &file_name,
                            const nlohmann::json *staged = nullptr);
  static void SaveCreatures(UWorld &owner, UWorldEnvironment &environment,
                            const std::string &file_name);
  static void LinkUsersToPlayerCreatures(
      const UWorldEnvironment &environment,
      std::map<std::string, std::shared_ptr<UUser>> &users);
};

} // namespace cutum

#endif // CREATUREPERSISTENCE_H
