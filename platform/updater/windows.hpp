#pragma once
#include <tlhelp32.h>
#include <objbase.h>
namespace update {
constexpr auto suffix = "-windows-x64.zip";
const std::vector<string> components{"cliptools.exe"};
struct Handle {
    HANDLE h;
    explicit Handle(HANDLE value):h(value) { require(h && h!=INVALID_HANDLE_VALUE); }
    ~Handle() { CloseHandle(h); }
    Handle(const Handle &) = delete;
};
inline DWORD parent_id() {
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS,0));
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof entry;
    require(Process32FirstW(snapshot.h,&entry));
    do {
        if (entry.th32ProcessID == GetCurrentProcessId()) return entry.th32ParentProcessID;
    } while (Process32NextW(snapshot.h,&entry));
    throw std::runtime_error("missing parent");
}
struct Parent {
    Handle process{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,parent_id())};
    Path dir;
    Parent() {
        wchar_t path[32768];
        DWORD size = 32768;
        require(QueryFullProcessImageNameW(process.h,0,path,&size));
        require(Path(path).filename() == L"cliptools.exe");
        dir = Path(path).parent_path();
    }
    void wait() const { require(WaitForSingleObject(process.h,30000)==WAIT_OBJECT_0); }
};
struct Lock {
    Handle file;
    explicit Lock(const Path &dir):file(CreateFileW((dir/".cliptools-update.lock").c_str(),
        GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,FILE_FLAG_OPEN_REPARSE_POINT,nullptr)) {}
};
inline Path tempdir(const Path &dir) {
    GUID guid;
    wchar_t text[40];
    require(SUCCEEDED(CoCreateGuid(&guid)) && StringFromGUID2(guid,text,40));
    auto stage = dir/(std::wstring(L".cliptools-stage-")+text);
    require(fs::create_directory(stage));
    return stage;
}
inline void prepare(const Path &file,const Path &stage) {
    // Extract only the selected entry via stdout. Never let an archive
    // choose a destination path, even inside the temporary directory.
    wchar_t system[MAX_PATH];
    UINT n = GetSystemDirectoryW(system,MAX_PATH);
    require(n && n<MAX_PATH);
    auto tar = Path(system)/"tar.exe";
    std::wstring args = L"tar.exe -xOf \"" + file.wstring() + L"\" cliptools.exe";
    auto dst = stage/"cliptools.exe";
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    Handle out(CreateFileW(dst.c_str(),GENERIC_WRITE,0,&sa,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
    Handle sink(CreateFileW(L"NUL",GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,
                            &sa,OPEN_EXISTING,0,nullptr));
    STARTUPINFOW info{};
    info.cb = sizeof info;
    info.dwFlags = STARTF_USESTDHANDLES;
    info.hStdInput = info.hStdError = sink.h;
    info.hStdOutput = out.h;
    PROCESS_INFORMATION pi{};
    require(CreateProcessW(tar.c_str(),args.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW,
                           nullptr,system,&info,&pi));
    Handle child(pi.hProcess),thread(pi.hThread);
    if (WaitForSingleObject(child.h,90000)!=WAIT_OBJECT_0) {
        TerminateProcess(child.h,1);
        WaitForSingleObject(child.h,5000);
        throw std::runtime_error("extract timeout");
    }
    DWORD status;
    LARGE_INTEGER size;
    require(GetExitCodeProcess(child.h,&status) && status==0 && GetFileSizeEx(out.h,&size) &&
            size.QuadPart>0 && size.QuadPart<=LONGLONG(limit) && FlushFileBuffers(out.h));
}
inline void launch(const Path &dir) {
    STARTUPINFOW info{};
    info.cb = sizeof info;
    PROCESS_INFORMATION pi{};
    auto app = dir/"cliptools.exe";
    std::wstring args = L"\"" + app.wstring() + L"\"";
    require(CreateProcessW(app.c_str(),args.data(),nullptr,nullptr,FALSE,0,nullptr,dir.c_str(),&info,&pi));
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}
}
