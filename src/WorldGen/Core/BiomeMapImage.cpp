#include "Core/Memory/StbiAllocation.h"
#include "ThirdParty/stb_image.h"
#include "WorldGen/Core/WorldGenPack.h"
#include <algorithm>
#include <cstdint>
#include <memory>

namespace cutum
{

namespace
{

BiomeId BiomeFromMapColor(uint8_t r, uint8_t g, uint8_t b)
{
  if (r == 0x2d && g == 0x8a && b == 0x3f)
  {
    return BiomeId::Forest;
  }
  if (r == 0xe8 && g == 0xd4 && b == 0x6a)
  {
    return BiomeId::Desert;
  }
  if (r == 0x7a && g == 0x7a && b == 0x7a)
  {
    return BiomeId::Hills;
  }
  if (r == 0xd8 && g == 0xe8 && b == 0xf0)
  {
    return BiomeId::Tundra;
  }
  return BiomeId::Plains;
}

std::shared_ptr<const WorldGenBiomeMapImage> LoadBiomeMapImage(const char *path)
{
  if (!path || !*path)
  {
    return {};
  }
  int width = 0;
  int height = 0;
  int comp = 0;
  WorldGenBiomeMapImage::OwnedPixels data(
      stbi_load(path, &width, &height, &comp, 3));
  size_t bytes = 0;
  if (!data || width <= 0 || height <= 0 ||
      !CheckedBiomeMapRgbBytes(static_cast<size_t>(width),
                               static_cast<size_t>(height), bytes))
  {
    return {};
  }
  return std::make_shared<WorldGenBiomeMapImage>(width, height, std::move(data),
                                                 bytes);
}

} // namespace

void WorldGenBiomeMapImage::DecoderFree::operator()(
    unsigned char *pixels) const noexcept
{
  stbi_image_free(pixels);
}

size_t WorldGenBiomeMapImage::DecodedRequestBytes() const noexcept
{
  return InspectStbiAllocation(Pixels.get()).request_bytes;
}

std::shared_ptr<const WorldGenBiomeMapImage>
DecodeWorldGenBiomeMapImage(const char *path)
{
  return LoadBiomeMapImage(path);
}

BiomeId UWorldGenPack::BiomeAtImage(const WorldGenPack &pack, int worldX,
                                    int worldZ)
{
  const auto &image = pack.BiomeMapImage;
  if (!image || !image->Data() || !image->ByteCount() || image->Width <= 0 ||
      image->Height <= 0)
  {
    return BiomeId::Plains;
  }
  const int scale = std::max(1, pack.BiomeMapBlockScale);
  const auto wrap = [](int coordinate, int size)
  {
    const int remainder = coordinate % size;
    return remainder < 0 ? remainder + size : remainder;
  };
  const int px = wrap(worldX / scale, image->Width);
  const int pz = wrap(worldZ / scale, image->Height);
  const size_t idx =
      (static_cast<size_t>(pz) * static_cast<size_t>(image->Width) +
       static_cast<size_t>(px)) *
      3;
  if (idx >= image->ByteCount() || image->ByteCount() - idx < 3)
  {
    return BiomeId::Plains;
  }
  const auto *pixels = image->Data();
  return BiomeFromMapColor(pixels[idx], pixels[idx + 1], pixels[idx + 2]);
}

BiomeId UWorldGenPack::BiomeAtImage(int worldX, int worldZ)
{
  return BiomeAtImage(Get(), worldX, worldZ);
}

} // namespace cutum
