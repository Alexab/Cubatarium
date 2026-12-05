#pragma once
#include "Test/Native/RelitTrustedStickyCases.h"
#include "Core/FrameDeadline.h"
#include "World/IO/ChunkStorageService.h"
#include <fstream>
#include <iterator>

namespace cutum::relit_invalid_restore_fixture
{
using Shared=RelitTrustedStickyCases;using Native=ColumnRecordNativeWriterProbe;
using Json=nlohmann::json;using Path=std::filesystem::path;

inline std::string Read(const Path &path)
{
  Native::Require(std::filesystem::file_size(path)<=kMaxColumnLightBytes,"bounded own fixture artifact");
  std::ifstream file(path,std::ios::binary);
  Native::Require(bool(file),"open exact own fixture artifact");
  std::string bytes{std::istreambuf_iterator<char>(file),std::istreambuf_iterator<char>()};
  Native::Require(!file.bad(),"read exact own fixture artifact");return bytes;
}
inline void Write(const Path &path,const std::string &bytes)
{
  std::ofstream file(path,std::ios::binary|std::ios::trunc);file.write(bytes.data(),static_cast<std::streamsize>(bytes.size()));
  file.close();Native::Require(bool(file),"write exact own fixture artifact");
}
inline void Save(Shared::Fixture &f,const Path &root,bool opened,Json &trace)
{
  Json physical;Native::ConfigureEnclosure(f.physical,opened?"relit-bright":"relit-dark",LightingMode::Full,physical);
  auto &w=f.physical.world;auto &io=Native::Persistence(w);
  // This control exercises the ordinary synchronous recovery consumer. The
  // original Standard/Consume notification profiles remain unchanged.
  auto settings=w.GetProceduralSettings();settings.AsyncRelight=false;w.SetProceduralSettings(settings,false);
  Native::EnableFixturePersistence(f.physical,root);Shared::Drain(f);
  w.NotePendingLightBeforeMesh({0,0,0},-64,-17,"invalid-restore-source-save");
  Native::NotifyEnclosure(f.physical,true,true,true);Shared::Drain(f);
  Native::Require(io.IsColumnLightComplete({0,0}),"actual Full source authorizes complete metadata");
  Native::Require(io.RequestAsyncTerrainColumnSave(w,{0,0,0}),"actual Full column save admitted");Shared::Drain(f);
  trace={{"physical",physical},{"source",Shared::State(f)},{"save_acknowledged",io.IsAsyncChunkIoQuiescent()}};
  Native::Require(trace["save_acknowledged"]&&io.IsColumnLightComplete({0,0}),"actual source save ACK and current coverage");
}
inline Json &Middle(Json &document)
{
  Native::Require(document.at("fields").size()==3,"actual three saved receipt rows");
  for(auto &row:document["fields"])if(row.at("coord")==Json::array({0,-3,0}))return row;
  throw std::runtime_error("actual middle saved receipt exists");
}
inline Json Run(const std::string &kind,const Path &report)
{
  Json out={{"schema","b03-c04-real-invalid-restore.v1"},{"status","FAIL"},{"case",kind},
    {"C04_complete",false},{"C06_complete",false},{"B03_complete",false}};
  const auto started=std::chrono::steady_clock::now();
  try
  {
    Native::Require(kind=="missing"||kind=="corrupt"||kind=="foreign","finite original invalid-restore case");
    Native::Deadline deadline;Shared::Fixture f;const Path root(report.string()+".data"),evidence(report.string()+".inputs");
    Native::Require(std::filesystem::create_directories(evidence),"fresh own input archive");
    Save(f,root,false,out["source_save"]);auto &w=f.physical.world;auto &io=Native::Persistence(w);
    const Path receipt=UChunkStorageService::ColumnLightFilePath(root.string(),{0,0,0});
    const Path metadata=root/"column_light.json";const auto receipt_before=Read(receipt),metadata_before=Read(metadata);
    auto document=Json::parse(receipt_before);Middle(document);
    const auto flags=Json::parse(metadata_before);bool saved_complete=false;
    for(const auto &column:flags.at("complete"))saved_complete|=column==Json::array({0,0});
    Native::Require(saved_complete,"actual saved legacy complete flag present");
    Write(evidence/"receipt-before.json",receipt_before);Write(evidence/"metadata-before.json",metadata_before);
    UChunkStorageService paths;std::array<Path,3> frames;std::array<std::string,3> frame_bytes;
    Json frame_evidence=Json::array();
    for(size_t n=0;n<3;++n)
    {
      frames[n]=paths.ChunkFilePath(root.string(),{0,int(n)-4,0},ChunkDiskFormat::Binary);frame_bytes[n]=Read(frames[n]);
      const auto archive=evidence/("frame-"+std::to_string(n)+".cchk");Write(archive,frame_bytes[n]);
      frame_evidence.push_back({{"source",frames[n].string()},{"archive",archive.string()}});
    }
    out["input_archives"]={{"root",root.string()},{"evidence",evidence.string()},{"receipt",receipt.string()},
      {"metadata",metadata.string()},{"binary_frames",frame_evidence}};
    if(kind=="missing")Native::Require(std::filesystem::remove(receipt),"remove only own optional receipt document");
    else
    {
      if(kind=="corrupt")Middle(document)["checksum"]=Middle(document).at("checksum").get<uint64_t>()^uint64_t{1};
      else
      {
        Shared::Fixture donor;const Path donor_root(report.string()+".donor");Save(donor,donor_root,true,out["donor_save"]);
        const auto donor_bytes=Read(UChunkStorageService::ColumnLightFilePath(donor_root.string(),{0,0,0}));
        auto donor_document=Json::parse(donor_bytes);auto &row=Middle(donor_document);auto &target=Middle(document);
        Native::Require(row.at("profile")==target.at("profile")&&row.at("configuration")==target.at("configuration")&&
          row.at("light_signature")==target.at("light_signature")&&row.at("inputs")!=target.at("inputs"),
          "independently saved donor has the same contract and different real geometry input");
        Write(evidence/"donor-receipts.json",donor_bytes);target=row;
        out["independent_foreign_input"]={{"saved_and_acknowledged",true},{"same_profile_catalog_configuration",true},{"different_actual_geometry",true}};
      }
      Write(receipt,document.dump());Write(evidence/"receipt-after.json",Read(receipt));
    }
    bool unchanged=Read(metadata)==metadata_before;
    for(size_t n=0;n<3;++n)unchanged&=Read(frames[n])==frame_bytes[n];
    Native::Require(unchanged,"optional receipt mutation preserves exact actual binary geometry and complete metadata");
    out["metadata_and_all3_binary_frames_unchanged"]=unchanged;
    auto &manager=w.GetBlockWorld().GetChunkManager();const auto before_incarnation=manager.GetChunk(f.physical.coord)->GetIncarnation();
    for(int cy=-4;cy<=-2;++cy)manager.RemoveChunk({0,cy,0});w.ClearColumnEmergeState({0,0});
    const auto trusted_before=w.GetPhysicsTelemetry().DiskLightTrustedN;
    Native::Require(io.RequestAsyncTerrainColumnLoad(w,{0,0,0},4242)==TerrainColumnRead::Pending,"actual original disk load admission");Shared::Drain(f);
    auto loaded=Shared::State(f);const bool recovery_owner=io.IsTerrainColumnRelightQueued({0,0});
    const auto trusted_delta=w.GetPhysicsTelemetry().DiskLightTrustedN-trusted_before;
    const auto *chunk=manager.GetChunk(f.physical.coord);
    out["after_actual_load"]=loaded;out["actual_recovery_FIFO_owner"]=recovery_owner;out["disk_trusted_delta"]=trusted_delta;
    out["incarnation_changed"]=chunk&&chunk->GetIncarnation()!=before_incarnation;
    Native::Require(!io.IsTerrainColumnDiskLoadPending({0,0,0})&&out["incarnation_changed"]&&
      loaded["data_preserved"]&&loaded["predecessor_preserved"]&&!bool(loaded["current_column_light"])&&
      !bool(loaded["disk_light_complete"])&&!bool(loaded["sticky"])&&!trusted_delta&&recovery_owner,
      "actual invalid optional cache never grants Full trust and retains data predecessor and real recovery owner");
    // Consume the actual FIFO obligation. No direct fixture calculation or
    // manual readiness/sticky update is allowed after this public load.
    size_t recovery_ticks=0;const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    do
    {
      UFrameDeadline::Get().BeginFrame(50);io.DrainTerrainColumnRelights(w,1);++recovery_ticks;
      if(w.HasCurrentColumnLightCoverage({0,0},-64,-17))break;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }while(std::chrono::steady_clock::now()<end);
    out["recovery_ticks"]=recovery_ticks;out["after_actual_recovery"]=Shared::State(f);
    Native::Require(w.HasCurrentColumnLightCoverage({0,0},-64,-17)&&!io.IsTerrainColumnRelightQueued({0,0}),
      "ordinary actual FIFO consumer recomputes current Full coverage and consumes target obligation");
    f.physical.current_light=manager.GetChunk(f.physical.coord)->GetLightFieldRevision();
    out["consumer"]=Shared::Consume(f);Native::Require(out["consumer"]["complete"],"actual recovery current publication and maintenance retirement");
    for(size_t n=0;n<3;++n)Native::Require(Read(frames[n])==frame_bytes[n],"recovery retains saved terrain frames");
    out["elapsed_ms"]=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count();
    Native::Require(double(out["elapsed_ms"])<10000,"original invalid-restore physical completion deadline");
    out["status"]="PASS_ORIGINAL_INVALID_RESTORE_REQUIRES_LOG_JOIN_AND_FULL_C04";
  }
  catch(const std::exception &error){out["exception"]=error.what();}
  return out;
}
}
