#pragma once
#include <array>
#include <cstdint>
#include <mutex>
#include <thread>

namespace cutum
{
// Before parsing until all local owners unwind, including rejected loads.
// A projection overlapping even a completed load has to be rebuilt.
class WorldGenBuildLifetime
{
public:
  enum class Kind { Pack, Features, Refs, Apply, Merge, Prefabs, Rebind, Textures, Publish, Managed, Count };
  static constexpr size_t Kinds=static_cast<size_t>(Kind::Count);
  // These are temporary candidates inside a source operation. Publication
  // transfers their payload to the existing version ledgers, not another
  // retained copy per call. Keep the two revision sequences independent.
  enum class Candidate { Definitions, Replacement, CpuStorage, CpuRow, CubeLoad, PrefabFile, Overlay, Count };
  static constexpr size_t Candidates=static_cast<size_t>(Candidate::Count);
  static constexpr size_t MaxDepth=4; // Apply / Textures / prepared storage / row
  struct State
  {
    uint64_t revision{1};
    std::array<uint64_t,Kinds> active{},started{};
    std::array<uint64_t,Candidates> candidates{};
    uint64_t candidateRevision{1},applyEntry{},applyExit{},conflicts{},depth{};
    bool SameInterval(const State &start) const noexcept
    {
      return revision && candidateRevision && conflicts==start.conflicts &&
          applyEntry==start.candidateRevision && start.Idle();
    }
    bool Idle() const noexcept
    {
      for (auto count:active) if (count) return false;
      return revision && candidateRevision && !depth;
    }
    bool Current() const
    {
      const auto now=WorldGenBuildLifetime::Read();
      return Idle() && now.Idle() && revision==now.revision && candidateRevision==now.candidateRevision;
    }
  };
  explicit WorldGenBuildLifetime(Kind kind):index(static_cast<size_t>(kind))
  { Change(true); }
  explicit WorldGenBuildLifetime(Candidate kind):index(static_cast<size_t>(kind)),candidate(true)
  { Change(true); }
  ~WorldGenBuildLifetime() { Change(false); }
  WorldGenBuildLifetime(const WorldGenBuildLifetime &)=delete;
  WorldGenBuildLifetime &operator=(const WorldGenBuildLifetime &)=delete;
  static State Read()
  {
    std::lock_guard<std::mutex> guard(Lock);
    return Counts;
  }
  static constexpr size_t StaticBytes() {return sizeof(Lock)+sizeof(Counts)+sizeof(Owner)+sizeof(Stack);}
private:
  size_t index;
  bool candidate{};
  uint64_t level{};
  static inline std::mutex Lock;
  static State Counts;
  static inline std::thread::id Owner{};
  static inline std::array<size_t,MaxDepth> Stack{};
  static constexpr size_t Id(Kind k) {return static_cast<size_t>(k);}
  static constexpr size_t Id(Candidate c) {return Kinds+static_cast<size_t>(c);}
  static bool Allows(size_t parent,size_t child) noexcept
  {
    if (parent==Id(Kind::Apply))
      return child==Id(Kind::Merge) || child==Id(Kind::Prefabs) || child==Id(Kind::Rebind) ||
             child==Id(Kind::Pack) || child==Id(Kind::Textures) || child==Id(Kind::Managed) ||
             child==Id(Candidate::Definitions);
    if (parent==Id(Kind::Textures))
      return child==Id(Kind::Publish) || child==Id(Candidate::Definitions) || child==Id(Candidate::CpuStorage);
    if (parent==Id(Kind::Prefabs)) return child==Id(Candidate::PrefabFile);
    if (parent==Id(Candidate::PrefabFile) || parent==Id(Kind::Rebind))
      return child==Id(Candidate::Overlay);
    if (parent==Id(Candidate::Definitions)) return child==Id(Candidate::Replacement);
    if (parent==Id(Candidate::CpuStorage)) return child==Id(Candidate::CpuRow);
    return false;
  }
  void Change(bool begin)
  {
    std::lock_guard<std::mutex> guard(Lock);
    auto &revision=candidate ? Counts.candidateRevision : Counts.revision;
    if (!Counts.revision || !Counts.candidateRevision || !++revision) return;
    if (index>=(candidate ? Candidates : Kinds)) {Counts.revision=0;return;}
    const auto id=candidate ? Kinds+index : index;
    const auto thread=std::this_thread::get_id();
    auto &depth=Counts.depth;
    bool valid=true;
    if (begin)
    {
      if (!depth) Owner=thread;
      if (depth==UINT64_MAX) {Counts.revision=0;return;}
      valid=Owner==thread && depth<MaxDepth && (!depth || Allows(Stack[depth-1],id));
      if (depth<MaxDepth) Stack[depth]=id;
      level=++depth;
      if (id==Id(Kind::Apply)) Counts.applyEntry=Counts.candidateRevision;
      if (candidate) ++Counts.candidates[index];
    }
    else
    {
      if (!depth) {Counts.revision=0;return;}
      valid=Owner==thread && depth==level && depth<=MaxDepth && Stack[depth-1]==id;
      if (id==Id(Kind::Apply)) Counts.applyExit=Counts.candidateRevision;
      if (!--depth) Owner={};
    }
    // A conflicting call cannot be hidden by unwinding before the next
    // snapshot. A fresh idle observation can start another interval.
    if (!valid && !++Counts.conflicts) Counts.revision=0;
    if (candidate) return;
    auto &n=Counts.active[index];
    if (begin) {++n;++Counts.started[index];}
    else if (n) --n;
    else Counts.revision=0;
  }
};
inline WorldGenBuildLifetime::State WorldGenBuildLifetime::Counts{};
using CatalogBuildLifetime=WorldGenBuildLifetime;
}
