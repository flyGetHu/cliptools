// Release metadata is untrusted. Read only the fields used to construct a
// fixed repository URL. Never use an asset's URL or name as a local path.
#pragma once
#include <charconv>
#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace update {
using std::string;
using std::string_view;
constexpr size_t limit = 256u << 20;
constexpr auto latest = "https://api.github.com/repos/flyGetHu/cliptools/releases/latest";
constexpr auto releases = "https://github.com/flyGetHu/cliptools/releases/download/";
inline void require(bool ok) { if (!ok) throw std::invalid_argument("invalid update"); }

inline uint64_t number(string_view s) {
    uint64_t value = 0;
    auto result = std::from_chars(s.data(), s.data() + s.size(), value);
    require(result.ec == std::errc{} && result.ptr == s.data()+s.size() && std::to_string(value) == s);
    return value;
}
inline uint64_t version(string_view v) {
    uint64_t result = 0;
    for (int i = 0; i < 3; ++i) {
        auto dot = v.find('.');
        require((dot == v.npos) == (i == 2));
        auto n = number(v.substr(0, dot));
        require(n <= 65535);
        result = (result << 16) | n;
        if (i != 2) v.remove_prefix(dot + 1);
    }
    return result;
}

// Bounded JSON cursor. Keep spans into the response, including string quotes,
// so an escaped or non-string token cannot impersonate an expected literal.
struct Cursor {
    string_view input;
    void space() {
        input.remove_prefix(std::min(input.size(), input.find_first_not_of(" \t\r\n")));
    }
    bool eat(char c) {
        space();
        if (input.empty() || input.front() != c) return false;
        input.remove_prefix(1);
        return true;
    }
    string_view quoted() {
        require(eat('"'));
        auto start = input;
        while (!input.empty()) {
            unsigned char c = input.front();
            input.remove_prefix(1);
            require(c >= 32);
            if (c == '"') return start.substr(0, start.size()-input.size()-1);
            if (c == '\\') {
                require(!input.empty());
                char escape = input.front();
                input.remove_prefix(1);
                if (escape == 'u') {
                    for (int i=0; i<4; ++i) {
                        require(!input.empty() && std::isxdigit(static_cast<unsigned char>(input.front())));
                        input.remove_prefix(1);
                    }
                } else require(string_view("\"\\/bfnrt").find(escape) != input.npos);
            }
        }
        throw std::invalid_argument("unterminated string");
    }
    string_view value(int depth = 0) {
        space();
        require(depth < 48 && !input.empty());
        auto start = input;
        char c = input.front();
        if (c == '"') quoted();
        else if (c == '{' || c == '[') {
            input.remove_prefix(1);
            char end = c == '{' ? '}' : ']';
            if (!eat(end)) {
                do {
                    if (c == '{') { quoted(); require(eat(':')); }
                    value(depth + 1);
                } while (eat(','));
                require(eat(end));
            }
        } else {
            auto n = std::min(input.size(), input.find_first_of(" \r\n\t,]}"));
            require(n > 0);
            auto token = input.substr(0,n);
            if (token != "true" && token != "false" && token != "null") {
                // GitHub release fields use integral JSON numbers.
                if (token.front() == '-') token.remove_prefix(1);
                number(token);
            }
            input.remove_prefix(n);
        }
        return start.substr(0, start.size()-input.size());
    }
    std::map<string_view,string_view> object() {
        std::map<string_view,string_view> fields;
        require(eat('{'));
        if (!eat('}')) {
            do {
                auto key = quoted();
                require(key.find('\\') == key.npos && eat(':'));
                require(fields.emplace(key,value()).second);
            } while (eat(','));
            require(eat('}'));
        }
        space();
        require(input.empty());
        return fields;
    }
};
struct Asset {
    string url, digest;
    size_t size = 0;
};
inline Asset select_asset(string_view data, string_view current, string suffix) {
    auto release = Cursor{data}.object();
    require(release.at("draft") == "false" && release.at("prerelease") == "false");
    auto tag = release.at("tag_name");
    require(tag.size() >= 4 && tag.substr(0,2) == "\"v" && tag.back() == '"');
    string v(tag.substr(2,tag.size()-3));
    if (version(v) <= version(current)) return {};
    string name = "cliptools-" + v + suffix;
    Cursor assets{release.at("assets")};
    require(assets.eat('['));
    Asset result;
    do {
        auto item = Cursor{assets.value()}.object();
        if (item.at("name") != "\"" + name + "\"") continue;
        require(!result.size && item.at("state") == "\"uploaded\"");
        auto size = number(item.at("size"));
        auto hash = item.at("digest");
        require(size && size <= limit && hash.size() == 73 && hash.substr(0,8) == "\"sha256:" && hash.back() == '"');
        hash = hash.substr(8,64);
        require(hash.find_first_not_of("0123456789abcdef") == hash.npos);
        result = {releases + ("v" + v + "/" + name), string(hash), size_t(size)};
    } while (assets.eat(','));
    require(assets.eat(']') && result.size);
    return result;
}
inline bool allowed_redirect(const string &url) {
    return (url.rfind("https://release-assets.githubusercontent.com/",0) == 0 ||
            url.rfind("https://objects.githubusercontent.com/",0) == 0) &&
           url.find_first_of("\r\n\\") == string::npos;
}
}
