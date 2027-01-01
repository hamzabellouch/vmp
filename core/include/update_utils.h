#pragma once

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace vmp_update {

inline constexpr const char* GITHUB_REPO_URL      = "https://github.com/hamzabellouch/vmp";
inline constexpr const char* GITHUB_RELEASES_URL  = "https://github.com/hamzabellouch/vmp/releases";
inline constexpr const char* GITHUB_RELEASES_API  = "https://api.github.com/repos/hamzabellouch/vmp/releases?per_page=15";
inline constexpr const char* CLI_BIN_WIN_URL      = "https://raw.githubusercontent.com/hamzabellouch/vmp/cli/windows-x64/vmp-cli.exe";
inline constexpr const char* CLI_BIN_LINUX_URL    = "https://raw.githubusercontent.com/hamzabellouch/vmp/cli/linux-x86_64/vmp-cli";
inline constexpr const char* CLI_BIN_MACOS_URL    = "https://raw.githubusercontent.com/hamzabellouch/vmp/cli/macos-arm64/vmp-cli";

struct SemVer {
    int major = 0;
    int minor = 0;
    int patch = 0;
    int build = 0;
    bool is_prerelease = false;
    int prerelease_num = 0;
};

struct UpdateAsset {
    std::string name;
    std::string download_url;
};

struct UpdateRelease {
    std::string tag_name;
    std::string name;
    std::string html_url;
    bool draft = false;
    bool prerelease = false;
    std::vector<UpdateAsset> assets;
};

inline std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

inline bool contains_ci(std::string_view hay, std::string_view needle) {
    std::string h = to_lower_ascii(hay);
    std::string n = to_lower_ascii(needle);
    return h.find(n) != std::string::npos;
}

inline bool ends_with_ci(std::string_view str, std::string_view suffix) {
    if (str.size() < suffix.size()) return false;
    return to_lower_ascii(str.substr(str.size() - suffix.size())) == to_lower_ascii(suffix);
}

inline bool starts_with_ci(std::string_view str, std::string_view prefix) {
    if (str.size() < prefix.size()) return false;
    return to_lower_ascii(str.substr(0, prefix.size())) == to_lower_ascii(prefix);
}

inline bool is_trusted_github_url(std::string_view url) {
    return starts_with_ci(url, "https://github.com/") ||
           starts_with_ci(url, "https://api.github.com/") ||
           starts_with_ci(url, "https://objects.githubusercontent.com/") ||
           starts_with_ci(url, "https://raw.githubusercontent.com/");
}

inline SemVer parse_semver(std::string_view str) {
    SemVer v;
    size_t i = 0;
    while (i < str.size() && (str[i] == ' ' || str[i] == 'v' || str[i] == 'V')) i++;

    auto read_num = [&](int& out) {
        while (i < str.size() && std::isdigit(static_cast<unsigned char>(str[i]))) {
            out = out * 10 + (str[i] - '0');
            i++;
        }
    };

    read_num(v.major);
    if (i < str.size() && str[i] == '.') { i++; read_num(v.minor); }
    if (i < str.size() && str[i] == '.') { i++; read_num(v.patch); }
    if (i < str.size() && str[i] == '.') { i++; read_num(v.build); }

    if (i < str.size() && (str[i] == '-' || str[i] == '.')) {
        v.is_prerelease = true;
        i++;
        while (i < str.size()) {
            if (std::isdigit(static_cast<unsigned char>(str[i]))) {
                v.prerelease_num = v.prerelease_num * 10 + (str[i] - '0');
            }
            i++;
        }
    }
    return v;
}

inline bool is_remote_newer(const SemVer& remote, const SemVer& local) {
    if (remote.major != local.major) return remote.major > local.major;
    if (remote.minor != local.minor) return remote.minor > local.minor;
    if (remote.patch != local.patch) return remote.patch > local.patch;
    if (remote.build != local.build) return remote.build > local.build;

    if (local.is_prerelease && !remote.is_prerelease) return true;
    if (!local.is_prerelease && remote.is_prerelease) return false;
    if (local.is_prerelease && remote.is_prerelease) {
        return remote.prerelease_num > local.prerelease_num;
    }
    return false;
}

inline void skip_ws(const std::string& json, size_t& pos) {
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) {
        pos++;
    }
}

