#ifndef CREATURE_BOND_JSON_H
#define CREATURE_BOND_JSON_H

#include "Creatures/Bonds/CreatureBond.h"
#include <nlohmann/json.hpp>
#include <utility>

namespace cutum
{

inline void WriteCreatureBond(nlohmann::json &entity, const CreatureBond &bond)
{
  if (bond.IsPlain())
  {
    return;
  }
  auto &out = entity["bond"];
  out["trust"] = bond.trust;
  if (bond.tame)
  {
    out["tame"] = true;
    out["waiting"] = bond.waiting;
  }
  if (bond.ownerId != 0)
  {
    out["owner_id"] = bond.ownerId;
  }
  for (const auto &[key, sec] : {std::pair{"court_sec", bond.courtSec},
                                 std::pair{"rest_sec", bond.restSec},
                                 std::pair{"grow_sec", bond.growSec}})
  {
    if (sec > 0.f)
    {
      out[key] = sec;
    }
  }
}

inline CreatureBond ReadCreatureBond(const nlohmann::json &entity)
{
  CreatureBond bond;
  const auto saved = entity.find("bond");
  if (saved == entity.end() || !saved->is_object())
  {
    return bond;
  }
  try
  {
    CreatureBond read;
    read.trust = std::clamp(saved->value("trust", 0.f), -1.f, 1.f);
    read.tame = saved->value("tame", false);
    read.waiting = read.tame && saved->value("waiting", false);
    read.ownerId = saved->value("owner_id", CreatureId{0});
    read.courtSec =
        std::clamp(saved->value("court_sec", 0.f), 0.f, BondRules::kCourtSec);
    read.restSec =
        std::clamp(saved->value("rest_sec", 0.f), 0.f, BondRules::kRestSec);
    read.growSec =
        std::clamp(saved->value("grow_sec", 0.f), 0.f, BondRules::kGrowSec);
    return read;
  }
  catch (const nlohmann::json::exception &)
  {
    return bond;
  }
}

} // namespace cutum

#endif
