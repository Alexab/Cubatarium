#include "Render/Camera/PositionAssignmentAudit.h"

#include <cstdlib>
#include <iostream>

int main()
{
  cutum::PositionAssignmentAudit audit;
  const glm::vec3 start(0.0f, -48.0f, 0.0f);
  audit.NoteAssignment(start, start);
  if (audit.Count() != 0)
  {
    return EXIT_FAILURE;
  }
  // Each correction must be visible even when XZ chunk coordinates agree.
  for (int axis = 0; axis < 3; ++axis)
  {
    glm::vec3 corrected = start;
    corrected[axis] += 0.125f;
    audit.NoteAssignment(start, corrected);
  }
  if (audit.Count() != 3)
  {
    std::cerr << "position assignment audit missed a sub-block correction\n";
    return EXIT_FAILURE;
  }
  using Origin = cutum::PositionAssignmentAudit::Origin;
  audit.NoteAssignment(start, start, Origin::RiderCarry);
  audit.NoteAssignment(start, start + glm::vec3(0.125f, 0.0f, 0.0f), Origin::RiderCarry);
  if (audit.Count() != 4 || audit.RiderCarryCount() != 1)
  {
    std::cerr << "rider movement must contribute both to its own count and to the strict audit\n";
    return EXIT_FAILURE;
  }
  audit.NoteAssignment(start, start + glm::vec3(0.3f, 0.2f, 0.0f), Origin::InspectionViewpoint);
  if (audit.Count() != 4 || audit.ViewpointCount() != 1)
  {
    std::cerr << "settling on a reached waypoint is recorded on its own\n";
    return EXIT_FAILURE;
  }
  audit.NoteAssignment(start, start + glm::vec3(0.7f, 0.0f, 0.0f), Origin::InspectionViewpoint);
  if (audit.Count() != 5 || audit.ViewpointCount() != 1)
  {
    std::cerr << "a longer move is a relocation whatever its origin\n";
    return EXIT_FAILURE;
  }
  return EXIT_SUCCESS;
}
