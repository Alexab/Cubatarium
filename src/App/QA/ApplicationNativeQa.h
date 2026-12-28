#ifndef APPLICATION_NATIVE_QA_H
#define APPLICATION_NATIVE_QA_H

namespace cutum
{

class UApplication;
class UFpViewmodelRenderer;
class UGeometryEngine;
class UWorld;
struct FpViewmodelDrawParams;

namespace native_qa
{

void BeginFpPerfTiming();
void EndFpPerfTiming();
void RecordWorldCarryAudit(UWorld &world);
void DrawFpViewmodelWithAudit(UFpViewmodelRenderer &renderer,
                              FpViewmodelDrawParams &params);
void PaintWorldWithAudits(UGeometryEngine &geometry, UWorld &world,
                          int width, int height, double viewDuration);
bool CaptureWorldVisualQa(UWorld &world, UApplication &app,
                          int width, int height);

} // namespace native_qa
} // namespace cutum

#endif
