#ifndef TEXTUREBASE_H
#define TEXTUREBASE_H
#include "Core/Memory/CpuTextureRetainedSource.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace cutum
{

struct TexturePixelData
{
  int Width{0};
  int Height{0};
  std::vector<uint8_t> Rgba;
};

class UTextureBase
{
public:
  UTextureBase();
  UTextureBase(const std::string &Name, const std::string &file_name);
  UTextureBase(const std::string &Name, TexturePixelData pixels);

  const std::string &GetName() const;
  const std::string &GetFileName() const;
  bool HasPixelData() const;
  const TexturePixelData *GetPixelData() const;
  NameStorageEnvelope InputSourcePayload() const noexcept;
  template<class Inspector> void InspectStorage(Inspector &out) const {
    out.Text(Name);out.Text(FileName);if(Pixels) out.Vector(Pixels->Rgba);
  }

private:
  std::string Name;
  std::string FileName;
  std::optional<TexturePixelData> Pixels;
};

class UTextureBaseStorage
{
public:
  UTextureBaseStorage()=default;
  UTextureBaseStorage(const UTextureBaseStorage &other);
  UTextureBaseStorage &operator=(const UTextureBaseStorage &other);
  UTextureBaseStorage(UTextureBaseStorage &&other);
  UTextureBaseStorage &operator=(UTextureBaseStorage &&other) noexcept;
  CpuTextureInputSourceSnapshot GetInputSourceSnapshot() const noexcept;
  void Load(const std::string &textures_path);
  void Clear();
  void Register(const std::string &stem, const std::string &file_path);
  void RegisterPixels(const std::string &stem, TexturePixelData pixels);
  // Quiescent publication of fully prepared registrations; no allocations.
  void Swap(UTextureBaseStorage &other) noexcept;
  void MergePrepared(UTextureBaseStorage &&prepared) noexcept;

  const std::map<std::string, UTextureBase> &GetBaseTextures() const;
  template<class Inspector> void InspectStorage(Inspector &out) const {
    out.Tree(BaseTextures);for(const auto &entry:BaseTextures) {out.Text(entry.first);entry.second.InspectStorage(out);}
  }

private:
  std::map<std::string, UTextureBase> BaseTextures;
  NameStorageEnvelope Source{0,StlSourceStorage::SupportedProfile(),false};
  size_t SourceRows{};
  uint64_t SourceRevision{1};
  bool RevisionOverflow{};
  static NameStorageEnvelope RowPayload(const std::string &key,const UTextureBase &value) noexcept;
  void AddRowSource(const std::string &key,const UTextureBase &value) noexcept;
  void RemoveRowSource(const std::string &key,const UTextureBase &value) noexcept;
  void AdvanceRevision() noexcept {AdvanceCpuTextureRevision(SourceRevision,RevisionOverflow);}
};

} // namespace cutum

#endif
