#include "Activity/Helpers/FlightPlanner.h"
#include <algorithm>
#include <cmath>

namespace cutum
{
namespace
{

constexpr float kPi = 3.14159265f;

float Roll(std::mt19937 &rng, float low, float high)
{
  return std::uniform_real_distribution<float>(low, high)(rng);
}

float WrapAngle(float a)
{
  while (a > kPi)
  {
    a -= 2.f * kPi;
  }
  while (a < -kPi)
  {
    a += 2.f * kPi;
  }
  return a;
}

glm::vec3 Heading(float yaw) { return {std::cos(yaw), 0.f, std::sin(yaw)}; }

bool PathClear(const IUWorldPerception &perception, const glm::vec3 &pos,
               const glm::vec3 &size, const glm::vec3 &dir)
{
  for (const float distance : {1.f, 2.f, 3.f})
  {
    if (!perception.BlocksClearAt(pos + dir * distance, size))
    {
      return false;
    }
  }
  return true;
}

void StartCruise(FlightState &state, const CreatureEcologyParams &ecology,
                 std::mt19937 &rng, float yaw)
{
  state.phase = FlightPhase::Cruise;
  state.wantedYaw = WrapAngle(yaw);
  state.altitude = Roll(rng, ecology.altitudeMin, ecology.altitudeMax);
  state.legSec = Roll(rng, 2.f, 5.f);
  state.phaseSec = Roll(rng, 10.f, 25.f);
  state.stillSec = 0.f;
}

} // namespace

FlightOrder FlightPlanner::Step(FlightState &state,
                                const IUWorldPerception &perception,
                                const glm::vec3 &pos, const glm::vec3 &size,
                                const CreatureEcologyParams &ecology,
                                bool onGround,
                                const std::optional<glm::vec3> &player,
                                std::mt19937 &rng, float dt,
                                const std::optional<GroupLead> &lead,
                                float startleBlocks)
{
  FlightOrder order;
  if (!state.started)
  {
    state.started = true;
    state.lastPos = pos;
    state.yaw = Roll(rng, -kPi, kPi);
    StartCruise(state, ecology, rng, state.yaw);
  }
  state.phaseSec -= dt;

  if (state.phase == FlightPhase::Perched)
  {
    const bool startled =
        player && glm::distance(*player, pos) < startleBlocks;
    // Landing takes a moment; after that no ground means the block is gone.
    state.stillSec = onGround ? 0.f : state.stillSec + dt;
    if (lead && lead->perched)
    {
      state.phaseSec = std::max(state.phaseSec, 0.5f);
    }
    else if (lead && state.phaseSec > 1.5f)
    {
      state.phaseSec = Roll(rng, 0.2f, 1.5f); // the leader is up: after it
    }
    if (startled || state.phaseSec <= 0.f || state.stillSec > 0.6f)
    {
      const float away =
          startled ? std::atan2(pos.z - player->z, pos.x - player->x)
                   : Roll(rng, -kPi, kPi);
      StartCruise(state, ecology, rng, away);
      state.yaw = state.wantedYaw;
      state.lastPos = pos;
      order.dir = glm::normalize(Heading(state.yaw) + glm::vec3(0.f, 1.2f, 0.f));
      order.startled = startled;
      return order;
    }
    state.lastPos = pos;
    order.land = true;
    return order;
  }

  // Any flyer that hangs, whatever the reason, tries another way out.
  const float moved = glm::distance(pos, state.lastPos);
  state.stillSec = moved < 0.2f * dt ? state.stillSec + dt : 0.f;
  state.lastPos = pos;
  if (state.stillSec >= kStillLimitSec)
  {
    StartCruise(state, ecology, rng, state.yaw + kPi + Roll(rng, -1.f, 1.f));
    state.yaw = state.wantedYaw;
    state.altitude = ecology.altitudeMax;
  }

  if (state.phase == FlightPhase::Approach)
  {
    const glm::vec3 to = state.perch - pos;
    const float flat = std::hypot(to.x, to.z);
    if (state.phaseSec <= 0.f)
    {
      StartCruise(state, ecology, rng, state.yaw);
    }
    else if (flat < 0.5f && std::abs(to.y) < 0.8f)
    {
      state.phase = FlightPhase::Perched;
      state.phaseSec = Roll(rng, 6.f, 20.f);
      state.stillSec = 0.f;
      order.land = true;
      return order;
    }
    else
    {
      if (flat > 0.1f)
      {
        state.yaw = std::atan2(to.z, to.x);
      }
      order.dir = glm::normalize(to);
      order.speedScale = 0.7f;
      return order;
    }
  }

  state.legSec -= dt;
  if (state.legSec <= 0.f)
  {
    state.legSec = Roll(rng, 2.f, 5.f);
    state.wantedYaw = WrapAngle(state.yaw + Roll(rng, -1.3f, 1.3f));
    state.altitude = Roll(rng, ecology.altitudeMin, ecology.altitudeMax);
  }

  if (lead)
  {
    const GroupSteer steer =
        GroupSteering::School(pos, Heading(state.yaw), *lead, size);
    if (std::hypot(steer.dir.x, steer.dir.z) > 1e-3f)
    {
      state.wantedYaw = std::atan2(steer.dir.z, steer.dir.x);
    }
    order.speedScale = steer.speedScale;
    if (!lead->perched)
    {
      state.phaseSec = std::max(state.phaseSec, 1.f); // rests with the leader
    }
    else if (state.phaseSec > 1.f)
    {
      state.phaseSec = Roll(rng, 0.f, 1.f);
    }
  }

  const glm::vec3 ahead = Heading(state.yaw);
  const auto below = perception.SurfaceBelow(pos);
  const auto belowAhead =
      perception.SurfaceBelow(pos + ahead * 4.f + glm::vec3(0.f, 3.f, 0.f));

  if (ecology.perches && state.phaseSec <= 0.f)
  {
    state.perch = pos + ahead * Roll(rng, 4.f, 9.f);
    if (lead)
    {
      // Beside the leader; from above, so its own height does not hide a spot.
      const float side = Roll(rng, -kPi, kPi);
      const float gap = Roll(rng, 1.5f, 3.5f) + size.x;
      state.perch = lead->pos + Heading(side) * gap + glm::vec3(0.f, 2.f, 0.f);
    }
    const auto spot = perception.SurfaceBelow(state.perch);
    // Never on water, and not from a height it would take ages to come down.
    if (spot && !spot->fluid && spot->y < pos.y &&
        pos.y - spot->y < ecology.altitudeMax + 6.f)
    {
      state.perch.y = spot->y + 0.05f;
      if (perception.BlocksClearAt(state.perch, size))
      {
        state.phase = FlightPhase::Approach;
        state.phaseSec = 12.f;
      }
    }
    if (state.phase != FlightPhase::Approach)
    {
      state.phaseSec = 2.f; // look again further on
    }
  }

  float climb = -0.4f; // nothing in reach below: come down
  if (below || belowAhead)
  {
    const float surface = std::max(below ? below->y : -1e6f,
                                   belowAhead ? belowAhead->y : -1e6f);
    float height = surface + state.altitude;
    if (lead && !lead->perched)
    {
      height = std::max(surface + ecology.altitudeMin, lead->pos.y);
    }
    climb = std::clamp((height - pos.y) / 4.f, -0.5f, 0.8f);
  }

  // Bend around blocks; the smallest turn that is free wins. If the wanted
  // climb is blocked everywhere (a ceiling), level flight, then the opposite.
  float yaw = state.yaw + std::clamp(WrapAngle(state.wantedYaw - state.yaw),
                                     -kTurnRadPerSec * dt, kTurnRadPerSec * dt);
  bool found = false;
  for (const float pitch : {climb, 0.f, climb > 0.f ? -0.4f : 0.4f})
  {
    for (const float turn : {0.f, 0.5f, -0.5f, 1.05f, -1.05f, 1.57f, -1.57f,
                             2.36f, -2.36f, kPi})
    {
      const glm::vec3 dir =
          glm::normalize(Heading(yaw + turn) + glm::vec3(0.f, pitch, 0.f));
      if (!PathClear(perception, pos, size, dir))
      {
        continue;
      }
      if (turn != 0.f)
      {
        yaw += turn;
        state.wantedYaw = WrapAngle(yaw);
      }
      order.dir = dir;
      found = true;
      break;
    }
    if (found)
    {
      break;
    }
  }
  if (!found)
  {
    // Boxed in on every side: up if that is free, else back down.
    order.dir = perception.BlocksClearAt(pos + glm::vec3(0.f, 1.f, 0.f), size)
                    ? glm::normalize(Heading(yaw) * 0.2f +
                                     glm::vec3(0.f, 1.f, 0.f))
                    : glm::vec3(0.f, -1.f, 0.f);
  }
  state.yaw = WrapAngle(yaw);
  return order;
}

} // namespace cutum
