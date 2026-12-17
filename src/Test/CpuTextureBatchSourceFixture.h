#pragma once
#include "Test/CpuTextureBaseSourceFixture.h"
namespace cutum::cpu_texture_batch_source_fixture
{
using Json=nlohmann::json;using Batch=UTextureCubeStorage::AtlasDecodeBatch;using Atlas=UTextureCubeStorage::CubeAtlasPixels;namespace tf=texture_construction_fixture;
inline bool Matches(const Atlas &atlas,const tf::Image &image)
{
  if(atlas.Width!=image.w*6||atlas.Height!=image.h||atlas.Frames!=1||atlas.Rgba.size()!=image.rgba.size()*6)return false;
  for(int y=0;y<image.h;++y)for(int face=0;face<6;++face)for(int x=0;x<image.w;++x)for(int c=0;c<4;++c)
    if(atlas.Rgba[(y*image.w*6+face*image.w+x)*4+c]!=image.rgba[(y*image.w+x)*4+c])return false;
  return true;
}
inline int Run(const char *reportPath)
{
  const std::filesystem::path output(reportPath);if(std::filesystem::exists(output))return 2;Json report={{"schema","cpu-texture-batch-source.v1"},{"cases",Json::array()}};size_t failures=0;
  const auto check=[&](const char *id,bool good){report["cases"].push_back({{"id",id},{"pass",good}});if(!good)++failures;};
  try{
    const auto folder=output.parent_path()/(output.stem().string()+"-owned-files");if(!std::filesystem::create_directory(folder))throw std::runtime_error("fresh decoded source files");
    const auto file=folder/"image.ppm",invalid=folder/"negative.ppm";const auto image=tf::Pixels(2,2,33),replacement=tf::Pixels(2,2,133);tf::Ppm(file,image);{std::ofstream stream(invalid);stream<<"not image data";}
    auto bases=std::make_shared<UTextureBaseStorage>();bases->Register("file",file.string());bases->Register("alias",file.string());bases->Register("negative",invalid.string());UTextureCubeStorage builder(bases);
    const std::vector<std::string> names{"file","alias","file","alias","file","alias"},bad(6,"negative");
    Batch boundary;const auto first=builder.BuildCubeAtlasPixels("boundary",names,0,boundary),second=builder.BuildCubeAtlasPixels("boundary",names,0,boundary);const auto declared=boundary.GetInputSourceSnapshot();
    report["boundary_checks"]=Json::array({{{"check","ordinary_full_atlas_pixels"},{"pass",Matches(first,image)}},{{"check","repeated_full_atlas_pixels"},{"pass",Matches(second,image)}},{{"check","actual_decoded_row_source_known"},{"pass",declared.payload.supported&&!declared.payload.overflow}}});
    if(!Matches(first,image)||!Matches(second,image)||!declared.payload.supported||declared.payload.overflow){report["status"]="FAIL_BOUNDARY";report["failures"]=1;report["remaining"]="NOT_RUN_EXPECTED_CONTROL_BOUNDARY";std::ofstream stream(output);stream<<report.dump(2)<<'\n';return 1;}
    boundary.Clear();check("B01",true);
    bool exact=false,hit=false,alias=false,retired=false;size_t ordinary{},decoder{},sourceBytes{},attempts{},revision{};std::optional<Batch> cache;auto ledger=std::make_shared<UStbiAllocationLedger>();
    {observation::Scope epoch;UStbiAllocationScope active(ledger);cache.emplace();auto atlas=builder.BuildCubeAtlasPixels("observed",names,0,*cache);const bool pixels=Matches(atlas,image);atlas={};const auto current=cache->GetInputSourceSnapshot();ordinary=observation::Snapshot().live;decoder=ledger->GetSnapshot().live_request_bytes;sourceBytes=current.payload.requested;revision=current.revision;attempts=ledger->GetSnapshot().allocation_attempts;
      exact=pixels&&current.payload.supported&&!current.payload.overflow&&current.decoder_request_bytes==decoder&&sourceBytes==ordinary+decoder;
      const auto again=builder.BuildCubeAtlasPixels("repeat",names,0,*cache);hit=Matches(again,image)&&ledger->GetSnapshot().allocation_attempts==attempts&&cache->GetInputSourceSnapshot().revision==revision;
      tf::BatchSourceInspector inspected;cache->InspectStorage(inspected);alias=inspected.entries==1&&ledger->GetSnapshot().live_allocations==1;
    }
    cache.reset();retired=!observation::Snapshot().live&&!observation::Snapshot().blocks&&!ledger->GetSnapshot().live_request_bytes;
    check("B02",hit);check("B03",exact&&retired);check("B04",alias&&retired);report["retained"]={{"ordinary",ordinary},{"decoder",decoder},{"source",sourceBytes},{"decoder_attempts",attempts},{"retired",retired}};
    bool negative=false,cleared=false;size_t negativeBytes{},clearBytes{};{
      auto emptyLedger=std::make_shared<UStbiAllocationLedger>();std::optional<Batch> memo;
      {observation::Scope epoch;UStbiAllocationScope active(emptyLedger);memo.emplace();const auto absent=builder.BuildCubeAtlasPixels("negative",bad,0,*memo);const auto snapshot=memo->GetInputSourceSnapshot();negativeBytes=snapshot.payload.requested;
        negative=absent.Rgba.empty()&&snapshot.payload.supported&&!snapshot.decoder_request_bytes&&!emptyLedger->GetSnapshot().live_request_bytes&&negativeBytes==observation::Snapshot().live;
        const auto before=memo->GetInputSourceSnapshot().revision;memo->Clear();const auto clean=memo->GetInputSourceSnapshot();clearBytes=clean.payload.requested;cleared=clean.payload.supported&&!clean.decoder_request_bytes&&clean.revision!=before&&clearBytes==observation::Snapshot().live;
      }
      memo.reset();negative=negative&&!observation::Snapshot().live&&!observation::Snapshot().blocks;cleared=cleared&&!observation::Snapshot().live;
    }check("B05",negative&&cleared);report["negative"]={{"pass",negative&&cleared},{"retained",negativeBytes},{"clear_retained_buckets",clearBytes}};
    bool isolation=false;{Batch oldBatch;const auto old=builder.BuildCubeAtlasPixels("old",names,0,oldBatch);tf::Ppm(file,replacement);const auto same=builder.BuildCubeAtlasPixels("same",names,0,oldBatch);Batch fresh;const auto newer=builder.BuildCubeAtlasPixels("new",names,0,fresh);isolation=Matches(old,image)&&Matches(same,image)&&Matches(newer,replacement)&&oldBatch.GetInputSourceSnapshot().payload.supported&&fresh.GetInputSourceSnapshot().payload.supported;}
    tf::Ppm(file,image);check("B06",isolation);
    Batch queried;{auto value=builder.BuildCubeAtlasPixels("query",names,0,queried);if(!Matches(value,image))throw std::runtime_error("query prerequisite pixels");}
    bool zero=false;{observation::Scope epoch(0);const auto value=queried.GetInputSourceSnapshot();zero=value.payload.supported&&value.decoder_request_bytes>0&&!observation::Snapshot().attempts;}
    queried.Clear();check("B07",zero&&!observation::Snapshot().live&&!observation::Snapshot().blocks);
    std::optional<Batch> baselineBatch;auto baselineLedger=std::make_shared<UStbiAllocationLedger>();observation::Counts baseline;
    {observation::Scope epoch;UStbiAllocationScope active(baselineLedger);baselineBatch.emplace();auto atlas=builder.BuildCubeAtlasPixels("baseline",names,0,*baselineBatch);baseline=observation::Snapshot();if(!Matches(atlas,image))throw std::runtime_error("refusal baseline pixels");}
    const auto decoderBaseline=baselineLedger->GetSnapshot();baselineBatch.reset();bool allRetired=!observation::Snapshot().live&&!observation::Snapshot().blocks&&!baselineLedger->GetSnapshot().live_request_bytes;
    bool ordinaryRefusal=false;{
      auto failuresLedger=std::make_shared<UStbiAllocationLedger>();std::optional<Batch> partial;bool caught=false;
      {observation::Scope epoch(baseline.attempts-1);UStbiAllocationScope active(failuresLedger);try{partial.emplace();auto atlas=builder.BuildCubeAtlasPixels("refused",names,0,*partial);}catch(const std::bad_alloc &){caught=true;}}
      const auto current=partial?partial->GetInputSourceSnapshot():CpuTextureInputSourceSnapshot{};const bool safe=!partial||(current.payload.supported&&current.payload.requested==observation::Snapshot().live+failuresLedger->GetSnapshot().live_request_bytes);partial.reset();const bool cleanup=!observation::Snapshot().live&&!observation::Snapshot().blocks&&!failuresLedger->GetSnapshot().live_request_bytes;
      auto retryLedger=std::make_shared<UStbiAllocationLedger>();std::optional<Batch> retry;bool values=false;{observation::Scope epoch;UStbiAllocationScope active(retryLedger);retry.emplace();auto atlas=builder.BuildCubeAtlasPixels("retry",names,0,*retry);values=Matches(atlas,image)&&retry->GetInputSourceSnapshot().payload.supported;}
      retry.reset();ordinaryRefusal=baseline.attempts>0&&caught&&safe&&cleanup&&values&&!observation::Snapshot().live&&!retryLedger->GetSnapshot().live_request_bytes;
      report["ordinary_refusal"]={{"pass",ordinaryRefusal},{"attempts",baseline.attempts},{"offset",baseline.attempts-1},{"caught",caught},{"safe_current_cache",safe},{"retry",values},{"retired",cleanup}};
    }check("B08",ordinaryRefusal);
    bool decoderRefusal=false;{
      auto failuresLedger=std::make_shared<UStbiAllocationLedger>(SIZE_MAX,decoderBaseline.allocation_attempts-1);std::optional<Batch> partial;bool semantics=false;
      {observation::Scope epoch;UStbiAllocationScope active(failuresLedger);partial.emplace();const auto atlas=builder.BuildCubeAtlasPixels("decoder_refusal",names,0,*partial);const auto current=partial->GetInputSourceSnapshot();semantics=atlas.Rgba.empty()&&failuresLedger->GetSnapshot().refusals>0&&current.payload.supported&&!current.decoder_request_bytes&&current.payload.requested==observation::Snapshot().live;}
      partial.reset();const bool cleanup=!observation::Snapshot().live&&!observation::Snapshot().blocks&&!failuresLedger->GetSnapshot().live_request_bytes;
      auto retryLedger=std::make_shared<UStbiAllocationLedger>();std::optional<Batch> retry;bool values=false;{observation::Scope epoch;UStbiAllocationScope active(retryLedger);retry.emplace();const auto atlas=builder.BuildCubeAtlasPixels("decoder_retry",names,0,*retry);values=Matches(atlas,image)&&retry->GetInputSourceSnapshot().payload.supported;}
      retry.reset();decoderRefusal=decoderBaseline.allocation_attempts>0&&semantics&&cleanup&&values&&!observation::Snapshot().live&&!retryLedger->GetSnapshot().live_request_bytes;report["decoder_refusal"]={{"pass",decoderRefusal},{"attempts",decoderBaseline.allocation_attempts},{"offset",decoderBaseline.allocation_attempts-1},{"negative_cache_semantics",semantics},{"retry",values},{"retired",cleanup}};
    }check("B09",decoderRefusal&&allRetired);
    uint64_t maxRevision=UINT64_MAX;bool overflow=false;AdvanceCpuTextureRevision(maxRevision,overflow);NameStorageEnvelope huge{SIZE_MAX,true,false};NameStorageAdd(huge,1);const auto layout=UTextureCubeStorage::GetAtlasDecodeSourceLayout();
    check("B10",overflow&&maxRevision==UINT64_MAX&&huge.overflow&&!huge.supported&&sizeof(Atlas)==40&&sizeof(Batch)==112&&layout.control_request_bytes>0&&layout.control_request_bytes<=layout.control_request_upper);
    report["layout"]={{"atlas_public",sizeof(Atlas)},{"batch",sizeof(Batch)},{"batch_inline_delta",48},{"cache_node",layout.cache_node_bytes},{"decoder_control",layout.control_request_bytes}};check("B11",declared.payload.supported);
    const auto cp1=output.parent_path()/(output.stem().string()+"-CP1.json");check("B12",cpu_texture_base_source_fixture::Run(cp1.string().c_str())==0);report["CP1_original_CPU_report"]=cp1.string();
  }catch(const std::exception &e){++failures;report["exception"]=e.what();}
  report["status"]=failures?"FAIL":"PASS_SCOPED_CP2A_ACTUAL_BATCH_SOURCE";report["failures"]=failures;report["family_qualified"]=false;report["remaining_CP2"]="Owned atlas/legacy producers and typed controls remain C19/C21_partial/C22-C24/C26-C27";std::ofstream stream(output);stream<<report.dump(2)<<'\n';return !stream?2:failures?1:0;
}
} // namespace cutum::cpu_texture_batch_source_fixture
