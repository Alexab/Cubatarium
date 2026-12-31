#pragma once

#include "Core/UiPump.h"
#include "ResourcePacks/BlockMergeRegistry.h"
#include "Test/OrdinaryNewObservation.h"
#include "Diagnostics/MemoryAccounting/MergePendingBlockSource.h"
#include "Diagnostics/MemoryAccounting/MergeOverrideApplySource.h"
#include "Diagnostics/MemoryAccounting/TextureOverrideSourceEnvelope.h"
#include <array>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace cutum::merge_override_apply_fixture
{

namespace fs=std::filesystem;
using Json=nlohmann::json;

struct Probe
{
  struct Event
  {
    MergeOverrideApplyAdmission source;
    size_t before_live{},after_live{},delta{},final_length{},final_capacity{};
    bool finished{},success{},is_exact_default{};
  };
  std::array<Event,2> events{};
  size_t count{};
  bool overflow{},deny{},denial_applied{};

  static void Before(void *ctx,const MergeOverrideApplyAdmission &source) noexcept
  {
    auto &probe=*static_cast<Probe *>(ctx);
    if (probe.count==probe.events.size())
    {
      probe.overflow=true;
      return;
    }
    auto &event=probe.events[probe.count++];
    event.source=source;
    std::lock_guard lock(observation::StateMutex);
    event.before_live=observation::State.live;
    observation::State.peak=event.before_live;
    if (probe.deny&&source.supported&&source.additional)
    {
      observation::State.fail_after=observation::State.attempts;
      probe.denial_applied=true;
    }
  }

  static void After(void *ctx,const MergeOverrideApplyAdmission &,bool success,const std::string &stem) noexcept
  {
    auto &probe=*static_cast<Probe *>(ctx);
    auto &event=probe.events[probe.count-1];
    std::lock_guard lock(observation::StateMutex);
    event.delta=observation::State.peak-event.before_live;
    event.after_live=observation::State.live;
    event.final_length=stem.size();
    event.final_capacity=stem.capacity();
    event.is_exact_default=stem=="default";
    event.success=success;
    event.finished=true;
    observation::State.fail_after=SIZE_MAX;
  }

  Json Rows() const
  {
    Json rows=Json::array();
    for (size_t i=0;i<count;++i)
    {
      const auto &e=events[i];
      const auto &a=e.source;
      rows.push_back({{"file_kind",static_cast<int>(a.map.kind)},{"map_supported",a.map.supported},
          {"conversion_before",a.map.conversion_before},{"conversion_after",a.map.conversion_after},
          {"current_override_source",a.map.map_children_upper},{"current_M_map",a.current_map},
          {"old_stem_bytes",a.old_stem_bytes},{"old_stem_capacity",a.old_stem_capacity},
          {"stem_length",a.new_stem_length},{"additional",a.additional},{"compound",a.compound},
          {"qualified_lookup",a.namespaced},{"supported",a.supported},{"overflow",a.overflow},
          {"before_live",e.before_live},{"after_live",e.after_live},{"observed_delta",e.delta},
          {"final_length",e.final_length},{"final_capacity",e.final_capacity},
          {"finished",e.finished},{"success",e.success},{"is_exact_default",e.is_exact_default}});
    }
    return rows;
  }
};

inline int Run(const char *reportPath)
{
  if (!reportPath||!*reportPath)
    return 1;
  const fs::path output(reportPath);
  if (fs::exists(output))
    return 1;
  Json report={{"schema","merge-current-override-map-application-source.v1"},{"checks",Json::array()}};
  size_t failures=0;
  const auto check=[&](bool okay,const char *label) {
    report["checks"].push_back({{"check",label},{"passed",okay}});
    if (!okay)
    {
      ++failures;
      if (!report.contains("first_failure"))
        report["first_failure"]=label;
    }
  };
  try
  {
    const auto root=output.parent_path()/(output.stem().string()+"-owned-files");
    const auto write=[](const fs::path &path,const std::string &text) {
      std::ofstream file(path,std::ios::binary);
      file.write(text.data(),static_cast<std::streamsize>(text.size()));
      file.close();
      if (!file)
        throw std::runtime_error("write authored override-stage source");
    };
    UBlockingWorkPump::Clear();
    std::vector<ResourcePackManifest> packs(3);
    const std::array<std::string,3> ids{"base","json","yaml"};
    for (size_t i=0;i<packs.size();++i)
    {
      packs[i].Id=ids[i];
      packs[i].Root=root/ids[i];
      packs[i].EffectivePriority=static_cast<int>(i);
      if (!fs::create_directories(packs[i].Root/"blocks"))
        throw std::runtime_error("fresh override application fixture directory required");
    }
    packs[0].MergeMode=PackMergeMode::Duplicate;
    constexpr BlockId id=kPackBlockIdMin+941;
    const std::string name="target",qualified="base::target";
    const std::string oldStem="default",longStem="external/"+std::string(120,'x'),shortStem="external/a";
    const std::array<std::string,6> original{oldStem,oldStem,oldStem,oldStem,oldStem,oldStem};
    auto expected=original;
    expected[4]=shortStem;
    write(packs[0].Root/"blocks/target.json",Json{{"name",name},{"id",id},{"types",Json::array({"solid"})},
        {"textures",original}}.dump());
    const auto jsonFile=packs[1].Root/"texture_overrides.json";
    const auto face=[](const std::string &stem){return Json{{"stem",stem},{"faces",Json::array({"top"})}};};
    const auto json=Json{{qualified,face(longStem)},{name,face("external/ignore_local")},
        {"base::missing",face("external/ignore_missing")}}.dump();
    const std::string yaml=qualified+":\n faces: [top]\n stem: "+shortStem+"\n";
    write(jsonFile,json);
    write(packs[2].Root/"texture_overrides.yaml",yaml);
    const auto jsonSource=BoundTextureOverrideJsonSource({json.size()+1,json.size(),false});
    const auto yamlSource=BoundTextureOverrideYamlSource(MeasureTextureOverrideYamlInput(yaml));
    const auto payload=[&](const UBlockMergeRegistry &owner) {
      const auto &rows=owner.GetCubeDescriptors();
      return rows.size()==1&&rows.front().Id==id&&rows.front().Name==qualified&&rows.front().Stems==expected;
    };
    UBlockMergeRegistry ordinary;
    ordinary.Rebuild(packs,nullptr,16);
    const bool ordinaryKnown=ordinary.GetMutableSourceCertificate().known;
    check(payload(ordinary),"ordinary no-observer Rebuild preserves exact qualified override and missing-target semantics");

    Probe normal;
    const MergeOverrideApplyObserver observer{&normal,Probe::Before,Probe::After};
    MergePendingSourceObserver witness;
    witness.override_apply=&observer;
    bool normalPayload=false,normalKnown=false;
    {
      observation::Scope requests;
      UBlockMergeRegistry owner;
      owner.Rebuild(packs,nullptr,16,&witness);
      normalPayload=payload(owner);
      normalKnown=owner.GetMutableSourceCertificate().known;
    }
    const auto counts=observation::Snapshot();
    check(normalPayload,"same witnessed Rebuild preserves all merged face stems");
    const auto &j=normal.events[0],&y=normal.events[1];
    const auto &a=j.source,&b=y.source;
    const auto J=jsonSource.requested_heap_upper,Y=yamlSource.requested_heap_upper;
    const bool declared=ordinaryKnown&&normalKnown&&normal.count==2&&!normal.overflow&&!counts.live&&!counts.blocks&&
        jsonSource.supported&&!jsonSource.overflow&&yamlSource.supported&&!yamlSource.overflow&&
        a.namespaced&&b.namespaced&&a.supported&&b.supported&&!a.overflow&&!b.overflow&&a.map.supported&&b.map.supported&&
        a.map.kind==MergeOverrideMapSource::Kind::Json&&b.map.kind==MergeOverrideMapSource::Kind::Yaml&&
        a.map.conversion_before==0&&a.map.conversion_after==J&&a.map.map_children_upper==J&&
        b.map.conversion_before==J&&b.map.conversion_after==J+Y&&b.map.map_children_upper==Y&&
        a.old_stem_bytes==0&&a.old_stem_capacity==15&&a.new_stem_length==129&&a.additional==144&&
        b.old_stem_bytes==144&&b.old_stem_capacity==143&&b.new_stem_length==shortStem.size()&&b.additional==0&&
        b.current_map==a.current_map+144&&a.compound==a.current_map+J+144&&b.compound==b.current_map+Y&&
        j.finished&&j.success&&j.final_length==129&&j.final_capacity==143&&j.delta==144&&
        y.finished&&y.success&&y.final_length==shortStem.size()&&y.final_capacity==143&&y.delta==0;
    check(declared,"prod declares current override map and new stem backing before real face assignment");
    report["ordinary_known_without_observer"]=ordinaryKnown;
    report["witnessed_known"]=normalKnown;
    report["authored_json_logical_bytes"]=json.size();
    report["authored_yaml_logical_bytes"]=yaml.size();
    report["authored_json_conversion_source"]=J;
    report["authored_yaml_conversion_source"]=Y;
    report["normal"]=normal.Rows();
    report["layout"]={{"M",sizeof(UBlockMergeRegistry)},{"existing_override_receipt",sizeof(TextureOverrideSourceReceipt)},
        {"map_source_stack",sizeof(MergeOverrideMapSource)},{"face_admission_stack",sizeof(MergeOverrideApplyAdmission)},
        {"observer_stack",sizeof(MergePendingSourceObserver)}};
    if (declared)
    {
      Probe refusal;
      refusal.deny=true;
      const MergeOverrideApplyObserver deny{&refusal,Probe::Before,Probe::After};
      witness.override_apply=&deny;
      bool threw=false,unknown=false;
      {
        observation::Scope requests;
        UBlockMergeRegistry owner;
        try {owner.Rebuild(packs,nullptr,16,&witness);}
        catch (const std::bad_alloc &) {threw=true;unknown=!owner.GetMutableSourceCertificate().known;}
      }
      const auto denied=observation::Snapshot();
      const auto &f=refusal.events[0];
      check(threw&&unknown&&refusal.denial_applied&&refusal.count==1&&f.finished&&!f.success&&
          f.final_length==oldStem.size()&&f.final_capacity==15&&f.is_exact_default&&f.before_live==f.after_live&&
          denied.refusals==1&&!denied.live&&!denied.blocks,
          "real first target stem allocation refusal preserves old face and retires local owners");
      report["refusal"]=refusal.Rows();
      report["refusal_requests"]=denied.refusals;

      UBlockMergeRegistry retry;
      retry.Rebuild(packs,nullptr,16);
      check(payload(retry)&&retry.GetMutableSourceCertificate().known,"fresh exact Rebuild retry restores all payloads and source");

      write(jsonFile,"{");
      Probe unsupported;
      const MergeOverrideApplyObserver malformed{&unsupported,Probe::Before,Probe::After};
      witness.override_apply=&malformed;
      UBlockMergeRegistry poisoned;
      poisoned.Rebuild(packs,nullptr,16,&witness);
      const auto &u=unsupported.events[0];
      check(payload(poisoned)&&!poisoned.GetOverrideFileSource().supported&&!poisoned.GetMutableSourceCertificate().known&&
          unsupported.count==1&&u.finished&&u.success&&u.source.namespaced&&!u.source.supported&&
          !u.source.map.map_children_upper&&!u.source.additional&&!u.source.compound,
          "unsupported earlier logical input leaves the later actual YAML assignment unqualified");
      report["unsupported"]=unsupported.Rows();
    }
  }
  catch (const std::exception &error)
  {
    report["exception"]=error.what();
    check(false,"fixture completed");
  }
  report["failures"]=failures;
  report["status"]=failures?"FAIL":"PASS_SCOPED_OVERRIDE_APPLICATION_SOURCE";
  std::ofstream file(output,std::ios::binary);
  file<<report.dump(2)<<'\n';
  file.close();
  return !file||failures?1:0;
}

} // namespace cutum::merge_override_apply_fixture
