#include "sim/mod_loader.hpp"
#include <algorithm>
#include <fstream>
#include <sstream>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace sim {
namespace {
struct Manifest {
    std::string id,version,factory,library;
    uint32_t api_version{};
    int load_priority{100};
    std::vector<std::string> dependencies;
    std::filesystem::path file;
    size_t info{};
};

std::string trim(std::string s) {
    const size_t first=s.find_first_not_of(" \t\r\n"); if(first==std::string::npos)return {};
    const size_t last=s.find_last_not_of(" \t\r\n"); s=s.substr(first,last-first+1);
    if(s.size()>1&&((s.front()=='\"'&&s.back()=='\"')||(s.front()=='\''&&s.back()=='\'')))s=s.substr(1,s.size()-2);
    return s;
}

bool parse_manifest(const std::filesystem::path& path,Manifest& out,std::string& error) {
    std::ifstream in(path); if(!in){error="cannot read manifest "+path.string();return false;} out.file=path;
    std::string line; size_t line_no=0;
    while(std::getline(in,line)) {
        ++line_no; const size_t comment=line.find('#'); if(comment!=std::string::npos)line.resize(comment);
        const size_t eq=line.find('='); if(eq==std::string::npos)continue;
        const std::string key=trim(line.substr(0,eq)),value=trim(line.substr(eq+1));
        if(key=="id")out.id=value;
        else if(key=="version")out.version=value;
        else if(key=="factory")out.factory=value;
        else if(key=="library")out.library=value;
        else if(key=="api_version") { try { out.api_version=uint32_t(std::stoul(value)); } catch(...) { error=path.string()+":"+std::to_string(line_no)+": api_version must be an integer";return false; } }
        else if(key=="load_priority") { try { out.load_priority=std::stoi(value); } catch(...) { error=path.string()+":"+std::to_string(line_no)+": load_priority must be an integer";return false; } }
        else if(key=="dependencies") {
            if(value.size()<2||value.front()!='['||value.back()!=']'){error=path.string()+":"+std::to_string(line_no)+": dependencies must be an array";return false;}
            std::string body=value.substr(1,value.size()-2); std::stringstream items(body); std::string item;
            while(std::getline(items,item,',')){item=trim(item);if(!item.empty())out.dependencies.push_back(trim(item));}
        }
    }
    if(out.id.empty()||out.version.empty()||out.api_version==0||(out.factory.empty()&&out.library.empty()))
        {error=path.string()+": required keys: id, version, api_version, and factory or library";return false;}
    return true;
}

#ifdef _WIN32
void* open_library(const std::filesystem::path& path,std::string& error) {
    HMODULE handle=LoadLibraryW(path.wstring().c_str());
    if(!handle)error="cannot load library "+path.string();
    return reinterpret_cast<void*>(handle);
}
void* load_symbol(void* handle,const char* name) {
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(handle),name));
}
void close_library(void* handle) { if(handle)FreeLibrary(reinterpret_cast<HMODULE>(handle)); }
#else
void* open_library(const std::filesystem::path& path,std::string& error) {
    void* handle=dlopen(path.c_str(),RTLD_NOW|RTLD_LOCAL);
    if(!handle){const char* message=dlerror();error="cannot load library "+path.string()+": "+(message?message:"unknown dlopen error");}
    return handle;
}
void* load_symbol(void* handle,const char* name) { return dlsym(handle,name); }
void close_library(void* handle) { if(handle)dlclose(handle); }
#endif

std::vector<std::filesystem::path> library_candidates(const Manifest& m,const std::vector<std::filesystem::path>& extra_paths) {
    std::vector<std::filesystem::path> bases;
    const std::filesystem::path directory=m.file.parent_path();
    if(std::filesystem::path(m.library).is_absolute()) bases.push_back(m.library);
    else {
        bases.push_back(directory/m.library);
        bases.push_back(directory/("lib"+m.library));
        for(const auto& extra:extra_paths) {
            bases.push_back(extra/m.library);
            bases.push_back(extra/("lib"+m.library));
        }
    }
#if defined(_WIN32)
    constexpr const char* extensions[]={"",".dll"};
#elif defined(__APPLE__)
    constexpr const char* extensions[]={"",".dylib",".so"};
#else
    constexpr const char* extensions[]={"",".so"};
#endif
    std::vector<std::filesystem::path> candidates;
    for(const auto& base:bases) {
        // A manifest may already name the exact file; in that case the empty
        // extension candidate is the only sensible first try.
        if(!base.has_extension()) for(const char* extension:extensions) candidates.push_back(base.string()+extension);
        else candidates.push_back(base);
    }
    return candidates;
}
}

