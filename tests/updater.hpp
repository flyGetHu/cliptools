// Compiled into the offline test executable only. All install paths are
// relative to a fresh temporary working directory owned by the test.
#include <cassert>
using namespace update;
template<class Action> void rejects(Action action) {
    try { action(); } catch (const std::exception &) { return; }
    assert(false);
}
string read_file(const Path &p) {
    std::ifstream in(p,std::ios::binary);
    return {std::istreambuf_iterator<char>(in),{}};
}
int main(int argc,char **argv) {
    if (argc==2 && string(argv[1])=="handoff") {
        try { handoff(); return 0; } catch (...) { return 1; }
    }
    const string hash = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    assert(digest("abc")==hash);
    string item = R"({"name":"cliptools-1.10.0)" + string(suffix) +
        R"(","size":3,"digest":"sha256:)" + hash + R"(","state":"uploaded"})";
    string prefix = R"({"tag_name":"v1.10.0","draft":false,"prerelease":false,"assets":[)";
    auto data = prefix+item+"]}";
    auto asset = select_asset(data,"1.9.9",suffix);
    assert(asset.size==3 && asset.url==string(releases)+"v1.10.0/cliptools-1.10.0"+suffix);
    assert(!select_asset(data,"1.10.0",suffix).size);
    assert(!select_asset(data,"2.0.0",suffix).size);
    for (auto bad:{"1.2","01.2.3","1.65536.0","1.2.3.4","../1.2.3","1.2.3-beta"})
        rejects([&]{version(bad);});
    for (auto bad:{prefix+item+","+item+"]}",data+"x",prefix+"]}",
                   string(data).replace(data.find("false"),5,"true"),
                   string(data).replace(data.find("uploaded"),8,"pending"),
                   string(data).replace(data.find("sha256"),6,"sha512"),
                   string(data).replace(data.find(":3,"),3,":268435457,")})
        rejects([&]{select_asset(bad,"1.0.0",suffix);});
    assert(allowed_redirect("https://release-assets.githubusercontent.com/test"));
    for (auto url:{"http://objects.githubusercontent.com/x","https://objects.githubusercontent.com.evil/x",
                   "https://objects.githubusercontent.com@evil/x","https://evil/x"})
        assert(!allowed_redirect(url));
    rejects([&]{save(asset,"abd","bad");});
    rejects([&]{save(asset,"ab","bad");});
    assert(!fs::exists("bad"));
    auto dir = fs::current_path()/"test install";
    require(fs::create_directory(dir));
    Lock lock(dir);
    rejects([&]{Lock other(dir);});
    for (bool fail:{true,false}) {
        Stage stage{tempdir(dir)};
#ifdef __APPLE__
        Path target = "cliptools.app/Contents/MacOS/cliptools";
        fs::create_directories((dir/target).parent_path());
        fs::create_directories((stage.path/target).parent_path());
        std::ofstream(dir/target)<<"old";
        std::ofstream(stage.path/target)<<"new";
        std::vector<Path> files{target};
#else
        std::vector<Path> files(components.begin(),components.end());
        for (auto &p:files) std::ofstream(dir/p)<<"old";
        prepare(fs::current_path()/"archive",stage.path);
        assert(!fs::exists(stage.path/"unwanted"));
#endif
        backup(dir,stage.path);
        bool called=false;
        auto attempt = [&] {
            install(dir,stage,[&](const Path &root) {
                called=true;
                for (auto &p:files) assert(read_file(root/p)=="new");
                require(!fail);
            });
        };
        if (fail) rejects(attempt); else attempt();
        assert(called && !stage.preserve);
        for (auto &p:files) assert(read_file(dir/p)==(fail?"old":"new"));
    }
}
