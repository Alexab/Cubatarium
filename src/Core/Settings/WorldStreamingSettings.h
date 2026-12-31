#pragma once

namespace cutum
{

/// Streaming, async I/O and relight budget knobs separated from terrain
/// generation parameters so World/Streaming does not need full ProceduralSettings.
struct WorldStreamingSettings
{
  bool AsyncChunkGeneration{true};
  bool AsyncChunkIo{true};
  bool AsyncRelight{true};
  int RelightThreadCount{4};
  bool RingGateEnabled{false};
  int MaxChunkCommitsPerFrame{3};
  int MaxLoadOpsPerFrame{4};
  int MaxUnloadOpsPerFrame{2};
  int MaxChunkCommitsPerFrameBoost{6};
  int MaxLoadOpsPerFrameBoost{8};
  float MovementSpeedBoostThreshold{2.0f};
  float MovementPrefetchThreshold{1.5f};
};

} // namespace cutum
