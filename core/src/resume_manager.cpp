#include "resume_manager.h"
#include <fstream>
#include <iostream>
#include <sstream>
#include <iomanip>
#include <filesystem>
#include <chrono>
#include <cstdlib>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

static std::filesystem::path resume_path_from_utf8(const std::string& utf8) {
#ifdef _WIN32
    if (utf8.empty()) return std::filesystem::path();
    int len = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0);
    if (len <= 0) return std::filesystem::path(utf8);
    std::wstring w(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), &w[0], len);
    return std::filesystem::path(w);
#else
    return std::filesystem::path(utf8);
#endif
}

static std::string json_escape(const std::string& in) {
    std::ostringstream oss;
    for (unsigned char c : in) {
        switch (c) {
            case '"':  oss << "\\\""; break;
            case '\\': oss << "\\\\"; break;
            case '\b': oss << "\\b"; break;
            case '\f': oss << "\\f"; break;
            case '\n': oss << "\\n"; break;
            case '\r': oss << "\\r"; break;
            case '\t': oss << "\\t"; break;
            default:
                if (c < 0x20) {
                    oss << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c) << std::dec;
                } else {
                    oss << static_cast<char>(c);
                }
                break;
        }
    }
    return oss.str();
}

static std::string json_unescape_compat(const std::string& in) {
    // Legacy vmp_resume.json files stored raw unescaped Windows drive paths (e.g. E:\Anime\test.mp4).
    // Properly escaped paths always start with X:\\ instead of X:\<non-backslash>.
    if (in.size() >= 3 &&
        ((in[0] >= 'A' && in[0] <= 'Z') || (in[0] >= 'a' && in[0] <= 'z')) &&
        in[1] == ':' && in[2] == '\\' &&
        (in.size() < 4 || in[3] != '\\')) {
        return in;
    }

    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '\\' && i + 1 < in.size()) {
            char next = in[i + 1];
            switch (next) {
                case '"':  out.push_back('"'); ++i; break;
                case '\\': out.push_back('\\'); ++i; break;
                case '/':  out.push_back('/'); ++i; break;
                case 'b':  out.push_back('\b'); ++i; break;
                case 'f':  out.push_back('\f'); ++i; break;
                case 'n':  out.push_back('\n'); ++i; break;
                case 'r':  out.push_back('\r'); ++i; break;
                case 't':  out.push_back('\t'); ++i; break;
                default:
                    out.push_back('\\');
                    break;
            }
        } else {
            out.push_back(in[i]);
        }
    }
    return out;
}

static bool extract_json_string_value(const std::string& line, size_t after_colon, std::string& out_val) {
    size_t q1 = line.find('"', after_colon);
    if (q1 == std::string::npos) return false;
    size_t q2 = line.find_last_of('"');
    if (q2 == std::string::npos || q2 <= q1) return false;
    out_val = json_unescape_compat(line.substr(q1 + 1, q2 - q1 - 1));
    return true;
}

ResumeManager& ResumeManager::get_instance() {
    static ResumeManager instance;
    return instance;
}

ResumeManager::ResumeManager() {
    config_file_path = get_storage_path();
    load_from_disk();
}

ResumeManager::~ResumeManager() {
    flush();
}

std::string ResumeManager::get_storage_path() {
    // Portable Mode check: If vmp_resume.json exists next to executable or in current directory
    std::error_code ec;
#ifdef _WIN32
    wchar_t exe_buf[MAX_PATH] = { 0 };
    DWORD exe_len = GetModuleFileNameW(nullptr, exe_buf, MAX_PATH);
    if (exe_len > 0 && exe_len < MAX_PATH) {
        std::filesystem::path exe_resume = std::filesystem::path(std::wstring(exe_buf, exe_len)).parent_path() / L"vmp_resume.json";
        if (std::filesystem::exists(exe_resume, ec) && !ec) {
            std::wstring full = exe_resume.wstring();
            int len = WideCharToMultiByte(CP_UTF8, 0, full.c_str(), static_cast<int>(full.size()), nullptr, 0, nullptr, nullptr);
            if (len > 0) {
                std::string out(len, '\0');
                WideCharToMultiByte(CP_UTF8, 0, full.c_str(), static_cast<int>(full.size()), &out[0], len, nullptr, nullptr);
                return out;
            }
        }
    }
    ec.clear();
#endif
    if (std::filesystem::exists("vmp_resume.json", ec) && !ec) {
        return "vmp_resume.json";
    }

#ifdef _WIN32
    const wchar_t* appdata = _wgetenv(L"APPDATA");
    if (appdata && appdata[0] != L'\0') {
        std::filesystem::path config_dir = std::filesystem::path(appdata) / L"vmp";
        try {
            if (!std::filesystem::exists(config_dir, ec)) {
                ec.clear();
                std::filesystem::create_directories(config_dir, ec);
            }
            std::wstring full = (config_dir / L"vmp_resume.json").wstring();
            int len = WideCharToMultiByte(CP_UTF8, 0, full.c_str(), static_cast<int>(full.size()), nullptr, 0, nullptr, nullptr);
            if (len > 0) {
                std::string out(len, '\0');
                WideCharToMultiByte(CP_UTF8, 0, full.c_str(), static_cast<int>(full.size()), &out[0], len, nullptr, nullptr);
                return out;
            }
        } catch (...) {
            // fallback
        }
    }
#else
    const char* home = std::getenv("HOME");
    if (home) {
        std::string config_dir = std::string(home) + "/.config";
        try {
            if (!std::filesystem::exists(config_dir)) {
                std::filesystem::create_directories(config_dir);
            }
            return config_dir + "/vmp_resume.json";
        } catch (...) {
            // fallback
        }
    }
#endif
    return ".vmp_resume.json";
}

