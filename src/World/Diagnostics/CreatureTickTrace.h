#ifndef CREATURE_TICK_TRACE_H
#define CREATURE_TICK_TRACE_H

#include <glm/glm.hpp>

namespace cutum
{

class UCreature;
class UWorld;

/// Environment-driven creature tick diagnostics, called once per NPC tick
/// before the creatures move (formerly inline "TEMP diag" in
/// UWorld::TickNpcCreatureIntents). Does nothing unless enabled:
/// - CUBA_QA_TICKDUMP_ID=<creatureId>: per-frame trace of that creature
///   (position, support, locomotion, facts, intent, collision, chunks) to
///   "<id>_trace.txt" for CUBA_QA_TICKDUMP_FRAMES frames (default 400).
/// - CUBA_QA_TICKDUMP=<file>: every creature's tick state at frames 60 and
///   300, appended to <file>.
/// - CUBA_QA_JUMPLOG=<file>: every creature move that is too long for one
///   frame of motion, plus a coverage line every 300 frames.
void RecordCreatureTickTrace(UWorld &world, bool tickWorldAi);

/// Marks a move made by the position check rather than by locomotion in the
/// CUBA_QA_JUMPLOG file.
void RecordCreatureRelocation(const UCreature &creature, const glm::vec3 &from,
                              const glm::vec3 &to);

} // namespace cutum

#endif
