#include "Diagnostics/MemoryAccounting/WorldGenBuildLifetime.h"
#include "Render/Textures/TextureBase.h"
#include <filesystem>
#include <iostream>
#include <type_traits>
#include <utility>

namespace cutum
{

namespace fs = std::filesystem;

UTextureBase::UTextureBase() {}

UTextureBase::UTextureBase(const std::string &Name, const std::string &file_name)
    : Name(Name), FileName(file_name)
{
}

UTextureBase::UTextureBase(const std::string &Name, TexturePixelData pixels)
    : Name(Name), Pixels(std::move(pixels))
{
}

const std::string &UTextureBase::GetName() const { return Name; }

const std::string &UTextureBase::GetFileName() const { return FileName; }

bool UTextureBase::HasPixelData() const { return Pixels.has_value(); }

const TexturePixelData *UTextureBase::GetPixelData() const
{
  return Pixels ? &*Pixels : nullptr;
}

NameStorageEnvelope UTextureBase::InputSourcePayload() const noexcept
{StlSourceStorage s;s.Text(Name);s.Text(FileName);if(Pixels)s.VectorBacking(Pixels->Rgba);return s.bytes;}
NameStorageEnvelope UTextureBaseStorage::RowPayload(const std::string &key,const UTextureBase &value) noexcept
{StlSourceStorage s;s.Text(key);AddCpuTextureSource(s.bytes,value.InputSourcePayload());return s.bytes;}
void UTextureBaseStorage::AddRowSource(const std::string &key,const UTextureBase &value) noexcept
{AddCpuTextureSource(Source,RowPayload(key,value));++SourceRows;}
void UTextureBaseStorage::RemoveRowSource(const std::string &key,const UTextureBase &value) noexcept
{SubtractCpuTextureSource(Source,RowPayload(key,value));if(SourceRows)--SourceRows;else Source.supported=false;}
CpuTextureInputSourceSnapshot UTextureBaseStorage::GetInputSourceSnapshot() const noexcept
{
  StlSourceStorage s;s.Tree(BaseTextures);AddCpuTextureSource(s.bytes,Source);
  s.bytes.overflow=s.bytes.overflow||RevisionOverflow;s.bytes.supported=s.bytes.supported&&!s.bytes.overflow&&SourceRows==BaseTextures.size();
  return {SourceRevision,s.bytes};
}
UTextureBaseStorage::UTextureBaseStorage(const UTextureBaseStorage &other)
{
  for(const auto &row:other.BaseTextures){const auto stored=BaseTextures.emplace(row.first,row.second);AddRowSource(stored.first->first,stored.first->second);}
}
UTextureBaseStorage &UTextureBaseStorage::operator=(const UTextureBaseStorage &other)
{if(this!=&other){UTextureBaseStorage prepared(other);Swap(prepared);}return *this;}
UTextureBaseStorage::UTextureBaseStorage(UTextureBaseStorage &&other)
  :BaseTextures(std::move(other.BaseTextures)),Source(other.Source),SourceRows(other.SourceRows)
{other.Source={0,StlSourceStorage::SupportedProfile(),false};other.SourceRows=0;other.AdvanceRevision();}
UTextureBaseStorage &UTextureBaseStorage::operator=(UTextureBaseStorage &&other) noexcept
{
  if(this==&other)return *this;static_assert(std::is_nothrow_move_assignable_v<decltype(BaseTextures)>);
  BaseTextures=std::move(other.BaseTextures);Source=other.Source;SourceRows=other.SourceRows;AdvanceRevision();
  other.Source={0,StlSourceStorage::SupportedProfile(),false};other.SourceRows=0;other.AdvanceRevision();return *this;
}

void UTextureBaseStorage::Load(const std::string &textures_path)
{
  const CatalogBuildLifetime candidateScope(CatalogBuildLifetime::Candidate::CpuStorage);
  UTextureBaseStorage prepared;
  try
  {
    for (const auto &entry : fs::directory_iterator(textures_path))
    {
      auto stem = entry.path().stem();
      auto ext = entry.path().extension();
      if (ext.string() == ".png")
      {
        prepared.Register(stem.string(), entry.path().string());
      }
    }
  }
  catch (std::filesystem::filesystem_error &ex)
  {
    std::cerr << ex.what();
    return;
  }
  MergePrepared(std::move(prepared));
}

void UTextureBaseStorage::Clear()
{if(BaseTextures.empty())return;BaseTextures.clear();Source={0,StlSourceStorage::SupportedProfile(),false};SourceRows=0;AdvanceRevision();}

void UTextureBaseStorage::Swap(UTextureBaseStorage &other) noexcept
{
  if(this==&other)return;
  static_assert(noexcept(BaseTextures.swap(other.BaseTextures)));
  BaseTextures.swap(other.BaseTextures);
  std::swap(Source,other.Source);std::swap(SourceRows,other.SourceRows);AdvanceRevision();other.AdvanceRevision();
}

void UTextureBaseStorage::MergePrepared(UTextureBaseStorage &&prepared) noexcept
{
  if(this==&prepared)return;
  static_assert(std::is_nothrow_move_assignable_v<UTextureBase>);
  if(prepared.BaseTextures.empty())return;
  // Declare each actual transfer/replacement,including the donor's remaining
  // moved-from duplicate values. Same default allocators;no new nodes.
  for(auto it=prepared.BaseTextures.begin();it!=prepared.BaseTextures.end();){
    auto current=it++;auto target=BaseTextures.find(current->first);
    if(target==BaseTextures.end()){
      prepared.RemoveRowSource(current->first,current->second);auto node=prepared.BaseTextures.extract(current);
      const auto inserted=BaseTextures.insert(std::move(node));AddRowSource(inserted.position->first,inserted.position->second);
    }else{
      RemoveRowSource(target->first,target->second);prepared.RemoveRowSource(current->first,current->second);
      target->second=std::move(current->second);AddRowSource(target->first,target->second);prepared.AddRowSource(current->first,current->second);
    }
  }
  AdvanceRevision();prepared.AdvanceRevision();
}

void UTextureBaseStorage::Register(const std::string &stem,
                                   const std::string &file_path)
{
  const CatalogBuildLifetime candidateScope(CatalogBuildLifetime::Candidate::CpuRow);
  UTextureBase candidate(stem,file_path);auto found=BaseTextures.find(stem);
  if(found==BaseTextures.end()){const auto stored=BaseTextures.emplace(stem,std::move(candidate));AddRowSource(stored.first->first,stored.first->second);}
  else{RemoveRowSource(found->first,found->second);found->second=std::move(candidate);AddRowSource(found->first,found->second);}AdvanceRevision();
}

void UTextureBaseStorage::RegisterPixels(const std::string &stem,
                                         TexturePixelData pixels)
{
  const CatalogBuildLifetime candidateScope(CatalogBuildLifetime::Candidate::CpuRow);
  UTextureBase candidate(stem,std::move(pixels));auto found=BaseTextures.find(stem);
  if(found==BaseTextures.end()){const auto stored=BaseTextures.emplace(stem,std::move(candidate));
    AddRowSource(stored.first->first,stored.first->second); // Actual successful CPU pixel registration source emission.
  }else{RemoveRowSource(found->first,found->second);found->second=std::move(candidate);AddRowSource(found->first,found->second);}AdvanceRevision();
}

const std::map<std::string, UTextureBase> &
UTextureBaseStorage::GetBaseTextures() const
{
  return BaseTextures;
}

} // namespace cutum
