// Isolated translation unit. Use the actual internal adapter without exporting a game API.
#include "Test/OrdinaryNewObservation.h"
#include "adapter.cpp"
#include <nlohmann/json.hpp>
namespace fs=std::filesystem;
using Json=nlohmann::json;

static void check(bool ok){if(!ok)throw std::runtime_error("prune assertion");}
static void create(const fs::path& file,fs::file_time_type time){
    std::ofstream out(file);out<<"fixture";out.close();check(bool(out));
    fs::last_write_time(file,time);
}

static Json run(int count,const std::string& kind){
    const auto now=fs::file_time_type::clock::now();
    const auto root=fs::path("isolated_log_fixture");
    check(!fs::exists(root));
    check(!_putenv_s("CUBATARIUM_LOG_DIR","isolated_log_fixture"));
    check(cutum::LogsDirectory()==root);
    std::vector<fs::path> paths;
    const bool tie=kind=="tie";
    if(count){
        check(fs::create_directory(root));
        for(int i=0;i<count;++i){
            const auto prefix=kind=="long"?std::string(108,'p'):"normal";
            paths.push_back(root/(prefix+std::to_string(10000+i)+".log"));
        }
        for(int i=0;i<count;++i){
            const int index=(i*37)%count;
            create(paths[index],now-std::chrono::seconds(tie?1:index+1));
        }
    }
    const char* names[]={"a.dmp","b.log","c.jsonl","d.log.e","Cubatarium.fixture","perf_case"};
    if(kind=="mixed"){
        for(auto name:names){
            create(root/name,now-std::chrono::hours(24*15));
            create(root/("perf_recent_"+std::string(name)),now-std::chrono::hours(24*13));
        }
        create(root/"keep.txt",now-std::chrono::hours(24*17));
        fs::create_directory(root/"folder.log");
        create(root/"folder.log"/"child.log",now-std::chrono::hours(24*17));
    }
    {
        observation::Scope scope;
        cutum::EnsureLogsDirectory();
        cutum::PruneOldLogs();
        auto directory=cutum::LogsDirectory().string();
        check(directory=="isolated_log_fixture");
    }
    const auto c=observation::Snapshot();
    check(!c.live && !c.blocks && !c.active && fs::is_directory(root));
    int kept=0;
    for(int i=0;i<count;++i){
        bool exists=fs::exists(paths[i]);kept+=exists;
        check(tie || exists==(i<50));
    }
    check(kept==std::min(count,50));
    if(kind=="mixed"){
        for(auto name:names){
            check(!fs::exists(root/name));
            check(fs::exists(root/("perf_recent_"+std::string(name))));
        }
        check(fs::exists(root/"keep.txt") && fs::exists(root/"folder.log"/"child.log"));
    }
    return {{"count",count},{"kind",kind},{"kept",kept},{"peak",c.peak},{"live",c.live},
            {"blocks",c.blocks},{"attempts",c.attempts},{"max_request",c.max_request}};
}
int main(){
    try{
        Json rows=Json::array();
        const auto initial=fs::current_path();
        auto test=[&](int count,const std::string& kind){
            const auto folder=initial/(kind+std::to_string(count));
            check(fs::create_directory(folder));
            fs::current_path(folder);
            auto result=run(count,kind);
            std::cout<<result.dump()<<std::endl;
            rows.push_back(result);
            fs::current_path(initial);
        };
        for(int n:{0,49,50,51,128,1024})test(n,"size");
        test(1,"mixed");test(70,"tie");test(128,"long");
        std::ofstream out("report.json");out<<rows.dump(2);return out?0:2;
    }catch(const std::exception& e){std::cerr<<e.what()<<std::endl;return 1;}
}
