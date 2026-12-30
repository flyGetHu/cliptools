// Private desktop child. There are no command-line or environment overrides
// for the repository, version, install directory or executable to launch.
#include "network.hpp"
#include <filesystem>
#include <fstream>
#include <cstdio>
namespace fs = std::filesystem;
using Path = fs::path;
#ifdef _WIN32
#include "windows.hpp"
#else
#include "unix.hpp"
#endif
#define CT_STR_(x) #x
#define CT_STR(x) CT_STR_(x)

namespace update {
struct Stage {
    Path path;
    bool preserve = false;
    ~Stage() {
        std::error_code error;
        if (!preserve) fs::remove_all(path,error);
    }
};

inline void handoff() {
    require(std::putchar('R')=='R' && std::fflush(stdout)==0 && std::getchar()=='Y');
}

inline void backup(const Path &dir, const Path &stage) {
    for (const auto &name:components) {
        auto file = dir/name;
#ifdef __APPLE__
        require(fs::is_directory(fs::symlink_status(file)));
        fs::create_hard_link(file/"Contents/MacOS/cliptools",stage/"original");
#else
        require(fs::is_regular_file(fs::symlink_status(file)));
        fs::create_hard_link(file,stage/(name+".old"));
#endif
    }
}
template<class Start>
void install(const Path &dir, Stage &stage, Start start) {
#ifdef __APPLE__
    auto app = dir/"cliptools.app", next = stage.path/"cliptools.app";
    require(fs::is_directory(fs::symlink_status(app)) &&
            fs::equivalent(app/"Contents/MacOS/cliptools",stage.path/"original"));
    require(renamex_np(next.c_str(),app.c_str(),RENAME_SWAP)==0);
    try { start(dir); }
    catch (...) {
        stage.preserve = renamex_np(next.c_str(),app.c_str(),RENAME_SWAP)!=0;
        throw;
    }
#else
    size_t changed = 0;
    try {
        for (const auto &name:components) {
            auto dst = dir/name;
            require(fs::is_regular_file(fs::symlink_status(dst)) &&
                    fs::equivalent(dst,stage.path/(name+".old")));
            fs::rename(stage.path/name,dst);
            ++changed;
        }
        start(dir);
    } catch (...) {
        while (changed) {
            auto &name = components[--changed];
            std::error_code error;
            fs::rename(stage.path/(name+".old"),dir/name,error);
            if (error) stage.preserve = true;
        }
        throw;
    }
#endif
}
inline void save(const Asset &asset,const string &data,const Path &file) {
    require(data.size()==asset.size && digest(data)==asset.digest);
    std::ofstream output(file,std::ios::binary);
    output.write(data.data(),data.size());
    output.close();
    require(output.good());
}
inline void run() {
    Parent parent;
    auto asset = select_asset(get(latest,2<<20),CT_STR(CT_VERSION),suffix);
    if (!asset.size) return;
    Lock lock(parent.dir);
    Stage stage{tempdir(parent.dir)};
    backup(parent.dir,stage.path);
    auto file = stage.path/("package"+string(suffix));
    save(asset,get(asset.url,asset.size),file);
    prepare(file,stage.path);
    handoff();
    parent.wait();
    install(parent.dir,stage,launch);
}
}
#ifndef CT_TEST
int main(int argc,char **argv) {
    try {
        if (argc!=2 || std::string_view(argv[1])!="--desktop-update") return 1;
#ifndef _WIN32
        signal(SIGPIPE,SIG_IGN);
#endif
        update::run();
        return 0;
    } catch (...) { return 1; }
}
#else
#include "../../tests/updater.hpp"
#endif