inline std::string unescape_json_string(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '\\' && i + 1 < in.size()) {
            char c = in[++i];
            switch (c) {
            case '"':  out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/':  out.push_back('/'); break;
            case 'b':  out.push_back('\b'); break;
            case 'f':  out.push_back('\f'); break;
            case 'n':  out.push_back('\n'); break;
            case 'r':  out.push_back('\r'); break;
            case 't':  out.push_back('\t'); break;
            case 'u':
                if (i + 4 < in.size()) {
                    unsigned int cp = 0;
                    bool ok = true;
                    for (int k = 1; k <= 4; ++k) {
                        char hc = in[i + k];
                        cp <<= 4;
                        if (hc >= '0' && hc <= '9') cp |= static_cast<unsigned int>(hc - '0');
                        else if (hc >= 'a' && hc <= 'f') cp |= static_cast<unsigned int>(10 + hc - 'a');
                        else if (hc >= 'A' && hc <= 'F') cp |= static_cast<unsigned int>(10 + hc - 'A');
                        else { ok = false; break; }
                    }
                    if (ok) {
                        if (cp < 0x80) {
                            out.push_back(static_cast<char>(cp));
                        } else if (cp < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                        }
                        i += 4;
                    }
                }
                break;
            default: out.push_back(c); break;
            }
        } else {
            out.push_back(in[i]);
        }
    }
    return out;
}

inline size_t find_matching_delim(const std::string& json, size_t open_pos, char open_ch, char close_ch) {
    if (open_pos >= json.size() || json[open_pos] != open_ch) return std::string::npos;
    int depth = 0;
    bool in_str = false;
    bool escaped = false;
    for (size_t i = open_pos; i < json.size(); ++i) {
        char c = json[i];
        if (in_str) {
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                in_str = false;
            }
        } else {
            if (c == '"') in_str = true;
            else if (c == open_ch) depth++;
            else if (c == close_ch) {
                depth--;
                if (depth == 0) return i;
            }
        }
    }
    return std::string::npos;
}

inline std::string read_json_string_at(const std::string& json, size_t& pos) {
    if (pos >= json.size() || json[pos] != '"') return "";
    pos++;
    size_t start = pos;
    bool escaped = false;
    while (pos < json.size()) {
        if (escaped) {
            escaped = false;
        } else if (json[pos] == '\\') {
            escaped = true;
        } else if (json[pos] == '"') {
            std::string raw = json.substr(start, pos - start);
            pos++;
            return unescape_json_string(raw);
        }
        pos++;
    }
    return "";
}

inline std::vector<std::string> split_json_array_objects(const std::string& array_json) {
    std::vector<std::string> objects;
    size_t start_arr = array_json.find('[');
    if (start_arr == std::string::npos) return objects;
    size_t end_arr = find_matching_delim(array_json, start_arr, '[', ']');
    if (end_arr == std::string::npos) return objects;

    size_t pos = start_arr + 1;
    while (pos < end_arr) {
        skip_ws(array_json, pos);
        if (pos >= end_arr) break;
        if (array_json[pos] == '{') {
            size_t obj_end = find_matching_delim(array_json, pos, '{', '}');
            if (obj_end == std::string::npos || obj_end > end_arr) break;
            objects.push_back(array_json.substr(pos, obj_end - pos + 1));
            pos = obj_end + 1;
        } else if (array_json[pos] == '"') {
            (void)read_json_string_at(array_json, pos);
        } else {
            pos++;
        }
    }
    return objects;
}

