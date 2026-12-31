#pragma once
#include "Test/CatalogInputFamilySourceFixture.h"
#include <sstream>
namespace cutum::managed_catalog_dom_source_fixture
{
using Json=nlohmann::json;namespace fs=std::filesystem;
inline Json Envelope(const NameStorageEnvelope &s)
{return {{"requested",s.requested},{"supported",s.supported},{"overflow",s.overflow}};}
inline int Run(const char *reportPath)
{
  if(!reportPath||!*reportPath)return 1;const fs::path output(reportPath);if(fs::exists(output))return 1;
  Json report={{"schema","managed-catalog-dom-source.v1"},{"checks",Json::array()}};size_t failures=0;
  const auto check=[&](bool good,const char *label){report["checks"].push_back({{"check",label},{"passed",good}});if(!good){++failures;if(!report.contains("first_failure"))report["first_failure"]=label;}};
  try
  {
    const std::string ordinaryText=R"({"name":"source","x":[1,true,null,{"q":"value"}],"x":[2,3]})";
    const auto expected=Json::parse(ordinaryText);std::istringstream a(ordinaryText),b(ordinaryText);
    auto ordinary=ParseCatalogSourceDocument(a,CatalogJsonKind::Pack);NameStorageEnvelope source;
    auto witnessed=ParseCatalogSourceDocument(b,CatalogJsonKind::Pack,true,nullptr,nullptr,&source);
    check(ordinary==expected,"ordinary parser preserves JSON values");
    check(witnessed==expected,"source-enabled parser preserves the same values");
    check(source.supported&&!source.overflow,"actual successful SAX producer emits a known current DOM source");report["normal_source"]=Envelope(source);
    report["layout"]={{"document",sizeof(CatalogJsonDocument)},{"json",sizeof(Json)},{"version_source",sizeof(CatalogInputVersionSource)},{"source_frame",sizeof(CatalogSourcedInputProfiles)}};
    if(source.supported&&!source.overflow)
    {
      Json wideObject=Json::object();for(size_t i=0;i<257;++i)wideObject["key_"+std::to_string(i)+std::string(35,'k')]=std::string(49,'v');
      const auto oldArray=Json(std::vector<std::string>(257,std::string(129,'x'))).dump();
      const std::string duplicate="{\"x\":"+oldArray+",\"x\":[1,2]}";
      std::vector<std::pair<std::string,std::string>> cases={
        {"null","null"},{"empty_object","{}"},{"empty_array","[]"},{"scalar_string","\"short\""},
        {"BOM_CRLF_unicode","\xEF\xBB\xBF{\r\n\"unicode\":\"\\uD83D\\uDE03\",\"number\":-1.25e2}"},
        {"long8193_string","\""+std::string(8193,'s')+"\""},{"wide257_object",wideObject.dump()},
        {"wide4097_array",Json(std::vector<int>(4097,7)).dump()},
        {"deep1024",std::string(1024,'[')+"0"+std::string(1024,']')},
        {"duplicate_large_to_small",duplicate},
        {"duplicate_nested_to_scalar","{\"x\":"+std::string(1024,'[')+"0"+std::string(1024,']')+",\"x\":false}"}};
      bool allExact=true,allRetired=true,noNew=true,deepQuiet=false,duplicateCompact=false;size_t duplicateAttempts=0;report["cases"]=Json::array();
      NameStorageEnvelope completed;size_t completedArena=0;
      for(const auto &[name,text]:cases)
      {
        const auto semantic=Json::parse(text);CatalogJsonDocument doc;NameStorageEnvelope body;observation::Counts enabled,disabled,end;size_t arena=0,retireAttempts=0;
        std::istringstream input(text);
        {observation::Scope epoch;doc=ParseCatalogSourceDocument(input,CatalogJsonKind::Pack,true,nullptr,nullptr,&body);enabled=observation::Snapshot();arena=doc.RetirementRequestedBytes();}
        const bool same=doc==semantic;const bool exact=body.supported&&!body.overflow&&same&&body.requested+arena==enabled.live;
        if(name=="duplicate_large_to_small"){duplicateAttempts=enabled.attempts;duplicateCompact=exact&&body.requested<1024;completed=body;completedArena=arena;}
        // Keep the original epoch attribution while refusing any new retirement
        // request. The destructor must use the already retained path only.
        observation::State.active=true;observation::State.fail_after=observation::State.attempts;
        const auto before=observation::State.attempts;doc=CatalogJsonDocument{};retireAttempts=observation::State.attempts-before;
        observation::State.active=false;observation::State.fail_after=SIZE_MAX;end=observation::Snapshot();
        const bool retired=!end.live&&!end.blocks&&!retireAttempts;allRetired=allRetired&&retired;if(name=="deep1024")deepQuiet=retired;
        std::istringstream plain(text);
        {observation::Scope epoch;doc=ParseCatalogSourceDocument(plain,CatalogJsonKind::Pack);disabled=observation::Snapshot();}
        doc=CatalogJsonDocument{};end=observation::Snapshot();allRetired=allRetired&&!end.live&&!end.blocks;allExact=allExact&&exact;noNew=noNew&&enabled.attempts==disabled.attempts;
        report["cases"].push_back({{"name",name},{"pass",exact&&retired&&enabled.attempts==disabled.attempts},{"source",Envelope(body)},{"arena",arena},{"live_observed",enabled.live},{"enabled_requests",enabled.attempts},{"disabled_requests",disabled.attempts},{"retirement_requests",retireAttempts}});
      }
      check(allExact,"all finite DOM bodies and retirement arenas equal retained ordinary requests");
      check(duplicateCompact,"duplicate replacement removes retired payload without using parser peaks");
      const auto saved=completed;
      std::istringstream unrelated("[1,2,3]");NameStorageEnvelope unrelatedSource;
      auto other=ParseCatalogSourceDocument(unrelated,CatalogJsonKind::Refs,true,nullptr,nullptr,&unrelatedSource);
      const bool stable=GetLastCatalogJsonSource().kind==CatalogJsonKind::Refs&&unrelatedSource.supported&&unrelatedSource.requested!=completed.requested&&
        saved.requested==completed.requested&&saved.supported==completed.supported&&saved.overflow==completed.overflow&&completedArena>0;
      check(stable,"unrelated parser calls cannot replace a completed same-call output");
      check(deepQuiet,"deep document retirement issues zero requests");
      const auto filePath=output.parent_path()/(output.stem().string()+"-owned.json");if(fs::exists(filePath))throw std::runtime_error("fresh managed DOM file required");
      {std::ofstream file(filePath,std::ios::binary);file<<ordinaryText;file.close();if(!file)throw std::runtime_error("write managed DOM fixture");}
      std::ifstream file(filePath,std::ios::binary);NameStorageEnvelope fileSource;auto fromFile=ParseAndCloseCatalogFileJson(file,CatalogJsonKind::Pack,true,nullptr,nullptr,&fileSource);
      const bool closed=!file.is_open()&&fromFile==expected&&fileSource.supported;
      {std::ofstream malformed(filePath,std::ios::binary|std::ios::trunc);malformed<<"{\"unfinished\":[";}
      std::ifstream broken(filePath,std::ios::binary);bool parseError=false;fileSource={123,true,false};try{(void)ParseAndCloseCatalogFileJson(broken,CatalogJsonKind::Pack,true,nullptr,nullptr,&fileSource);}catch(const Json::exception&){parseError=true;}
      check(closed&&parseError&&!broken.is_open()&&!fileSource.supported&&!fileSource.requested,"actual file parser closes on successful and exceptional exits");fs::remove(filePath);
      std::istringstream denied(duplicate);NameStorageEnvelope deniedSource{123,true,false};bool refused=false;observation::Counts refusedCounts;
      {observation::Scope epoch(duplicateAttempts?duplicateAttempts-1:0);try{(void)ParseCatalogSourceDocument(denied,CatalogJsonKind::Pack,true,nullptr,nullptr,&deniedSource);}catch(const std::bad_alloc&){refused=true;}refusedCounts=observation::Snapshot();}
      const auto afterDenied=observation::Snapshot();allRetired=allRetired&&!afterDenied.live&&!afterDenied.blocks;
      const bool deniedGood=duplicateAttempts>0&&refused&&refusedCounts.refusals==1&&!deniedSource.supported&&!deniedSource.requested&&!afterDenied.live&&!afterDenied.blocks;
      check(deniedGood,"real late parsing refusal clears output and retires partial data");
      std::istringstream retry(duplicate);NameStorageEnvelope retrySource;CatalogJsonDocument retryDoc;observation::Counts retried;
      {observation::Scope epoch;retryDoc=ParseCatalogSourceDocument(retry,CatalogJsonKind::Pack,true,nullptr,nullptr,&retrySource);retried=observation::Snapshot();}
      const bool retryGood=retryDoc==Json::parse(duplicate)&&retrySource.supported&&retrySource.requested==completed.requested&&retryDoc.RetirementRequestedBytes()==completedArena&&retried.attempts==duplicateAttempts;
      retryDoc=CatalogJsonDocument{};const auto afterRetry=observation::Snapshot();allRetired=allRetired&&!afterRetry.live&&!afterRetry.blocks;
      check(retryGood,"fresh identical parsing retry restores the exact source");
      check(noNew,"source bookkeeping adds zero allocation requests");
      NameStorageEnvelope underflow{1,true,false};detail::SubtractCatalogJsonSource(underflow,{2,true,false});
      check(!underflow.supported&&!underflow.requested,"checked source subtraction refuses underflow");
      check(allRetired,"all isolated observation epochs retire every request");
      report["refusal"]={{"baseline_requests",duplicateAttempts},{"offset",duplicateAttempts?duplicateAttempts-1:0},{"passed",deniedGood},{"output_cleared",!deniedSource.supported&&!deniedSource.requested},{"retry",retryGood}};
    }
  }catch(const std::exception &error){report["exception"]=error.what();check(false,"fixture completed");}
  report["failures"]=failures;report["status"]=failures?"FAIL":"PASS_SCOPED_MANAGED_DOM_PRODUCER_ONLY";
  report["scope"]="Actual same-call DOM birth/retirement source only. Mutable owner/path binding and ManagedFiles remain OPEN;accepted A02 families2/9 mask6/511 unchanged. Full S0-S6 remains OPEN.";
  std::ofstream out(output,std::ios::binary);out<<report.dump(2)<<'\n';out.close();return !out||failures?1:0;
}
} // namespace cutum::managed_catalog_dom_source_fixture