void ResumeManager::load_from_disk() {
    std::lock_guard<std::mutex> lock(history_mutex);
    history.clear();
    dirty = false;

    std::filesystem::path cfg_path = resume_path_from_utf8(config_file_path);
    std::error_code ec;
    if (!std::filesystem::exists(cfg_path, ec) || ec) {
        return;
    }

    std::ifstream file(cfg_path);
    if (!file.is_open()) return;

    std::string line;
    std::string current_file = "";
    PlaybackHistoryEntry entry;

    // Simple robust key-value parser for JSON (with legacy unescaped backslash compatibility)
    while (std::getline(file, line)) {
        size_t quote1 = line.find("\"");
        if (quote1 == std::string::npos) continue;
        size_t quote2 = line.find("\"", quote1 + 1);
        if (quote2 == std::string::npos) continue;

        std::string key = line.substr(quote1 + 1, quote2 - quote1 - 1);
        size_t colon = line.find(":", quote2);

        if (colon != std::string::npos) {
            if (key == "file") {
                std::string parsed_file;
                if (extract_json_string_value(line, colon + 1, parsed_file)) {
                    current_file = parsed_file;
                }
            } else {
                std::string val_str = line.substr(colon + 1);
                size_t start = val_str.find_first_not_of(" \t\r\n{\",");
                size_t end = val_str.find_last_not_of(" \t\r\n}\",");
                if (start != std::string::npos && end != std::string::npos && end >= start) {
                    val_str = val_str.substr(start, end - start + 1);
                } else {
                    val_str.clear();
                }

                if (key == "pos" && !current_file.empty()) {
                    entry.last_position_sec = std::strtod(val_str.c_str(), nullptr);
                } else if (key == "duration" && !current_file.empty()) {
                    entry.duration_sec = std::strtod(val_str.c_str(), nullptr);
                } else if (key == "epoch" && !current_file.empty()) {
                    entry.timestamp_epoch = std::strtoll(val_str.c_str(), nullptr, 10);
                    history[current_file] = entry;
                    current_file = "";
                    entry = PlaybackHistoryEntry{};
                }
            }
        }
    }
}

void ResumeManager::save_to_disk() {
    if (!dirty) return;

    std::ofstream file(resume_path_from_utf8(config_file_path), std::ios::trunc);
    if (!file.is_open()) return;

    file << "[\n";
    bool first = true;
    for (const auto& pair : history) {
        if (!first) file << ",\n";
        first = false;
        file << "  {\n";
        file << "    \"file\": \"" << json_escape(pair.first) << "\",\n";
        file << "    \"pos\": " << pair.second.last_position_sec << ",\n";
        file << "    \"duration\": " << pair.second.duration_sec << ",\n";
        file << "    \"epoch\": " << pair.second.timestamp_epoch << "\n";
        file << "  }";
    }
    file << "\n]\n";
    dirty = false;
}

double ResumeManager::get_saved_position(const std::string& filepath) {
    std::lock_guard<std::mutex> lock(history_mutex);
    auto it = history.find(filepath);
    if (it != history.end()) {
        double pos = it->second.last_position_sec;
        double dur = it->second.duration_sec;
        // Only resume if watched more than 8 seconds and not within 15 seconds of the end
        if (pos > 8.0 && (dur <= 0.0 || pos < dur - 15.0)) {
            return pos;
        }
    }
    return 0.0;
}

void ResumeManager::save_position(const std::string& filepath, double current_sec, double total_sec) {
    std::lock_guard<std::mutex> lock(history_mutex);
    if (filepath.empty()) return;

    // Never overwrite a valid saved entry with empty (0, 0) state from a closed player
    if (total_sec <= 0.0 && current_sec <= 0.0) {
        auto existing = history.find(filepath);
        if (existing != history.end() && existing->second.duration_sec > 0.0) {
            return;
        }
    }

    // If near the end of video (last 15 seconds), reset position to start from beginning next time
    if (total_sec > 0.0 && current_sec >= total_sec - 15.0) {
        current_sec = 0.0;
    }

    PlaybackHistoryEntry entry;
    entry.last_position_sec = current_sec;
    entry.duration_sec = total_sec;
    entry.timestamp_epoch = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()
    ).count();

    history[filepath] = entry;
    dirty = true;
}

void ResumeManager::clear_position(const std::string& filepath) {
    std::lock_guard<std::mutex> lock(history_mutex);
    auto it = history.find(filepath);
    if (it != history.end()) {
        history.erase(it);
        dirty = true;
    }
}

void ResumeManager::clear_all() {
    std::lock_guard<std::mutex> lock(history_mutex);
    history.clear();
    dirty = true;
    save_to_disk();
}

std::unordered_map<std::string, PlaybackHistoryEntry> ResumeManager::get_all_entries() {
    std::lock_guard<std::mutex> lock(history_mutex);
    return history;
}

void ResumeManager::flush() {
    std::lock_guard<std::mutex> lock(history_mutex);
    save_to_disk();
}
