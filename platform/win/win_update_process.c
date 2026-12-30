#include <windows.h>
#include <stdint.h>
#include <objbase.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define UPDATE_RESOURCE_ID 104
static void release(HANDLE *h) {
    if (*h && *h != INVALID_HANDLE_VALUE) CloseHandle(*h);
    *h = NULL;
}

static BOOL send_all(HANDLE pipe, const void *bytes, DWORD size) {
    DWORD written = 0;
    return !size || (WriteFile(pipe, bytes, size, &written, NULL) && written == size);
}

// Close the write handle before CreateProcess, then keep a verified read-only
// handle open to exclude replacements between verification and launch.
static HANDLE extract_client(const uint8_t *image, DWORD size, wchar_t *filename) {
    HANDLE file = CreateFileW(filename, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, NULL);
    if (file == INVALID_HANDLE_VALUE) return NULL;
    BOOL ok = send_all(file, image, size);
    release(&file);
    if (!ok) return NULL;
    file = CreateFileW(filename, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                       FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (file == INVALID_HANDLE_VALUE) return NULL;
    LARGE_INTEGER length;
    ok = GetFileSizeEx(file, &length) && length.QuadPart == size;
    for (DWORD offset = 0; ok && offset < size;) {
        uint8_t chunk[16384];
        DWORD n = size - offset < sizeof(chunk) ? size - offset : sizeof(chunk);
        DWORD got = 0;
        ok = ReadFile(file, chunk, n, &got, NULL) && got == n && !memcmp(chunk, image + offset, got);
        offset += got;
    }
    if (!ok) release(&file);
    return file;
}

static BOOL launch_client(const wchar_t *filename, const wchar_t *dir, HANDLE job,
                          HANDLE input, HANDLE output, PROCESS_INFORMATION *child, wchar_t *args) {
    SECURITY_ATTRIBUTES sa = {sizeof(sa), NULL, TRUE};
    HANDLE sink = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE | FILE_SHARE_READ, &sa, OPEN_EXISTING, 0, NULL);
    if (sink == INVALID_HANDLE_VALUE) return FALSE;
    HANDLE allowed[] = {input, output, sink};
    STARTUPINFOEXW info = {0};
    info.StartupInfo.cb = sizeof(info);
    info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    info.StartupInfo.hStdInput = input;
    info.StartupInfo.hStdOutput = output;
    info.StartupInfo.hStdError = sink;
    SIZE_T len = 0;
    InitializeProcThreadAttributeList(NULL, 2, 0, &len);
    info.lpAttributeList = malloc(len);
    BOOL started = FALSE;
    if (info.lpAttributeList && InitializeProcThreadAttributeList(info.lpAttributeList, 2, 0, &len)) {
        if (UpdateProcThreadAttribute(info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                      allowed, sizeof(allowed), NULL, NULL) &&
            (!job || UpdateProcThreadAttribute(info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
                                      &job, sizeof(job), NULL, NULL))) {
            started = CreateProcessW(filename, args, NULL, NULL, TRUE,
                                     CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                                     NULL, dir, &info.StartupInfo, child);
        }
        DeleteProcThreadAttributeList(info.lpAttributeList);
    }
    free(info.lpAttributeList);
    release(&sink);
    return started;
}

typedef struct {
    wchar_t dir[MAX_PATH], filename[MAX_PATH];
    HANDLE image, job, input, output;
    PROCESS_INFORMATION process;
} UpdateProcess;
static BOOL helper_image(UpdateProcess *child) {
    HRSRC info = FindResourceW(NULL, MAKEINTRESOURCEW(UPDATE_RESOURCE_ID), RT_RCDATA);
    HGLOBAL resource = info ? LoadResource(NULL, info) : NULL;
    const uint8_t *image = resource ? LockResource(resource) : NULL;
    DWORD size = info ? SizeofResource(NULL, info) : 0;
    GUID guid;
    wchar_t tmp[MAX_PATH], name[40], dir[MAX_PATH];
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    if (!image || !size || !n || n >= MAX_PATH || FAILED(CoCreateGuid(&guid)) ||
        !StringFromGUID2(&guid, name, 40) || swprintf_s(dir, MAX_PATH, L"%lscliptools-%ls", tmp, name) < 0 ||
        swprintf_s(child->filename, MAX_PATH, L"%ls\\helper.exe", dir) < 0 || !CreateDirectoryW(dir, NULL)) return FALSE;
    wcscpy_s(child->dir, MAX_PATH, dir);
    child->image = extract_client(image, size, child->filename);
    if (!child->image) DeleteFileW(child->filename);
    return child->image != NULL;
}


// Extract the embedded helper off the UI thread. Unlike a request helper,
// the updater must survive the parent after an acknowledged handoff.
static volatile LONG update_state;
static UpdateProcess updater;
static DWORD WINAPI update_worker(void *unused) {
    (void)unused;
    HANDLE input=NULL,output=NULL;
    SECURITY_ATTRIBUTES sa={sizeof(sa),NULL,TRUE};
    wchar_t args[]=L"cliptools --desktop-update";
    BOOL ok=helper_image(&updater) &&
        CreatePipe(&input,&updater.input,&sa,0) && CreatePipe(&updater.output,&output,&sa,0) &&
        SetHandleInformation(updater.input,HANDLE_FLAG_INHERIT,0) &&
        SetHandleInformation(updater.output,HANDLE_FLAG_INHERIT,0) &&
        launch_client(updater.filename,updater.dir,NULL,input,output,&updater.process,args);
    release(&input); release(&output);
    if (ok) {
        DWORD n=0;
        char byte;
        if (ReadFile(updater.output,&byte,1,&n,NULL) && n==1 && byte=='R')
            InterlockedExchange(&update_state,2);
        WaitForSingleObject(updater.process.hProcess,INFINITE);
    }
    release(&updater.input); release(&updater.output);
    release(&updater.process.hThread); release(&updater.process.hProcess);
    release(&updater.image);
    if (updater.dir[0]) { DeleteFileW(updater.filename); RemoveDirectoryW(updater.dir); }
    updater=(UpdateProcess){0};
    InterlockedExchange(&update_state,0);
    return 0;
}
uint32_t ct_update_step(uint32_t action) {
    if (action==1 && !InterlockedCompareExchange(&update_state,1,0)) {
        HANDLE worker=CreateThread(NULL,0,update_worker,NULL,0,NULL);
        if (worker) CloseHandle(worker);
        else InterlockedExchange(&update_state,0);
    }
    LONG state=InterlockedCompareExchange(&update_state,0,0);
    if (action==3 && state==2 && !send_all(updater.input,"Y",1)) return 0;
    return (uint32_t)state;
}