ModLoader::~ModLoader() = default;

void ModLoader::register_factory(std::string key,Factory factory) { factories_[std::move(key)]=std::move(factory); }
void ModLoader::add_library_path(const std::filesystem::path& path) { library_paths_.push_back(path); }
void ModLoader::skip_id(std::string id) { skip_ids_.push_back(std::move(id)); }

bool ModLoader::load_directory(const std::filesystem::path& dir,World& world,std::string& error) {
    diagnostics_.clear(); mods_.clear(); load_order_.clear();

    std::error_code ec;
    if(!std::filesystem::exists(dir,ec)||!std::filesystem::is_directory(dir,ec)){error="mod directory does not exist: "+dir.string();return false;}

    std::vector<Manifest> manifests;
    for(std::filesystem::recursive_directory_iterator it(dir,ec),end;it!=end;it.increment(ec)) {
        if(ec){error="cannot scan mod directory: "+ec.message();return false;}
        if(!it->is_regular_file(ec)||it->path().extension()!=".toml")continue;
        Manifest m;
        std::string parse_error;
        if(!parse_manifest(it->path(),m,parse_error)) {
            diagnostics_.push_back(parse_error);
            ModInfo info; info.source=it->path().string(); info.error=parse_error;
            mods_.push_back(std::move(info));
            continue;
        }
        m.info=mods_.size();
        ModInfo info;
        info.id=m.id; info.version=m.version; info.factory=m.factory; info.library=m.library;
        info.source=m.file.string(); info.api_version=m.api_version;
        mods_.push_back(std::move(info));
        manifests.push_back(std::move(m));
    }

    std::sort(manifests.begin(),manifests.end(),[](const Manifest& a,const Manifest& b){return a.id<b.id;});

    // Remove duplicate ids and API-incompatible manifests, keeping diagnostics.
    std::vector<Manifest> active;
    std::vector<uint8_t> active_ok(manifests.size(),1);
    for(size_t i=1;i<manifests.size();++i) if(manifests[i-1].id==manifests[i].id) {
        active_ok[i]=0;
        const std::string message="duplicate mod id '"+manifests[i].id+"' in "+manifests[i].file.string();
        diagnostics_.push_back(message); mods_[manifests[i].info].error=message;
    }
    for(size_t i=0;i<manifests.size();++i) {
        if(!active_ok[i])continue;
        bool skipped=false;
        for(const auto& skip:skip_ids_) if(manifests[i].id==skip){skipped=true;break;}
        if(skipped) {
            // Deliberately quiet: `mods` still reports the skip, but the CLI does
            // not print a note on every default run.
            mods_[manifests[i].info].error=manifests[i].id+" skipped by caller";
            continue;
        }
        if(manifests[i].api_version!=1) {
            const std::string message=manifests[i].id+" requires mod API "+std::to_string(manifests[i].api_version)+", host supports API 1";
            diagnostics_.push_back(message); mods_[manifests[i].info].error=message;
            continue;
        }
        active.push_back(manifests[i]);
    }

    std::unordered_map<std::string,size_t> by_id;
    for(size_t i=0;i<active.size();++i) by_id.emplace(active[i].id,i);

    // Stable dependency resolution. Ready mods are chosen by (load_priority, id).
    std::vector<size_t> order; order.reserve(active.size());
    std::vector<uint8_t> selected(active.size()), failed(active.size());
    while(order.size()<active.size()) {
        bool changed=false;
        for(size_t i=0;i<active.size();++i) {
            if(selected[i]||failed[i])continue;
            std::string reason;
            for(const auto& dep:active[i].dependencies) {
                auto it=by_id.find(dep);
                if(it==by_id.end()){reason="missing dependency '"+dep+"'";break;}
                if(failed[it->second]){reason="dependency '"+dep+"' failed to load";break;}
                if(!selected[it->second])break;
            }
            if(!reason.empty()) {
                failed[i]=1; changed=true;
                const std::string message=active[i].id+": "+reason;
                diagnostics_.push_back(message); mods_[active[i].info].error=message;
            }
        }
        size_t best=active.size();
        for(size_t i=0;i<active.size();++i) {
            if(selected[i]||failed[i])continue;
            bool ready=true;
            for(const auto& dep:active[i].dependencies) {
                auto it=by_id.find(dep);
                if(it==by_id.end()||failed[it->second]||!selected[it->second]){ready=false;break;}
            }
            if(!ready)continue;
            if(best==active.size()||active[i].load_priority<active[best].load_priority||
               (active[i].load_priority==active[best].load_priority&&active[i].id<active[best].id))best=i;
        }
        if(best==active.size()) {
            if(!changed) {
                for(size_t i=0;i<active.size();++i) if(!selected[i]&&!failed[i]) {
                    failed[i]=1;
                    const std::string message=active[i].id+": mod dependency cycle detected";
                    diagnostics_.push_back(message); mods_[active[i].info].error=message;
                }
            }
            continue;
        }
        selected[best]=1; order.push_back(best);
    }

    auto instantiate=[&](const Manifest& m,std::string& load_error)->ModPtr {
        ModPtr holder{nullptr,[](Mod*){}};
        if(!m.library.empty()) {
            std::filesystem::path chosen;
            for(const auto& candidate:library_candidates(m,library_paths_)) {
                std::error_code exists_error;
                if(std::filesystem::exists(candidate,exists_error)){chosen=candidate;break;}
            }
            if(!chosen.empty()) {
                std::string open_error;
                void* handle=open_library(chosen,open_error);
                if(!handle){load_error=open_error;return holder;}
                using CreateFn=Mod*(*)();
                using DestroyFn=void(*)(Mod*);
                auto create=reinterpret_cast<CreateFn>(load_symbol(handle,"sim_create_mod_v1"));
                auto destroy=reinterpret_cast<DestroyFn>(load_symbol(handle,"sim_destroy_mod_v1"));
                if(!create||!destroy){
                    close_library(handle);
                    load_error=m.id+" library "+chosen.string()+" is missing sim_create_mod_v1/sim_destroy_mod_v1";
                    return holder;
                }
                Mod* raw=nullptr;
                try{raw=create();}catch(const std::exception& e){close_library(handle);load_error=m.id+" factory threw: "+e.what();return holder;}
                catch(...){close_library(handle);load_error=m.id+" factory threw an unknown exception";return holder;}
                if(!raw){close_library(handle);load_error=m.id+" factory returned null";return holder;}
                auto library=std::make_shared<Library>(); library->handle=handle; library->destroy=destroy;
                libraries_.push_back(library);
                return ModPtr(raw,[destroy](Mod* mod){destroy(mod);});
            }
            if(m.factory.empty()){load_error=m.id+" library not found: "+m.library;return holder;}
            diagnostics_.push_back(m.id+": library '"+m.library+"' not found; trying static factory '"+m.factory+"'");
        }
        auto factory=factories_.find(m.factory);
        if(factory==factories_.end()){load_error=m.id+" uses unknown factory '"+m.factory+"' and no library was found";return holder;}
        try {
            auto mod=factory->second();
            if(!mod){load_error=m.id+" factory returned null";return holder;}
            Mod* raw=mod.release();
            return ModPtr(raw,[](Mod* ptr){delete ptr;});
        } catch(const std::exception& e){load_error=m.id+" factory threw: "+e.what();}
        catch(...){load_error=m.id+" factory threw an unknown exception";}
        return holder;
    };

    for(size_t index:order) {
        const Manifest& m=active[index];
        std::string load_error;
        ModPtr mod=instantiate(m,load_error);
        if(!mod){mods_[m.info].error=load_error;diagnostics_.push_back(load_error);continue;}
        loaded_.push_back(std::move(mod));
        world.add_mod(*loaded_.back());
        mods_[m.info].loaded=true;
        load_order_.push_back(m.id);
    }
    return true;
}
}
