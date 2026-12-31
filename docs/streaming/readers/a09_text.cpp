// Isolated Release adapter test. All directory inputs belong to the fixture.
#define NOMINMAX
#include "App/Platform/Log.h"
#include "Core/Memory/GlogResourceSource.h"
#include <glog/logging.h>
#include <io.h>
#include "utilities.h"
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <stdexcept>
using namespace cutum;
using Json=nlohmann::json;
using F=GlogResourceField;

#define require(ok) do { if(!(ok)) throw std::runtime_error("failed " #ok); } while(false)
static size_t add(size_t a,size_t b) {
    if(b>SIZE_MAX-a) throw std::overflow_error("size");
    return a+b;
}
static size_t storage(size_t capacity) {
    if(capacity<=15) return 0;
    const auto n=add(capacity,1);
    return n>=4096 ? add(n,39) : n;
}
static size_t fresh(size_t length) {return storage(length|size_t{15});}
static GlogResourceCensus census() {
    GlogResourceCensus s{};
    require(CubatariumGlogResourceSource(s.data(),s.size()));
    require(GlogValue(s,F::ProcessStringSlots)==9 && !GlogValue(s,F::Overflow));
    return s;
}
static const char* text(const char* key) {
    const auto p=std::getenv(key);
    return p?p:"";
}
static size_t flags() {
    size_t result=0;
    for(const auto p:{&FLAGS_log_dir,&FLAGS_log_link,&FLAGS_logmailer,&FLAGS_alsologtoemail,
                      &FLAGS_log_backtrace_at,&FLAGS_vmodule})
        result=add(result,storage(p->capacity()));
    return result;
}
static const char *expectedDir,*expectedName;
static bool seen=false;
static void refuse(std::ostream&,const google::LogMessage&,void*) {
    seen=FLAGS_log_dir==expectedDir && google::ProgramInvocationShortName()==expectedName;
    throw std::bad_alloc{};
}
static Json run(const char* arg,const std::string& mode) {
    const auto& user=google::MyUserName();
    const auto* username=std::getenv("USERNAME");
    require(user==(username?username:"invalid-user"));
    const auto userBytes=fresh(user.size());
    require(storage(user.capacity())==userBytes);
    const auto* userData=user.data();
    const auto before=census();
    const char* old=std::getenv("GLOG_log_dir");
    if(!old)old=*text("GOOGLE_LOG_DIR")?text("GOOGLE_LOG_DIR"):text("TEST_TMPDIR");
    require(FLAGS_log_dir==old);
    const auto initial=flags();
    require(initial==GlogValue(before,F::ProcessStringRequests));
    require(initial==GlogValue(before,F::RetainedRequests));
    require(!GlogValue(before,F::Destinations));
    const auto prior=storage(FLAGS_log_dir.capacity());
    require(prior==fresh(std::strlen(old)));
    const auto other=initial-prior;
    Json result={{"user_size",user.size()},{"user_request",userBytes},{"old_request",prior},
                 {"other_flags",other},{"entry",initial},{"phases",Json::array()}};
    if(mode=="width")return result;
    std::string longName="folder/abcdefghijklmnop_game.exe";
    const char* name=mode=="argv"?arg:mode=="null"?nullptr:mode=="long"?longName.c_str():"game";
    expectedName=name?google::const_basename(name):nullptr;
    const size_t nameLength=name?std::strlen(expectedName):10;
    const auto exe=std::filesystem::path(arg);
    const bool standard=mode=="default";
    if(standard)require(exe.is_absolute() && exe.parent_path()==std::filesystem::current_path().parent_path()
                         && !std::filesystem::exists(exe.parent_path()/"logs"));
    const std::string first=standard?(exe.parent_path()/"logs").string():"abcde_012345678901234567890123456789/";
    result["first_length"]=first.size();
    // Same MSVC concatenation order as LogFileObject::Write. Enumerate
    // lengths only. GetComputerNameA receives MAX_COMPUTERNAME_LENGTH+1.
    const auto baseRequest=[&](const std::string& dir,size_t host,const char* severity){
        std::string cached=dir.back()=='/'?std::string(dir):dir+"/";
        std::string stripped(nameLength,'a'), hostname(host,'h');
        std::string uid(user.empty()?12:user.size(),'u');
        stripped=stripped+'.'+hostname+'.'+uid+".log."+severity+'.';
        const auto full=cached+"/"+stripped;
        return storage(full.capacity());
    };
    const std::array<std::string,3> dirs{first,"short","0123456789abcdef"};
    auto upper=std::max({GlogValue(before,F::MaxStringRequest),fresh(first.size()+1),fresh(nameLength),size_t{32}});
    for(const auto& dir:dirs)for(size_t host=0;host<=15;++host)
        for(auto severity:{"INFO","WARNING","ERROR","FATAL"})
            upper=std::max(upper,baseRequest(dir,host,severity));
    result["string_upper"]=upper;
    GlogResourceDomain domain{0,1,upper,0,true,true};
    const auto budget=BoundGlogResources(before,domain);
    require(budget.supported && !budget.overflow);
    const auto serial=add(add(budget.configuration_peak_upper,userBytes),prior);
    result["selected_serial_upper"]=serial;
    auto bad=domain;bad.history_known=false;
    require(!BoundGlogResources(before,bad).supported);
    bad=domain;bad.string_request_upper=SIZE_MAX;
    require(BoundGlogResources(before,bad).overflow);
    bool rejected=false;
    try{(void)fresh(SIZE_MAX);}catch(const std::overflow_error&){rejected=true;}
    require(rejected);
    if(mode=="long"){
        require(prior>0);
        const auto* ptr=FLAGS_log_dir.data();
        expectedDir=first.c_str();
        require(!_putenv_s("CUBATARIUM_LOG_DIR",expectedDir));
        google::InstallPrefixFormatter(refuse,nullptr);
        bool failed=false;
        try{CubatariumInitLogging(name,false);}catch(const std::bad_alloc&){failed=true;}
        require(failed && seen && !google::IsGoogleLoggingInitialized());
        require(FLAGS_log_dir.data()==ptr && storage(FLAGS_log_dir.capacity())==prior && census()==before);
        result["restored"]=true;
    }
    for(const auto& dir:dirs){
        if(standard && dir==first)require(!std::getenv("CUBATARIUM_LOG_DIR"));
        else require(!_putenv_s("CUBATARIUM_LOG_DIR",dir.c_str()));
        const auto previous=storage(FLAGS_log_dir.capacity());
        const auto activeUpper=add(add(budget.configuration_peak_upper,userBytes),previous);
        CubatariumInitLogging(name,false);
        require(google::IsGoogleLoggingInitialized());
        if(name)require(google::ProgramInvocationShortName()==expectedName);
        else require(std::string(google::ProgramInvocationShortName())=="Cubatarium");
        require(FLAGS_log_dir==dir && storage(FLAGS_log_dir.capacity())==fresh(dir.size()));
        const auto active=census();
        CubatariumInitLogging("ignored",true);
        require(active==census() && !FLAGS_alsologtostderr);
        const auto q=[&](F f){return GlogValue(active,f);};
        require(q(F::ProcessStringRequests)==flags() && flags()==other+fresh(dir.size()));
        require(q(F::Destinations)>0 && q(F::OpenFiles)>0 && q(F::DirectoryCount)==1);
        require(q(F::Destinations)==1);
        bool matched=false;
        for(size_t host=0;host<=15;++host)
            matched|=q(F::DestinationStringRequests)==fresh(nameLength)+baseRequest(dir,host,"INFO");
        require(matched);
        result["destinations"].push_back(q(F::DestinationStringRequests));
        require(q(F::DirectoryStringRequests)==fresh(dir.size()+(dir.back()=='/'?0:1)));
        auto actual=BoundGlogResources(active,domain);
        require(actual.supported && !actual.overflow && actual.retained_upper==budget.retained_upper);
        require(add(add(q(F::RetainedRequests),userBytes),previous)<=activeUpper);
        bad=domain;bad.directory_capacity_upper=0;
        require(!BoundGlogResources(active,bad).supported);
        CubatariumShutdownLogging();
        CubatariumShutdownLogging();
        const auto retired=census();
        require(!google::IsGoogleLoggingInitialized() && user.data()==userData && storage(user.capacity())==userBytes);
        require(!GlogValue(retired,F::DirectoryCount) && !GlogValue(retired,F::Destinations));
        require(GlogValue(retired,F::RetainedRequests)==flags());
        result["phases"].push_back({{"old",previous},{"directory",fresh(dir.size())},{"active",q(F::RetainedRequests)},
            {"shutdown",flags()},{"serial_upper",activeUpper},{"user_once",userBytes},{"name_request",fresh(nameLength)}});
    }
    return result;
}
int main(int argc,char** argv){
    if(argc!=2)return 2;
    try{
        auto report=run(argv[0],argv[1]);
        std::ofstream out("report.json");out<<report.dump(2);
        return out?0:3;
    }catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}
}