inline std::string find_top_level_value(const std::string& obj_json, const std::string& target_key) {
    size_t pos = obj_json.find('{');
    if (pos == std::string::npos) return "";
    size_t obj_end = find_matching_delim(obj_json, pos, '{', '}');
    if (obj_end == std::string::npos) return "";
    pos++;

    while (pos < obj_end) {
        skip_ws(obj_json, pos);
        if (pos >= obj_end) break;
        if (obj_json[pos] == ',') { pos++; continue; }
        if (obj_json[pos] != '"') { pos++; continue; }

        std::string key = read_json_string_at(obj_json, pos);
        skip_ws(obj_json, pos);
        if (pos >= obj_end || obj_json[pos] != ':') continue;
        pos++;
        skip_ws(obj_json, pos);
        if (pos >= obj_end) break;

        size_t val_start = pos;
        size_t val_end = pos;
        if (obj_json[pos] == '"') {
            size_t tmp = pos;
            std::string str_val = read_json_string_at(obj_json, tmp);
            pos = tmp;
            if (key == target_key) return "\"" + str_val + "\"";
            continue;
        } else if (obj_json[pos] == '{') {
            val_end = find_matching_delim(obj_json, pos, '{', '}');
            if (val_end == std::string::npos) break;
            pos = val_end + 1;
            if (key == target_key) return obj_json.substr(val_start, val_end - val_start + 1);
        } else if (obj_json[pos] == '[') {
            val_end = find_matching_delim(obj_json, pos, '[', ']');
            if (val_end == std::string::npos) break;
            pos = val_end + 1;
            if (key == target_key) return obj_json.substr(val_start, val_end - val_start + 1);
        } else {
            while (pos < obj_end && obj_json[pos] != ',' && obj_json[pos] != '}') pos++;
            val_end = pos;
            std::string prim = obj_json.substr(val_start, val_end - val_start);
            while (!prim.empty() && (prim.back() == ' ' || prim.back() == '\t' || prim.back() == '\r' || prim.back() == '\n')) {
                prim.pop_back();
            }
            if (key == target_key) return prim;
        }
    }
    return "";
}

inline std::string get_json_string_field(const std::string& obj_json, const std::string& key) {
    std::string raw = find_top_level_value(obj_json, key);
    if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"') {
        return raw.substr(1, raw.size() - 2);
    }
    return "";
}

inline bool get_json_bool_field(const std::string& obj_json, const std::string& key) {
    return find_top_level_value(obj_json, key) == "true";
}

inline UpdateRelease parse_single_release(const std::string& obj_json) {
    UpdateRelease r;
    r.tag_name   = get_json_string_field(obj_json, "tag_name");
    r.name       = get_json_string_field(obj_json, "name");
    r.html_url   = get_json_string_field(obj_json, "html_url");
    r.draft      = get_json_bool_field(obj_json, "draft");
    r.prerelease = get_json_bool_field(obj_json, "prerelease");

    std::string assets_raw = find_top_level_value(obj_json, "assets");
    if (!assets_raw.empty()) {
        for (const auto& a_obj : split_json_array_objects(assets_raw)) {
            UpdateAsset a;
            a.name = get_json_string_field(a_obj, "name");
            a.download_url = get_json_string_field(a_obj, "browser_download_url");
            if (!a.name.empty() && !a.download_url.empty()) {
                r.assets.push_back(std::move(a));
            }
        }
    }
    return r;
}

inline bool pick_latest_release(const std::string& json_payload, UpdateRelease& out) {
    size_t pos = 0;
    skip_ws(json_payload, pos);
    if (pos >= json_payload.size()) return false;

    if (json_payload[pos] == '{') {
        UpdateRelease r = parse_single_release(json_payload);
        if (r.draft || r.tag_name.empty()) return false;
        out = std::move(r);
        return true;
    }

    bool found = false;
    SemVer best_ver;
    for (const auto& obj : split_json_array_objects(json_payload)) {
        UpdateRelease r = parse_single_release(obj);
        if (r.draft || r.tag_name.empty()) continue;
        SemVer rv = parse_semver(r.tag_name);
        if (!found || is_remote_newer(rv, best_ver)) {
            best_ver = rv;
            out = std::move(r);
            found = true;
        }
    }
    return found;
}

