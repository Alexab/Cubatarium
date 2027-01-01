#pragma once

#include "Activity/IUCreatureActivityAgent.h"
#include "Activity/Npc/IUNpcTask.h"
#include "Activity/Npc/NpcBlackboard.h"
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cutum
{

/// Unified scenario NPC / bot activity agent driven by modular scored IUNpcTasks,
/// NpcProfile, NpcSchedule, and UFactionSystem.
class UNpcRoleActivityAgent : public IUCreatureActivityAgent
{
public:
  UNpcRoleActivityAgent();

  const char *GetBehaviorId() const override { return "npc_role"; }
  void OnCreatureAdded(CreatureId Id,
                       const CreatureBehaviorParams &behavior) override;
  void OnCreatureRemoved(CreatureId Id) override;
  void Tick(IUWorldPerception &perception, IUCreatureActivitySink &sink,
            float dt) override;
  void TickCreature(CreatureId Id, IUWorldPerception &perception,
                    IUCreatureActivitySink &sink, float dt) override;

  /// Read-only inspection for tests & diagnostics.
  std::optional<std::string> GetActiveTaskName(CreatureId Id) const;

private:
  template <typename Ids>
  void TickIds(const Ids &ids, IUWorldPerception &perception,
               IUCreatureActivitySink &sink, float dt);

  std::unordered_set<CreatureId> Members;
  std::unordered_map<CreatureId, NpcBlackboard> Blackboards;
  std::unordered_map<CreatureId, CreatureBehaviorParams> Behaviors;
  std::vector<std::unique_ptr<IUNpcTask>> Tasks;
};

} // namespace cutum
