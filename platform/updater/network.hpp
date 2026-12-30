#pragma once
#include "release.hpp"
#include <memory>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <winhttp.h>
#include <bcrypt.h>
#else
#include <curl/curl.h>
#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#else
#include <openssl/sha.h>
#endif
#endif

namespace update {
inline string digest(const string &data) {
    unsigned char out[32];
#ifdef _WIN32
    require(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0,
                      reinterpret_cast<PUCHAR>(const_cast<char *>(data.data())),
                      ULONG(data.size()), out, sizeof out) == 0);
#elif defined(__APPLE__)
    CC_SHA256(data.data(), CC_LONG(data.size()), out);
#else
    require(SHA256(reinterpret_cast<const unsigned char *>(data.data()), data.size(), out));
#endif
    string result;
    const char *hex = "0123456789abcdef";
    for (auto c : out) { result += hex[c >> 4]; result += hex[c & 15]; }
    return result;
}

struct Response {
    size_t cap;
    string data, location;
    long status = 0;
};
#ifdef _WIN32
struct Internet {
    HINTERNET h;
    explicit Internet(HINTERNET handle): h(handle) { require(h); }
    ~Internet() { WinHttpCloseHandle(h); }
};
inline void request(const string &url, Response &response) {
    std::wstring uri(url.begin(),url.end());
    auto split = uri.find(L'/',8);
    require(split != uri.npos);
    Internet session(WinHttpOpen(L"cliptools-update", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                 nullptr, nullptr, 0));
    require(WinHttpSetTimeouts(session.h,15000,15000,30000,30000));
    Internet server(WinHttpConnect(session.h,uri.substr(8,split-8).c_str(),443,0));
    Internet req(WinHttpOpenRequest(server.h,L"GET",uri.c_str()+split,nullptr,nullptr,
                                    nullptr,WINHTTP_FLAG_SECURE));
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    require(WinHttpSetOption(req.h,WINHTTP_OPTION_REDIRECT_POLICY,&policy,sizeof policy));
    require(WinHttpSendRequest(req.h,nullptr,0,nullptr,0,0,0) && WinHttpReceiveResponse(req.h,nullptr));
    DWORD len = sizeof response.status;
    require(WinHttpQueryHeaders(req.h,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
                                nullptr,&response.status,&len,nullptr));
    if (response.status == 200) {
        char buf[32768];
        DWORD n = 0;
        auto start = GetTickCount64();
        for (;;) {
            require(GetTickCount64()-start < 180000 && WinHttpReadData(req.h,buf,sizeof buf,&n));
            if (!n) break;
            require(n <= response.cap-response.data.size());
            response.data.append(buf,n);
        }
    } else if (response.status >= 300 && response.status < 400) {
        wchar_t location[16384];
        len = sizeof location;
        require(WinHttpQueryHeaders(req.h,WINHTTP_QUERY_LOCATION,nullptr,location,&len,nullptr));
        for (size_t i=0; i<len/sizeof(wchar_t); ++i) {
            require(location[i] > 32 && location[i] < 127);
            response.location += char(location[i]);
        }
    }
}
#else
inline size_t append(char *p, size_t size, size_t n, void *ctx) noexcept {
    auto &r = *static_cast<Response *>(ctx);
    if (size != 1 || n > r.cap-r.data.size()) return 0;
    try { r.data.append(p,n); return n; } catch (...) { return 0; }
}
inline void request(const string &url, Response &response) {
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle(curl_easy_init(),curl_easy_cleanup);
    CURL *c = handle.get();
    require(c && curl_easy_setopt(c,CURLOPT_URL,url.c_str()) == CURLE_OK &&
            curl_easy_setopt(c,CURLOPT_USERAGENT,"cliptools-update") == CURLE_OK &&
            curl_easy_setopt(c,CURLOPT_TIMEOUT,180L) == CURLE_OK &&
            curl_easy_setopt(c,CURLOPT_WRITEFUNCTION,append) == CURLE_OK &&
            curl_easy_setopt(c,CURLOPT_WRITEDATA,&response) == CURLE_OK &&
            curl_easy_perform(c) == CURLE_OK);
    char *redirect = nullptr;
    require(curl_easy_getinfo(c,CURLINFO_RESPONSE_CODE,&response.status) == CURLE_OK &&
            curl_easy_getinfo(c,CURLINFO_REDIRECT_URL,&redirect) == CURLE_OK);
    if (redirect) response.location = redirect;
}
#endif
inline string get(string url, size_t cap) {
    for (int i=0;;++i) {
        Response r{cap,{},{}};
        request(url,r);
        if (r.status == 200) return std::move(r.data);
        require(i < 3 && url != latest && r.status >= 300 && r.status < 400 && allowed_redirect(r.location));
        url = r.location;
    }
}
}
