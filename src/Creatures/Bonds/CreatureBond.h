#ifndef CREATURE_BOND_H
#define CREATURE_BOND_H

#include "Activity/CreatureActivityTypes.h"
#include <algorithm>
#include <cmath>

namespace cutum
{

/// How one animal stands to the player. Saved with the creature.
struct CreatureBond
{
  /// -1: runs from afar, 0: wild, 1: eats from the hand without fear.
  float trust{0.f};
  /// A pet: follows its owner or waits where it was told to.
  bool tame{false};
  bool waiting{false};
  /// Optional explicit owner CreatureId (0 = legacy fallback to primary player).
  CreatureId ownerId{0};
  /// Fed and looking for a mate for this long.
  float courtSec{0.f};
  /// Until it may have young again.
  float restSec{0.f};
  /// Until it is grown up.
  float growSec{0.f};

  /// Not saved: the last bite, and how long a pet has been out of reach.
  float chewSec{0.f};
  float lostSec{0.f};

  bool IsYoung() const { return growSec > 0.f; }
  bool IsPlain() const
  {
    return trust == 0.f && !tame && ownerId == 0 && courtSec <= 0.f &&
           restSec <= 0.f && growSec <= 0.f;
  }
};

struct BondRules
{
  static constexpr float kFeedTrust = 0.25f;
  static constexpr float kHurtTrust = 0.5f;
  /// What the rest of the herd makes of it.
  static constexpr float kWitnessTrust = 0.2f;
  /// Below this no food in the hand helps.
  static constexpr float kDistrust = -0.3f;
  /// From the deepest distrust back to none.
  static constexpr float kForgiveSec = 300.f;
  static constexpr float kChewSec = 1.5f;
  static constexpr float kCourtSec = 60.f;
  static constexpr float kRestSec = 300.f;
  static constexpr float kGrowSec = 1200.f;
  static constexpr float kTreatSight = 10.f;
  static constexpr int kCrowd = 8;
  static constexpr float kCrowdRadius = 24.f;

  enum class Fed : uint8_t
  {
    Refused,
    Eaten,
    Tamed,
    Courting
  };

  /// Distance at which the animal runs from the player. `wariness` is the one
  /// for a stranger who walks; a beaten animal is wary whatever its species.
  static float FearRadius(float wariness, float trust, PlayerGait gait)
  {
    const float base = trust < 0.f ? std::max(wariness, 3.f) : wariness;
    const float pace = gait == PlayerGait::Crouch   ? 0.4f
                       : gait == PlayerGait::Still  ? 0.7f
                       : gait == PlayerGait::Sprint ? 1.6f
                                                    : 1.f;
    return base * pace * (1.f - std::clamp(trust, -1.f, 1.f));
  }

  /// Body size of the young, 1 for grown ones. In steps: every change of the
  /// collision box needs room.
  static float BodyScale(const CreatureBond &bond)
  {
    const float left = std::clamp(bond.growSec / kGrowSec, 0.f, 1.f);
    return 1.f - std::ceil(left * 10.f) * 0.05f;
  }

  static bool MayCourt(const CreatureBond &bond, bool tameable)
  {
    return !bond.IsYoung() && bond.restSec <= 0.f && bond.courtSec <= 0.f &&
           (!tameable || bond.tame);
  }

  /// `needs`: hungry or hurt. It eats if there is any use in it.
  static bool Takes(const CreatureBond &bond, bool needs, bool tameable)
  {
    return needs || bond.trust < 1.f || MayCourt(bond, tameable);
  }

  static Fed Feed(CreatureBond &bond, bool needs, bool tameable)
  {
    const bool mayCourt = MayCourt(bond, tameable);
    if (!Takes(bond, needs, tameable))
    {
      return Fed::Refused;
    }
    bond.trust = std::min(1.f, bond.trust + kFeedTrust);
    bond.chewSec = kChewSec;
    if (tameable && !bond.tame)
    {
      if (bond.trust < 1.f)
      {
        return Fed::Eaten;
      }
      bond.tame = true;
      bond.waiting = false;
      return Fed::Tamed;
    }
    if (mayCourt)
    {
      bond.courtSec = kCourtSec;
      return Fed::Courting;
    }
    return Fed::Eaten;
  }

  /// A pet forgives its owner.
  static void Hurt(CreatureBond &bond, float loss)
  {
    if (!bond.tame)
    {
      bond.trust = std::max(-1.f, bond.trust - loss);
    }
  }

  static void Tick(CreatureBond &bond, float sec)
  {
    if (bond.trust < 0.f)
    {
      bond.trust = std::min(0.f, bond.trust + sec / kForgiveSec);
    }
    for (float *left :
         {&bond.courtSec, &bond.restSec, &bond.growSec, &bond.chewSec})
    {
      *left = std::max(0.f, *left - sec);
    }
  }
};

} // namespace cutum

#endif
