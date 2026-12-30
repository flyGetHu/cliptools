#pragma once
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <libproc.h>
#include <mach-o/dyld.h>
#include <stdio.h>
#endif
extern char **environ;

namespace update {
#ifdef __APPLE__
constexpr auto suffix = "-macos.dmg";
const std::vector<string> components{"cliptools.app"};
#else
constexpr auto suffix = "-linux-x86_64.tar.gz";
// Keep the second executable's 0.2.40 archive name for in-place migration.
const std::vector<string> components{"cliptools-grpc", "cliptools"};
#endif

struct Parent {
    pid_t pid = getppid();
    Path dir;
    Parent() {
        require(pid > 1);
        umask(0077);
#ifdef __APPLE__
        char path[PROC_PIDPATHINFO_MAXSIZE];
        require(proc_pidpath(pid,path,sizeof path) > 0);
        dir = Path(path).parent_path().parent_path().parent_path().parent_path();
        require(dir/"cliptools.app/Contents/MacOS/cliptools" == path);
        require(proc_pidpath(getpid(),path,sizeof path) > 0);
        require(dir/"cliptools.app/Contents/Helpers/cliptools-update" == path);
#else
        dir = fs::read_symlink("/proc/self/exe").parent_path();
        require(fs::read_symlink("/proc/self/exe") == dir/components.front());
        require(fs::read_symlink("/proc/"+std::to_string(pid)+"/exe") == dir/components.back());
#endif
    }
    void wait() const {
        for (int i=0; i<600 && getppid()==pid; ++i) usleep(50000);
        require(getppid()!=pid);
    }
};
struct Lock {
    int fd;
    explicit Lock(const Path &dir) {
        fd = open((dir/".cliptools-update.lock").c_str(),O_CREAT|O_RDWR|O_CLOEXEC|O_NOFOLLOW,0600);
        require(fd >= 0 && flock(fd,LOCK_EX|LOCK_NB)==0);
    }
    ~Lock() { close(fd); }
};
inline Path tempdir(const Path &dir) {
    string pattern = (dir/".cliptools-stage-XXXXXX").string();
    require(mkdtemp(pattern.data()));
    return pattern;
}
inline pid_t spawn(std::vector<string> args, const Path &output = {}) {
    std::vector<char *> argv;
    for (auto &arg:args) argv.push_back(arg.data());
    argv.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    require(!posix_spawn_file_actions_init(&actions));
    pid_t child = -1;
    bool ok = !posix_spawn_file_actions_addopen(&actions,0,"/dev/null",O_RDONLY,0) &&
        !posix_spawn_file_actions_addopen(&actions,1,output.empty()?"/dev/null":output.c_str(),
                                          output.empty()?O_WRONLY:O_WRONLY|O_CREAT|O_EXCL,0700) &&
        !posix_spawn(&child,argv.front(),&actions,nullptr,argv.data(),environ);
    posix_spawn_file_actions_destroy(&actions);
    require(ok);
    return child;
}
inline bool command(std::vector<string> args,const Path &output = {}) {
    pid_t child = spawn(std::move(args),output);
    for (int i=0;i<1800;++i) {
        int status;
        pid_t done = waitpid(child,&status,WNOHANG);
        if (done == child) return WIFEXITED(status) && WEXITSTATUS(status)==0;
        if (done < 0 && errno != EINTR) return false;
        usleep(50000);
    }
    kill(child,SIGKILL);
    while (waitpid(child,nullptr,0)<0 && errno==EINTR) {}
    return false;
}
inline void prepare(const Path &file,const Path &stage) {
#ifdef __APPLE__
    auto disk = stage/"disk", dst = stage/"cliptools.app";
    require(fs::create_directory(disk));
    require(command({"/usr/bin/hdiutil","attach","-readonly","-nobrowse","-noautoopen","-mountpoint",disk,file}));
    bool copied = command({"/usr/bin/ditto",disk/"cliptools.app",dst});
    require(command({"/usr/bin/hdiutil","detach",disk}) && copied);
    require(fs::is_directory(fs::symlink_status(dst)) &&
            command({"/usr/bin/codesign","--verify","--strict","--deep",dst}));
#else
    unsetenv("TAR_OPTIONS");
    for (auto &name:components) {
        auto path = stage/name;
        require(command({"/usr/bin/tar","-xzOf",file,"cliptools/"+name},path));
        require(fs::file_size(path)>0 && fs::file_size(path)<=limit);
        fs::permissions(path,fs::perms(0755));
    }
#endif
}
inline void launch(const Path &dir) {
    fs::current_path(dir);
#ifdef __APPLE__
    spawn({dir/"cliptools.app/Contents/MacOS/cliptools"});
#else
    spawn({dir/"cliptools"});
#endif
}
}
