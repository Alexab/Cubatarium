#include "Game/Physics/ThrowMath.h"
#include "Game/Physics/ThrowTuningIo.h"
#include <fstream>
#include <iostream>
#include <limits>
using namespace cutum;
int main()
{
  int errors = 0;
  auto check = [&](bool ok, const char *message)
  {
    if (!ok)
    {
      ++errors;
      std::cerr << message << '\n';
    }
  };
  PhysicalProfile small{1, glm::vec3(.2f), 1}, heavy{15, glm::vec3(.2f), 1},
      wide{1, glm::vec3(1), 1};
  check(CarryHands(small, 10) == 1, "small cargo occupies one hand");
  check(CarryHands(wide, 10) == 2, "bulky cargo occupies two hands");
  check(CarryHands(heavy, 10) == 2, "compact heavy cargo occupies two hands");
  check(CarryHands({21, glm::vec3(.2f), 1}, 10) == 0, "mass limit");
  check(CarryHands({1, glm::vec3(3, .2f, .2f), 1}, 10) == 0, "dimension limit");
  check(ThrowSpeed(small, 10, 1) > ThrowSpeed(heavy, 10, 1),
        "mass reduces range");
  check(ThrowSpeed(small, 10, 1) > ThrowSpeed(wide, 10, 1),
        "size reduces range");
  check(ThrowSpeed(small, 10, 1) > ThrowSpeed(small, 10, 0),
        "windup increases range");
  check(ThrowSpeed(small, 10, 2) == ThrowSpeed(small, 10, 1), "charge capped");
  check(ImpactDamage(10, 2) == 0 && ImpactDamage(10, 0) == 0,
        "safe contact and rest do no damage");
  check(ImpactDamage(10, 1000) == 50, "damage capped");
  const float nan = std::numeric_limits<float>::quiet_NaN();
  check(CarryHands(small, 10, nan) == 0 && CarryHands(small, 10, 0) == 0,
        "invalid carrier dimensions are refused");
  check(ThrowSpeed(small, 10, nan) == 0,
        "invalid windup cannot create a non-finite velocity");
  check(ImpactDamage(nan, 10) == 0 && ImpactDamage(2, -10) == 0 &&
            ImpactDamage(2, 10, nan) == 0,
        "invalid impact inputs cannot damage vitals");
  // Stage 2 throw tuning: ranges on flat ground, launched 0.45 below a
  // 1.62 eye (drop 1.17 to the feet plane), strength 10.
  {
    const ThrowTuning t;
    check(t.ChargeSeconds == .75f && t.ItemGravity == 14.f &&
              t.ArrowGravity == 20.f && t.LoftDegrees == 5.f &&
              t.MassScale == 8.f && t.ChargeFloor == .5f &&
              t.RunnerCarry == .5f,
          "default throw tuning matches the Stage 2 plan");
    const PhysicalProfile apple{1, glm::vec3(.22f, .29f, .22f), 1};
    const PhysicalProfile stone{12, glm::vec3(1), 1};
    constexpr float kDrop = 1.62f - .45f;
    const float loft = glm::radians(t.LoftDegrees);
    const float best = glm::radians(45.f);
    auto flat = [&](const PhysicalProfile &p, float c)
    {
      return BallisticRange(ThrowSpeed(p, 10, c, 1.8f, t), loft,
                            t.ItemGravity, kDrop);
    };
    auto lobbed = [&](const PhysicalProfile &p, float c)
    {
      return BallisticRange(ThrowSpeed(p, 10, c, 1.8f, t), best,
                            t.ItemGravity, 0.f);
    };
    auto legacyFlat = [&](const PhysicalProfile &p, float c)
    { return BallisticRange(LegacyThrowSpeed(p, 10, c), 0.f, 20.f, kDrop); };
    const float appleMin = flat(apple, 0), appleMax = lobbed(apple, 1);
    const float stoneMin = flat(stone, 0), stoneMax = lobbed(stone, 1);
    std::cout << "throw ranges: apple " << appleMin << ".." << appleMax
              << " stone " << stoneMin << ".." << stoneMax
              << " (legacy flat apple " << legacyFlat(apple, 0) << ".."
              << legacyFlat(apple, 1) << ", stone " << legacyFlat(stone, 0)
              << ".." << legacyFlat(stone, 1) << ")\n";
    check(appleMin >= 4.5f && appleMin <= 5.5f,
          "apple tap throw carries about 4.7 blocks");
    check(appleMax >= 27.f && appleMax <= 31.f,
          "apple full lob reaches about 30 blocks");
    check(stoneMin >= 1.75f && stoneMin <= 3.f,
          "stone tap throw carries at least 1.75 blocks");
    check(stoneMax >= 8.f && stoneMax <= 9.5f,
          "stone full lob reaches about 9 blocks");
    check(flat(apple, 0) >= 2.f * legacyFlat(apple, 0) &&
              flat(stone, 1) > legacyFlat(stone, 1),
          "Stage 2 throws are clearly longer than the legacy ones");
    for (float c : {0.f, .25f, .5f, 1.f})
      for (const auto *p : {&apple, &stone})
        check(LegacyThrowSpeed(*p, 10, c) <= ThrowSpeed(*p, 10, c, 1.8f, t),
              "impact normalisation never scales damage up");
    const float scaled = 12.f * (LegacyThrowSpeed(stone, 10, 1) /
                                 ThrowSpeed(stone, 10, 1, 1.8f, t));
    check(std::abs(ImpactDamage(12, scaled) -
                   ImpactDamage(12, 12.f * (LegacyThrowSpeed(stone, 10, 1) /
                                            ThrowSpeed(stone, 10, 1)))) <
              1e-4f,
          "normalised impact is reproducible");
    const glm::vec3 level = LoftThrowDirection({1, 0, 0}, 5.f);
    check(std::abs(glm::length(level) - 1.f) < 1e-4f &&
              std::abs(std::asin(level.y) - glm::radians(5.f)) < 1e-4f &&
              level.z == 0.f,
          "loft raises a level aim by five degrees");
    const glm::vec3 down = LoftThrowDirection({0, -1, 0}, 5.f);
    check(down == glm::vec3(0, -1, 0), "straight down stays straight down");
    const glm::vec3 steep = LoftThrowDirection({0, 1, .001f}, 5.f);
    check(steep.y < 1.f && steep.y > .99f, "loft never flips over vertical");
    nlohmann::json j = {{"charge_seconds", 0.f}, {"item_gravity", 9.f},
                        {"loft_degrees", 3.f}};
    const ThrowTuning parsed = ParseThrowTuning(j);
    check(parsed.ChargeSeconds >= .05f && parsed.ItemGravity == 9.f &&
              parsed.LoftDegrees == 3.f && parsed.ArrowGravity == 20.f,
          "throw.json keys parse with sanitising and defaults");
#ifdef CUBATARIUM_SOURCE_DIR
    std::ifstream file(std::string(CUBATARIUM_SOURCE_DIR) +
                       "/content/physics/throw.json");
    check(bool(file), "content/physics/throw.json exists");
    if (file)
    {
      nlohmann::json shipped;
      file >> shipped;
      const ThrowTuning f = ParseThrowTuning(shipped);
      check(f.BaseSpeed == t.BaseSpeed && f.MassScale == t.MassScale &&
                f.SizePenalty == t.SizePenalty &&
                f.ChargeFloor == t.ChargeFloor &&
                f.ChargeSeconds == t.ChargeSeconds &&
                f.ItemGravity == t.ItemGravity &&
                f.ArrowGravity == t.ArrowGravity &&
                f.LoftDegrees == t.LoftDegrees &&
                f.RunnerCarry == t.RunnerCarry &&
                f.NormalizeImpactDamage == t.NormalizeImpactDamage,
            "shipped throw.json equals the built-in defaults");
    }
#endif
  }
  auto fast = SweepBody({0, 0, 0}, {100, 0, 0}, glm::vec3(.1f), {5, 0, 0},
                        glm::vec3(.5f));
  check(fast && fast->time < .05f && fast->normal.x == -1,
        "fast cargo cannot tunnel through wall");
  check(!SweepBody({0, 2, 0}, {100, 0, 0}, glm::vec3(.1f), {5, 0, 0},
                   glm::vec3(.5f)),
        "parallel miss");
  check(!SweepBody({0, 0, 0}, {-10, 0, 0}, glm::vec3(.1f), {5, 0, 0},
                   glm::vec3(.5f)),
        "moving away is not impact");
  auto crossing = SweepBody({0, 0, 0}, {10, 0, 0}, glm::vec3(.1f), {5, 5, 0},
                            glm::vec3(.5f), {0, -10, 0});
  check(crossing && crossing->time < .55f,
        "moving target intercepted using relative sweep");
  auto touch = SweepBody({0, .6f, 0}, {0, -.1f, 0}, glm::vec3(.1f), {0, 0, 0},
                         glm::vec3(.5f));
  check(touch && touch->normal.y == 1, "floor contact normal");
  for (int fps : {30, 60, 144})
  {
    glm::vec3 p{0, 0, 0}, v{100, 0, 0};
    bool collided = false;
    for (int f = 0; f < fps && !collided; ++f)
    {
      const auto d = v / float(fps);
      auto hit = SweepBody(p, d, glm::vec3(.1f), {5, 0, 0}, glm::vec3(.5f));
      if (hit)
      {
        p += d * hit->time;
        collided = true;
      }
      else
        p += d;
    }
    check(collided && p.x <= 4.401f, "wall stops cargo at every frame rate");
  }
  return errors ? 1 : 0;
}
