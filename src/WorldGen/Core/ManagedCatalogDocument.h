#pragma once
#include "WorldGen/Core/CatalogJsonSource.h"
#include <filesystem>
#include <memory>
namespace cutum
{
// Only these factories can install a freshly parsed DOM and its same-call
// source. All published access is const; a legacy mutable DOM cannot be sealed
// by passing a caller-supplied scalar or by inspecting its completed graph.
class ManagedCatalogDocument
{
  class BirthKey {friend class ManagedCatalogDocument;BirthKey()=default;};
  CatalogJsonDocument Document;
  std::filesystem::path Origin;
  NameStorageEnvelope DomSource;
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
    :Document(std::move(document)),Origin(std::move(origin)),DomSource(source),Kind(kind) {}
  ManagedCatalogDocument(const ManagedCatalogDocument &)=delete;
  ManagedCatalogDocument &operator=(const ManagedCatalogDocument &)=delete;
  ManagedCatalogDocument(ManagedCatalogDocument &&)=delete;
  ManagedCatalogDocument &operator=(ManagedCatalogDocument &&)=delete;
  static std::shared_ptr<const ManagedCatalogDocument> ReadStream(std::istream &input,
      std::filesystem::path origin,CatalogJsonKind kind,bool rejectTrailing=true)
  {
    NameStorageEnvelope source;
    auto document=ParseCatalogSourceDocument(input,kind,rejectTrailing,nullptr,nullptr,&source);
    return Publish(std::move(document),std::move(origin),source,kind);
  }
  static std::shared_ptr<const ManagedCatalogDocument> ReadAndCloseFile(std::ifstream &input,
      const std::filesystem::path &origin,CatalogJsonKind kind,bool rejectTrailing=true)
  {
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
    auto out=DomSource;StlSourceStorage owned;owned.Text(Origin.native());
    owned.Add(Document.RetirementRequestedBytes());detail::AddCatalogJsonSource(out,owned.bytes);return out;
  }
  NameStorageEnvelope InputSource(const std::shared_ptr<const ManagedCatalogDocument> &root,CatalogJsonKind expected) const noexcept
  {
    if(!root||root.get()!=this||expected!=Kind||Birth.expired()||Birth.owner_before(root)||root.owner_before(Birth))return {};
    return Payload();
  }
};
} // namespace cutum
