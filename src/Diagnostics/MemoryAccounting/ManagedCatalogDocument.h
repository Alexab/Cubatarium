#pragma once
#include "Diagnostics/MemoryAccounting/CatalogJsonSource.h"
#include "Diagnostics/MemoryAccounting/WorldGenBuildLifetime.h"
#include <filesystem>
#include <memory>
namespace cutum
{
// Only these factories can install a freshly parsed DOM and its same-call
// source. All published access is const; a legacy mutable DOM cannot be sealed
// by passing a caller-supplied scalar or by inspecting its completed graph.
class ManagedCatalogDocument
{
public:
  struct LiveDocuments
  {
    uint64_t revision{1};
    size_t owners{},payload{},unsupported{};
    bool Known() const noexcept {return revision && !unsupported && StlSourceStorage::SupportedProfile();}
    bool Current() const noexcept {return Known() && revision==ManagedCatalogDocument::ReadLive().revision;}
  };
  static LiveDocuments ReadLive() noexcept
  {
    std::lock_guard<std::mutex> guard(Lock);
    return Live;
  }
  static constexpr size_t StaticBytes() noexcept {return sizeof(Lock)+sizeof(Live);}
private:
  static inline std::mutex Lock;
  static LiveDocuments Live;
  // First member retires last, after both the path and the parser arena.
  // Its storage replaces the previous per-document DOM source field.
  struct Lifetime
  {
    NameStorageEnvelope bytes;
    void Change(bool add) noexcept
    {
      std::lock_guard<std::mutex> guard(Lock);
      if (!Live.revision || !++Live.revision) return;
      const bool unknown=!bytes.supported || bytes.overflow;
      const size_t n=unknown ? 0 : bytes.requested;
      if (add)
      {
        if (Live.owners==SIZE_MAX || n>SIZE_MAX-Live.payload) {Live.revision=0;return;}
        ++Live.owners;
        Live.payload+=n;
        Live.unsupported+=unknown;
      }
      else
      {
        if (!Live.owners || Live.payload<n || Live.unsupported<size_t(unknown)) {Live.revision=0;return;}
        --Live.owners;
        Live.payload-=n;
        Live.unsupported-=unknown;
      }
    }
    ~Lifetime() {Change(false);}
  } Retained;
  class BirthKey {friend class ManagedCatalogDocument;BirthKey()=default;};
  CatalogJsonDocument Document;
  std::filesystem::path Origin;
  CatalogJsonKind Kind;
  std::weak_ptr<const ManagedCatalogDocument> Birth;
  static std::shared_ptr<const ManagedCatalogDocument> Publish(CatalogJsonDocument &&document,
      std::filesystem::path &&origin,NameStorageEnvelope source,CatalogJsonKind kind)
  {
    auto next=std::make_shared<ManagedCatalogDocument>(BirthKey{},std::move(document),std::move(origin),source,kind);
    next->Birth=next; // Actual private managed owner birth declaration.
    return next;
  }
public:
  // Public for make_shared;the private key and deleted copy/move constructors
  // prevent external adoption,including a forged legacy DOM/source pair.
  ManagedCatalogDocument(BirthKey,CatalogJsonDocument &&document,std::filesystem::path &&origin,
      NameStorageEnvelope source,CatalogJsonKind kind) noexcept
    :Retained{source},Document(std::move(document)),Origin(std::move(origin)),Kind(kind)
  {
    StlSourceStorage owned;
    owned.Text(Origin.native());
    owned.Add(Document.RetirementRequestedBytes());
    detail::AddCatalogJsonSource(Retained.bytes,owned.bytes);
    Retained.Change(true);
  }
  ManagedCatalogDocument(const ManagedCatalogDocument &)=delete;
  ManagedCatalogDocument &operator=(const ManagedCatalogDocument &)=delete;
  ManagedCatalogDocument(ManagedCatalogDocument &&)=delete;
  ManagedCatalogDocument &operator=(ManagedCatalogDocument &&)=delete;
  static std::shared_ptr<const ManagedCatalogDocument> ReadStream(std::istream &input,
      std::filesystem::path origin,CatalogJsonKind kind,bool rejectTrailing=true)
  {
    const CatalogBuildLifetime building(CatalogBuildLifetime::Kind::Managed);
    NameStorageEnvelope source;
    auto document=ParseCatalogSourceDocument(input,kind,rejectTrailing,nullptr,nullptr,&source);
    return Publish(std::move(document),std::move(origin),source,kind);
  }
  static std::shared_ptr<const ManagedCatalogDocument> ReadAndCloseFile(std::ifstream &input,
      const std::filesystem::path &origin,CatalogJsonKind kind,bool rejectTrailing=true)
  {
    const CatalogBuildLifetime building(CatalogBuildLifetime::Kind::Managed);
    NameStorageEnvelope source;
    auto document=ParseAndCloseCatalogFileJson(input,kind,rejectTrailing,nullptr,nullptr,&source);
    // Close-before-owner-allocation also holds if the final factory refuses.
    return Publish(std::move(document),std::filesystem::path(origin),source,kind);
  }
  const nlohmann::json &Data() const noexcept {return Document;}
  const std::filesystem::path &Path() const noexcept {return Origin;}
  CatalogJsonKind InputKind() const noexcept {return Kind;}
  NameStorageEnvelope Payload() const noexcept
  {
    return Retained.bytes;
  }
  NameStorageEnvelope InputSource(const std::shared_ptr<const ManagedCatalogDocument> &root,CatalogJsonKind expected) const noexcept
  {
    if(!root||root.get()!=this||expected!=Kind||Birth.expired()||Birth.owner_before(root)||root.owner_before(Birth))return {};
    return Payload();
  }
};
inline ManagedCatalogDocument::LiveDocuments ManagedCatalogDocument::Live{};
} // namespace cutum
