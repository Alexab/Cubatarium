#ifndef FLIGHT_SIM_PROBES_H
#define FLIGHT_SIM_PROBES_H

#include "App/Platform/AppRunner.h"
#include <fstream>
#include <glm/glm.hpp>
#include <memory>
#include <ostream>
#include <string>
#include <vector>

namespace cutum
{

class UCamera;
class UWorld;

bool LoadFlightAssetGalleryPages(
    const FlightSimOptions &options,
    std::vector<std::vector<std::string>> &gallery_pages);

void TickFlightCreatureGrid(const std::shared_ptr<UWorld> &world,
                            int ingame_frames_seen);
void TickFlightCreatureCloseReview(const std::shared_ptr<UWorld> &world,
                                   int ingame_frames_seen);
void TickFlightCreatureLifecycleProbes(const std::shared_ptr<UWorld> &world,
                                       int ingame_frames_seen,
                                       int qaBehaviorFrame,
                                       std::ofstream &qaBehaviorLog);
void TickFlightExposureProbe(UWorld &world, int frame, std::ostream &log);
void TickFlightBondProbe(UWorld &world, std::ostream &log);
void TickFlightCreatureBehavior(const std::shared_ptr<UWorld> &world,
                                int ingame_frames_seen);
bool PlaceFlightWaterProbe(const std::shared_ptr<UWorld> &world,
                           glm::vec3 &pos);

class UFlightAssetGallery
{
public:
  UFlightAssetGallery(std::shared_ptr<UWorld> world_,
                      const std::vector<std::vector<std::string>> &pages);

  bool asset_gallery_initialized = false;
  int asset_gallery_page = -1;
  int asset_gallery_floor_y = 0;
  int asset_gallery_start_x = 0;
  int asset_gallery_start_z = 0;
  static constexpr int kAssetGalleryCols = 8;
  static constexpr int kAssetGalleryRows = 5;
  static constexpr int kAssetGallerySpacing = 2;
  std::vector<glm::ivec3> asset_gallery_sample_positions;

  void InstallPage(int page_index);
  void Initialize(const std::shared_ptr<UCamera> &camera);

private:
  std::shared_ptr<UWorld> world;
  const std::vector<std::vector<std::string>> &gallery_pages;
};

} // namespace cutum

#endif
