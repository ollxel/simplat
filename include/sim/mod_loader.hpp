#pragma once
#include "sim/engine.hpp"
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace sim {
// Information about a manifest discovered under the mod directory. `loaded` is
// true only when the mod was instantiated and attached to the world.
struct ModInfo {
    std::string id;
    std::string version;
    std::string factory;
    std::string library;
    std::string source;
    uint32_t api_version{};
    bool loaded{};
    std::string error;
};

class ModLoader {
public:
    using Factory=std::function<std::unique_ptr<Mod>()>;
    using ModPtr=std::unique_ptr<Mod,std::function<void(Mod*)>>;

    ModLoader()=default;
    ModLoader(const ModLoader&)=delete;
    ModLoader& operator=(const ModLoader&)=delete;
    ~ModLoader();

    void register_factory(std::string key,Factory factory);
    // Extra directories searched for a manifest's `library` file.
    void add_library_path(const std::filesystem::path& path);
    // Optional: manifests with these ids are discovered but never instantiated.
    // The CLI uses this to keep the opt-in recurrent-brain mod out of the default
    // load order (and therefore out of the default state hash).
    void skip_id(std::string id);

    // Scan `directory` for manifests, resolve dependencies, then load every
    // valid mod. Per-mod problems are recorded in diagnostics() and reported
    // through mods(); the call only fails when the directory itself is unusable.
    bool load_directory(const std::filesystem::path& directory,World& world,std::string& error);

    const std::vector<std::string>& load_order() const noexcept { return load_order_; }
    const std::vector<ModInfo>& mods() const noexcept { return mods_; }
    const std::vector<std::string>& diagnostics() const noexcept { return diagnostics_; }

private:
    // Native module handles are intentionally kept alive for the process
    // lifetime: World stores std::function action callbacks that point into
    // the module, so unloading while any World is alive would dangle.
    struct Library { void* handle{}; void (*destroy)(Mod*){nullptr}; };
    std::unordered_map<std::string,Factory> factories_;
    std::vector<std::filesystem::path> library_paths_;
    std::vector<std::string> skip_ids_;
    std::vector<std::shared_ptr<Library>> libraries_;
    std::vector<ModPtr> loaded_;
    std::vector<std::string> load_order_;
    std::vector<ModInfo> mods_;
    std::vector<std::string> diagnostics_;
};
}