inline bool verify_executable_magic(const std::string& path) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) return false;
    std::streamsize sz = ifs.tellg();
    if (sz < 16384) return false;
    ifs.seekg(0, std::ios::beg);
    unsigned char hdr[4] = { 0, 0, 0, 0 };
    ifs.read(reinterpret_cast<char*>(hdr), 4);
    if (ifs.gcount() < 4) return false;

#ifdef _WIN32
    return (sz >= 65536 && hdr[0] == 0x4D && hdr[1] == 0x5A); // MZ PE executable
#elif defined(__APPLE__)
    uint32_t magic = (static_cast<uint32_t>(hdr[0]) << 24) |
                     (static_cast<uint32_t>(hdr[1]) << 16) |
                     (static_cast<uint32_t>(hdr[2]) << 8)  |
                     static_cast<uint32_t>(hdr[3]);
    return magic == 0xFEEDFACFu || magic == 0xCFFAEDFEu ||
           magic == 0xFEEDFACEu || magic == 0xCEFAEDFEu ||
           magic == 0xCAFEBABEu || magic == 0xBEBAFECAu;
#else
    return (hdr[0] == 0x7F && hdr[1] == 'E' && hdr[2] == 'L' && hdr[3] == 'F'); // ELF / AppImage
#endif
}

inline bool verify_archive_magic(const std::string& path, bool is_zip) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) return false;
    std::streamsize sz = ifs.tellg();
    if (sz < 1024) return false;
    ifs.seekg(0, std::ios::beg);
    unsigned char hdr[4] = { 0, 0, 0, 0 };
    ifs.read(reinterpret_cast<char*>(hdr), 4);
    if (ifs.gcount() < 4) return false;
    if (is_zip) {
        return hdr[0] == 'P' && hdr[1] == 'K';
    }
    return hdr[0] == 0x1F && hdr[1] == 0x8B; // gzip (.tar.gz)
}

#ifndef _WIN32
// Safe execvp runner (no /bin/sh interpolation)
inline int run_exec(const std::vector<std::string>& args, std::string* stdout_out = nullptr) {
    if (args.empty()) return -1;
    int pipefd[2] = { -1, -1 };
    if (stdout_out) {
        if (pipe(pipefd) != 0) return -1;
    }

    pid_t pid = fork();
    if (pid < 0) {
        if (stdout_out) {
            close(pipefd[0]);
            close(pipefd[1]);
        }
        return -1;
    }

    if (pid == 0) {
        if (stdout_out) {
            close(pipefd[0]);
            dup2(pipefd[1], STDOUT_FILENO);
            close(pipefd[1]);
        }
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDERR_FILENO);
            if (!stdout_out) dup2(devnull, STDOUT_FILENO);
            close(devnull);
        }
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        _exit(127);
    }

    if (stdout_out) {
        close(pipefd[1]);
        stdout_out->clear();
        char buf[4096];
        ssize_t n;
        while (true) {
            n = read(pipefd[0], buf, sizeof(buf));
            if (n > 0) {
                stdout_out->append(buf, static_cast<size_t>(n));
            } else if (n < 0 && errno == EINTR) {
                continue;
            } else {
                break;
            }
        }
        close(pipefd[0]);
    }

    int status = 0;
    pid_t wr;
    do {
        wr = waitpid(pid, &status, 0);
    } while (wr < 0 && errno == EINTR);
    if (wr < 0) return -1;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
}

inline void spawn_detached(const std::vector<std::string>& args, bool clear_appimage_env = false) {
    if (args.empty()) return;
    pid_t pid = fork();
    if (pid < 0) return;
    if (pid == 0) {
        setsid();
        pid_t grand = fork();
        if (grand != 0) {
            _exit(0);
        }
        if (clear_appimage_env) {
            unsetenv("APPDIR");
            unsetenv("APPIMAGE");
            unsetenv("ARGV0");
            unsetenv("OWD");
        }
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > 2) close(devnull);
        }
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
}

inline std::string make_temp_dir(const char* prefix = "/tmp/vmp-update-XXXXXX") {
    std::string tmpl = prefix;
    if (!mkdtemp(tmpl.data())) return "";
    return tmpl;
}
#endif

} // namespace vmp_update
