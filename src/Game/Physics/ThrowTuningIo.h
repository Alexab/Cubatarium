#pragma once
#include "Game/Physics/ThrowMath.h"
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>
namespace cutum
{
/// Reads content/physics/throw.json keys over `base` (missing keys keep it).
inline ThrowTuning ParseThrowTuning(const nlohmann::json &j,
                                    ThrowTuning base = {})
{
  if (!j.is_object())
    return base;
  base.BaseSpeed = j.value("base_speed", base.BaseSpeed);
  base.MassScale = j.value("mass_scale", base.MassScale);
  base.SizePenalty = j.value("size_penalty", base.SizePenalty);
  base.ChargeFloor = j.value("charge_floor", base.ChargeFloor);
  base.ChargeSeconds = j.value("charge_seconds", base.ChargeSeconds);
  base.ItemGravity = j.value("item_gravity", base.ItemGravity);
  base.ArrowGravity = j.value("arrow_gravity", base.ArrowGravity);
  base.LoftDegrees = j.value("loft_degrees", base.LoftDegrees);
  base.RunnerCarry = j.value("runner_carry", base.RunnerCarry);
  base.NormalizeImpactDamage =
      j.value("normalize_impact_damage", base.NormalizeImpactDamage);
  return SanitizeThrowTuning(base);
}
/// Soft-fail load: a missing or broken file keeps the built-in defaults.
inline bool LoadThrowTuningFile(const std::string &path)
{
  std::ifstream in(path);
  if (!in)
  {
    std::cout << "Throw tuning: " << path << " not found, using defaults"
              << std::endl;
    MutableThrowTuning() = ThrowTuning{};
    return false;
  }
  try
  {
    nlohmann::json j;
    in >> j;
    MutableThrowTuning() = ParseThrowTuning(j);
    return true;
  }
  catch (const std::exception &e)
  {
    std::cerr << "Throw tuning: cannot parse " << path << ": " << e.what()
              << std::endl;
    MutableThrowTuning() = ThrowTuning{};
    return false;
  }
}
} // namespace cutum
