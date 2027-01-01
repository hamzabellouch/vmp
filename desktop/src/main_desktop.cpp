#include <iostream>
#include <fstream>
#include <iomanip>
#include "gl_win_loader.h"
#include <filesystem>
#include <chrono>
#include <sstream>
#include <unordered_set>
#include <algorithm>
#include <cmath>
#include <climits>
#include <cstdlib>
#include <mutex>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <wininet.h>
#include <dwmapi.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include <io.h>
#define popen _popen
#define pclose _pclose
#ifndef PATH_MAX
#define PATH_MAX MAX_PATH
#endif
#else
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

#include "video_player.h"
#include "shader_renderer.h"
#include "telemetry.h"
#include "subtitles.h"
#include "resume_manager.h"
#include "thumbnail_generator.h"
#include "config_manager.h"
#include "mpris_manager.h"
#include "updater.h"
#include "material_icons_data.h"
#include "app_icon_data.h"

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>
}

#ifdef _WIN32
static inline int set_env_var(const char* name, const char* value, int overwrite) {
    (void)overwrite;
    return _putenv_s(name, value);
}
#define setenv set_env_var

static std::wstring win_utf8_to_wide(const std::string& utf8) {
    if (utf8.empty()) return L"";
    int len = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), nullptr, 0);
    if (len <= 0) return L"";
    std::wstring out(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()), &out[0], len);
    return out;
}

static std::string win_wide_to_utf8(const std::wstring& wide) {
    if (wide.empty()) return "";
    int len = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return "";
    std::string out(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()), &out[0], len, nullptr, nullptr);
    return out;
}

static std::filesystem::path vmp_path_from_utf8(const std::string& utf8) {
    return std::filesystem::path(win_utf8_to_wide(utf8));
}

static std::string vmp_path_to_utf8(const std::filesystem::path& p) {
    return win_wide_to_utf8(p.wstring());
}

static std::wstring win_quote_arg(const std::wstring& arg) {
    if (arg.empty()) return L"\"\"";
    if (arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
    std::wstring out = L"\"";
    size_t backslashes = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') {
            ++backslashes;
        } else if (ch == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
            backslashes = 0;
        } else {
            out.append(backslashes, L'\\');
            backslashes = 0;
            out.push_back(ch);
        }
    }
    out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}

static bool win_run_process_capture(const std::vector<std::wstring>& args, std::string& out_stdout, DWORD timeout_ms = 40000) {
    out_stdout.clear();
    if (args.empty()) return false;

    std::wstring cmdline;
    for (size_t i = 0; i < args.size(); ++i) {
        if (i > 0) cmdline.push_back(L' ');
        cmdline += win_quote_arg(args[i]);
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hRead = nullptr;
    HANDLE hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 0)) {
        return false;
    }
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    HANDLE hNullOut = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE | FILE_SHARE_READ, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE hNullIn = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hWrite;
    si.hStdError = (hNullOut != INVALID_HANDLE_VALUE) ? hNullOut : hWrite;
    si.hStdInput = (hNullIn != INVALID_HANDLE_VALUE) ? hNullIn : nullptr;

    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmd_buf(cmdline.begin(), cmdline.end());
    cmd_buf.push_back(L'\0');

    BOOL created = CreateProcessW(nullptr, cmd_buf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(hWrite);
    if (hNullOut != INVALID_HANDLE_VALUE) CloseHandle(hNullOut);
    if (hNullIn != INVALID_HANDLE_VALUE) CloseHandle(hNullIn);

    if (!created) {
        CloseHandle(hRead);
        return false;
    }

    constexpr size_t kMaxOutputBytes = 4 * 1024 * 1024;
    auto deadline = GetTickCount64() + timeout_ms;
    char buf[4096];
    bool timed_out = false;

    while (true) {
        DWORD avail = 0;
        if (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD to_read = std::min<DWORD>(avail, sizeof(buf));
            DWORD bytes_read = 0;
            if (ReadFile(hRead, buf, to_read, &bytes_read, nullptr) && bytes_read > 0) {
                if (out_stdout.size() + bytes_read <= kMaxOutputBytes) {
                    out_stdout.append(buf, bytes_read);
                }
            }
            continue;
        }
        DWORD wait_res = WaitForSingleObject(pi.hProcess, 25);
        if (wait_res == WAIT_OBJECT_0) {
            while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                DWORD to_read = std::min<DWORD>(avail, sizeof(buf));
                DWORD bytes_read = 0;
                if (!ReadFile(hRead, buf, to_read, &bytes_read, nullptr) || bytes_read == 0) break;
                if (out_stdout.size() + bytes_read <= kMaxOutputBytes) {
                    out_stdout.append(buf, bytes_read);
                }
            }
            break;
        }
        if (GetTickCount64() >= deadline) {
            timed_out = true;
            TerminateProcess(pi.hProcess, 1);
            WaitForSingleObject(pi.hProcess, 1000);
            break;
        }
    }

    DWORD exit_code = 1;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(hRead);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (!timed_out && exit_code == 0);
}

static std::string win_http_get(const std::string& url) {
    HINTERNET hInternet = InternetOpenW(L"VMP/0.1.2", INTERNET_OPEN_TYPE_PRECONFIG, nullptr, nullptr, 0);
    if (!hInternet) return "";

    DWORD timeout_ms = 15000;
    InternetSetOptionW(hInternet, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout_ms, sizeof(timeout_ms));
    InternetSetOptionW(hInternet, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout_ms, sizeof(timeout_ms));

    std::wstring wurl = win_utf8_to_wide(url);
    DWORD flags = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_KEEP_CONNECTION;
    if (url.rfind("https://", 0) == 0) {
        flags |= INTERNET_FLAG_SECURE;
    }

    HINTERNET hUrl = InternetOpenUrlW(hInternet, wurl.c_str(), L"User-Agent: VMP/0.1.2\r\n", -1, flags, 0);
    if (!hUrl) {
        InternetCloseHandle(hInternet);
        return "";
    }

    DWORD status_code = 0;
    DWORD status_sz = sizeof(status_code);
    if (HttpQueryInfoW(hUrl, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &status_code, &status_sz, nullptr)) {
        if (status_code < 200 || status_code >= 300) {
            InternetCloseHandle(hUrl);
            InternetCloseHandle(hInternet);
            return "";
        }
    }

    constexpr size_t kMaxPlaylistBytes = 64 * 1024 * 1024;
    std::string content;
    char buf[8192];
    DWORD bytes_read = 0;
    BOOL read_ok = FALSE;
    while ((read_ok = InternetReadFile(hUrl, buf, sizeof(buf), &bytes_read)) != FALSE && bytes_read > 0) {
        if (content.size() + bytes_read > kMaxPlaylistBytes) break;
        content.append(buf, bytes_read);
    }

    InternetCloseHandle(hUrl);
    InternetCloseHandle(hInternet);
    return read_ok ? content : "";
}

class WinLogTeeBuf : public std::streambuf {
public:
    WinLogTeeBuf(std::streambuf* orig, std::ofstream* file, std::mutex* mtx)
        : orig_(orig), file_(file), mtx_(mtx) {}
protected:
    int overflow(int c) override {
        if (c == EOF) return !EOF;
        char ch = static_cast<char>(c);
        {
            std::lock_guard<std::mutex> lock(*mtx_);
            if (ch == '\r') {
                skip_cr_line_ = true;
            } else if (file_ && file_->is_open() && written_ < kMaxBytes_) {
                if (!skip_cr_line_) {
                    file_->put(ch);
                    written_++;
                    if (ch == '\n') file_->flush();
                } else if (ch == '\n') {
                    skip_cr_line_ = false;
                }
            }
        }
        return orig_ ? orig_->sputc(ch) : c;
    }
    std::streamsize xsputn(const char* s, std::streamsize n) override {
        {
            std::lock_guard<std::mutex> lock(*mtx_);
            if (file_ && file_->is_open() && written_ < kMaxBytes_) {
                for (std::streamsize i = 0; i < n && written_ < kMaxBytes_; ++i) {
                    char ch = s[i];
                    if (ch == '\r') {
                        skip_cr_line_ = true;
                    } else if (!skip_cr_line_) {
                        file_->put(ch);
                        written_++;
                        if (ch == '\n') file_->flush();
                    } else if (ch == '\n') {
                        skip_cr_line_ = false;
                    }
                }
            }
        }
        return orig_ ? orig_->sputn(s, n) : n;
    }
    int sync() override {
        std::lock_guard<std::mutex> lock(*mtx_);
        if (file_ && file_->is_open()) file_->flush();
        return orig_ ? orig_->pubsync() : 0;
    }
private:
    std::streambuf* orig_;
    std::ofstream* file_;
    std::mutex* mtx_;
    bool skip_cr_line_ = false;
    size_t written_ = 0;
    static constexpr size_t kMaxBytes_ = 512 * 1024;
};
#else
static inline std::filesystem::path vmp_path_from_utf8(const std::string& utf8) {
    return std::filesystem::path(utf8);
}
static inline std::string vmp_path_to_utf8(const std::filesystem::path& p) {
    return p.string();
}
#endif

static bool extract_media_metadata_and_thumb(const std::string& filepath, std::string& out_duration_str, double& out_duration_sec, std::vector<uint8_t>& out_thumb_rgb, int& out_tw, int& out_th) {
    out_tw = 160;
    out_th = 90;
    out_duration_sec = 0.0;
    out_duration_str = "00:00";

    AVFormatContext* fmt_ctx = nullptr;
    if (avformat_open_input(&fmt_ctx, filepath.c_str(), NULL, NULL) < 0) {
        return false;
    }

    if (avformat_find_stream_info(fmt_ctx, NULL) < 0) {
        avformat_close_input(&fmt_ctx);
        return false;
    }

    if (fmt_ctx->duration > 0) {
        out_duration_sec = static_cast<double>(fmt_ctx->duration) / AV_TIME_BASE;
    }

    const AVCodec* decoder = nullptr;
    int video_stream_idx = av_find_best_stream(fmt_ctx, AVMEDIA_TYPE_VIDEO, -1, -1, &decoder, 0);
    
    if (video_stream_idx >= 0 && decoder) {
        AVStream* st = fmt_ctx->streams[video_stream_idx];
        if (out_duration_sec <= 0.0 && st->duration > 0) {
            out_duration_sec = st->duration * av_q2d(st->time_base);
        }

        int total_s = static_cast<int>(std::max(0.0, out_duration_sec));
        int hrs = total_s / 3600;
        int mins = (total_s % 3600) / 60;
        int secs = total_s % 60;
        char dbuf[32];
        if (hrs > 0) snprintf(dbuf, sizeof(dbuf), "%02d:%02d:%02d", hrs, mins, secs);
        else snprintf(dbuf, sizeof(dbuf), "%02d:%02d", mins, secs);
        out_duration_str = dbuf;

        AVCodecContext* codec_ctx = avcodec_alloc_context3(decoder);
        if (codec_ctx) {
            avcodec_parameters_to_context(codec_ctx, st->codecpar);
            codec_ctx->thread_count = 1;
            if (avcodec_open2(codec_ctx, decoder, NULL) >= 0) {
                double target_sec = std::min(5.0, out_duration_sec * 0.1);
                int64_t target_pts = av_rescale_q(static_cast<int64_t>(target_sec * AV_TIME_BASE), AV_TIME_BASE_Q, st->time_base);
                av_seek_frame(fmt_ctx, video_stream_idx, target_pts, AVSEEK_FLAG_BACKWARD);
                avcodec_flush_buffers(codec_ctx);

                AVFrame* frame = av_frame_alloc();
                AVFrame* rgb_frame = av_frame_alloc();
                AVPacket* packet = av_packet_alloc();

                rgb_frame->format = AV_PIX_FMT_RGB24;
                rgb_frame->width = out_tw;
                rgb_frame->height = out_th;
                av_frame_get_buffer(rgb_frame, 32);

                SwsContext* sws_ctx = sws_getContext(
                    codec_ctx->width, codec_ctx->height, codec_ctx->pix_fmt,
                    out_tw, out_th, AV_PIX_FMT_RGB24,
                    SWS_BILINEAR, NULL, NULL, NULL
                );

                bool decoded = false;
                int attempts = 0;
                while (!decoded && attempts < 25 && av_read_frame(fmt_ctx, packet) >= 0) {
                    attempts++;
                    if (packet->stream_index == video_stream_idx) {
                        if (avcodec_send_packet(codec_ctx, packet) >= 0) {
                            if (avcodec_receive_frame(codec_ctx, frame) >= 0) {
                                if (sws_ctx) {
                                    sws_scale(sws_ctx, frame->data, frame->linesize, 0, codec_ctx->height,
                                              rgb_frame->data, rgb_frame->linesize);
                                    out_thumb_rgb.resize(out_tw * out_th * 3);
                                    for (int y = 0; y < out_th; y++) {
                                        memcpy(out_thumb_rgb.data() + y * out_tw * 3,
                                               rgb_frame->data[0] + y * rgb_frame->linesize[0],
                                               out_tw * 3);
                                    }
                                    decoded = true;
                                }
                            }
                        }
                    }
                    av_packet_unref(packet);
                }

                if (sws_ctx) sws_freeContext(sws_ctx);
                av_frame_free(&frame);
                av_frame_free(&rgb_frame);
                av_packet_free(&packet);
            }
            avcodec_free_context(&codec_ctx);
        }
    } else {
        int total_s = static_cast<int>(std::max(0.0, out_duration_sec));
        int hrs = total_s / 3600;
        int mins = (total_s % 3600) / 60;
        int secs = total_s % 60;
        char dbuf[32];
        if (hrs > 0) snprintf(dbuf, sizeof(dbuf), "%02d:%02d:%02d", hrs, mins, secs);
        else snprintf(dbuf, sizeof(dbuf), "%02d:%02d", mins, secs);
        out_duration_str = dbuf;
    }

    avformat_close_input(&fmt_ctx);
    return true;
}

static std::string get_file_size_string(const std::string& path) {
    try {
        std::filesystem::path fp = vmp_path_from_utf8(path);
        if (!std::filesystem::exists(fp)) return "N/A";
        auto size = std::filesystem::file_size(fp);
        double size_mb = static_cast<double>(size) / (1024.0 * 1024.0);
        char buf[64];
        if (size_mb >= 1024.0) {
            double size_gb = size_mb / 1024.0;
            snprintf(buf, sizeof(buf), "%.2f GB", size_gb);
        } else if (size_mb < 0.1) {
            double size_kb = static_cast<double>(size) / 1024.0;
            snprintf(buf, sizeof(buf), "%.2f KB", size_kb);
        } else {
            snprintf(buf, sizeof(buf), "%.2f MB", size_mb);
        }
        return std::string(buf);
    } catch (...) {
        return "N/A";
    }
}

static std::string get_file_date_string(const std::string& path) {
    try {
        std::filesystem::path fp = vmp_path_from_utf8(path);
        if (!std::filesystem::exists(fp)) return "N/A";
        auto ftime = std::filesystem::last_write_time(fp);
        auto sct = std::chrono::time_point_cast<std::chrono::system_clock::duration>(ftime - decltype(ftime)::clock::now() + std::chrono::system_clock::now());
        std::time_t ctime = std::chrono::system_clock::to_time_t(sct);
        std::tm* tm = std::localtime(&ctime);
        char buf[64];
        std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", tm);
        return std::string(buf);
    } catch (...) {
        return "N/A";
    }
}

static std::string format_time(double seconds, bool force_hours = false) {
    int total_sec = static_cast<int>(std::max(0.0, seconds));
    int hrs = total_sec / 3600;
    int mins = (total_sec % 3600) / 60;
    int secs = total_sec % 60;
    char buf[64];
    if (hrs > 0 || force_hours) {
        snprintf(buf, sizeof(buf), "%02d:%02d:%02d", hrs, mins, secs);
    } else {
        snprintf(buf, sizeof(buf), "%02d:%02d", mins, secs);
    }
    return std::string(buf);
}

static bool is_image_file(const std::string& path) {
    std::string ext = "";
    size_t dot = path.find_last_of('.');
    if (dot != std::string::npos) {
        ext = path.substr(dot);
        for (char& c : ext) c = std::tolower(c);
    }
    static const std::unordered_set<std::string> img_exts = {
        ".jpg", ".jpeg", ".png", ".bmp", ".svg", ".webp", ".gif", ".tiff", ".tif", ".ico", ".jfif", ".avif", ".heic"
    };
    return img_exts.count(ext) > 0;
}

static bool is_video_file(const std::string& path) {
    if (path.rfind("http://", 0) == 0 || path.rfind("https://", 0) == 0 ||
        path.rfind("rtsp://", 0) == 0 || path.rfind("rtmp://", 0) == 0 ||
        path.rfind("udp://", 0) == 0 || path.rfind("tcp://", 0) == 0) {
        return true;
    }
    if (path.length() >= 5) {
        std::string lower_tail = path.substr(path.length() - 5);
        for (char& c : lower_tail) c = std::tolower(c);
        if (lower_tail == ".d.ts") return false;
    }
    std::string ext = "";
    size_t dot = path.find_last_of('.');
    if (dot != std::string::npos) {
        ext = path.substr(dot);
        for (char& c : ext) c = std::tolower(c);
    }
    static const std::unordered_set<std::string> vid_exts = {
        ".mp4", ".mkv", ".webm", ".avi", ".mov", ".flv", ".ts", ".m4v", ".wmv", ".3gp", ".ogv", ".m2ts"
    };
    return vid_exts.count(ext) > 0;
}

static bool is_youtube_url(const std::string& url) {
    std::string lower = url;
    for (char& c : lower) c = std::tolower(static_cast<unsigned char>(c));
    return (lower.find("youtu.be/") != std::string::npos ||
            lower.find("youtube.com/watch") != std::string::npos ||
            lower.find("youtube.com/shorts") != std::string::npos ||
            lower.find("youtube.com/live") != std::string::npos ||
            lower.find("m.youtube.com/") != std::string::npos);
}

struct YouTubeQualityOption {
    std::string label;
    int height = 0;
    std::string video_url;
};

struct YouTubeVideoInfo {
    std::string original_url;
    std::string title;
    double duration = 0.0;
    std::string audio_url;
    std::vector<YouTubeQualityOption> qualities;
    int selected_quality_idx = 0;
    bool is_valid = false;
};

static std::string get_yt_resolve_script_path() {
#ifdef _WIN32
    wchar_t result[MAX_PATH];
    DWORD count = GetModuleFileNameW(NULL, result, MAX_PATH);
    if (count > 0) {
        std::filesystem::path exe_p(std::wstring(result, count));
        auto p1 = exe_p.parent_path() / L"scripts" / L"vmp_yt_resolve.py";
        if (std::filesystem::exists(p1)) return vmp_path_to_utf8(p1);
        auto p2 = exe_p.parent_path().parent_path() / L"desktop" / L"scripts" / L"vmp_yt_resolve.py";
        if (std::filesystem::exists(p2)) return vmp_path_to_utf8(p2);
    }
    if (const wchar_t* appdata = _wgetenv(L"APPDATA")) {
        std::filesystem::path p_user = std::filesystem::path(appdata) / L"vmp" / L"vmp_yt_resolve.py";
        if (std::filesystem::exists(p_user)) return vmp_path_to_utf8(p_user);
    }
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::error_code yt_ec;
    if (size > 0) {
        std::string buf(size, '\0');
        if (_NSGetExecutablePath(&buf[0], &size) == 0) {
            std::filesystem::path exe_p(buf.c_str());
            auto canon = std::filesystem::canonical(exe_p, yt_ec);
            if (!yt_ec) exe_p = canon;
            yt_ec.clear();
            // Inside VMP.app/Contents/MacOS/VMP -> VMP.app/Contents/scripts/vmp_yt_resolve.py
            auto p_bundle = exe_p.parent_path().parent_path() / "scripts" / "vmp_yt_resolve.py";
            if (std::filesystem::exists(p_bundle, yt_ec) && !yt_ec) return p_bundle.string();
            yt_ec.clear();
            auto p_res = exe_p.parent_path().parent_path() / "Resources" / "vmp_yt_resolve.py";
            if (std::filesystem::exists(p_res, yt_ec) && !yt_ec) return p_res.string();
            yt_ec.clear();
            auto p1 = exe_p.parent_path() / "scripts" / "vmp_yt_resolve.py";
            if (std::filesystem::exists(p1, yt_ec) && !yt_ec) return p1.string();
            yt_ec.clear();
            auto p2 = exe_p.parent_path().parent_path() / "desktop" / "scripts" / "vmp_yt_resolve.py";
            if (std::filesystem::exists(p2, yt_ec) && !yt_ec) return p2.string();
            yt_ec.clear();
        }
    }
    if (const char* home = std::getenv("HOME")) {
        std::string p_user = std::string(home) + "/.local/share/vmp/vmp_yt_resolve.py";
        if (std::filesystem::exists(p_user, yt_ec) && !yt_ec) return p_user;
        yt_ec.clear();
        std::string p_bin = std::string(home) + "/.local/bin/vmp_yt_resolve.py";
        if (std::filesystem::exists(p_bin, yt_ec) && !yt_ec) return p_bin;
    }
#else
    char result[PATH_MAX];
    ssize_t count = readlink("/proc/self/exe", result, sizeof(result) - 1);
    std::error_code yt_ec;
    if (count > 0 && count < static_cast<ssize_t>(sizeof(result) - 1)) {
        std::filesystem::path exe_p(std::string(result, static_cast<size_t>(count)));
        auto p1 = exe_p.parent_path() / "scripts" / "vmp_yt_resolve.py";
        if (std::filesystem::exists(p1, yt_ec) && !yt_ec) return p1.string();
        yt_ec.clear();
        auto p2 = exe_p.parent_path().parent_path() / "desktop" / "scripts" / "vmp_yt_resolve.py";
        if (std::filesystem::exists(p2, yt_ec) && !yt_ec) return p2.string();
        yt_ec.clear();
    }
    if (const char* home = std::getenv("HOME")) {
        std::string p_user = std::string(home) + "/.local/share/vmp/vmp_yt_resolve.py";
        if (std::filesystem::exists(p_user, yt_ec) && !yt_ec) return p_user;
        yt_ec.clear();
        std::string p_bin = std::string(home) + "/.local/bin/vmp_yt_resolve.py";
        if (std::filesystem::exists(p_bin, yt_ec) && !yt_ec) return p_bin;
        yt_ec.clear();
    }
    if (std::filesystem::exists("/usr/local/share/vmp/vmp_yt_resolve.py", yt_ec) && !yt_ec) {
        return "/usr/local/share/vmp/vmp_yt_resolve.py";
    }
    yt_ec.clear();
    if (std::filesystem::exists("/usr/share/vmp/vmp_yt_resolve.py", yt_ec) && !yt_ec) {
        return "/usr/share/vmp/vmp_yt_resolve.py";
    }
#endif
    return "";
}

static bool has_unsafe_url_chars(const std::string& s) {
    for (unsigned char c : s) {
        if (c == '\r' || c == '\n' || c == '\0') return true;
#ifdef _WIN32
        if (c == '"') return true;
#endif
    }
    return false;
}

static std::string shell_quote_arg(const std::string& arg) {
#ifdef _WIN32
    return "\"" + arg + "\"";
#else
    std::string out = "'";
    for (char c : arg) {
        if (c == '\'') {
            out += "'\\''";
        } else {
            out += c;
        }
    }
    out += "'";
    return out;
#endif
}

static YouTubeVideoInfo resolve_youtube_stream(const std::string& yt_url) {
    YouTubeVideoInfo info;
    info.original_url = yt_url;
    if (yt_url.empty() || has_unsafe_url_chars(yt_url)) {
        return info;
    }

    std::string script_path = get_yt_resolve_script_path();
    std::string raw_output;

#ifdef _WIN32
    const std::wstring wurl = win_utf8_to_wide(yt_url);
    const std::wstring inline_py =
        L"import sys,subprocess,json; "
        L"hasattr(sys.stdout,'reconfigure') and sys.stdout.reconfigure(encoding='utf-8',errors='replace'); "
        L"u=sys.argv[1]; "
        L"d=json.loads(subprocess.check_output(['yt-dlp','-J','--no-warnings','--',u],encoding='utf-8',errors='replace',timeout=35,creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0))); "
        L"print('TITLE=' + str(d.get('title','YouTube Video'))); "
        L"print('DURATION=' + str(d.get('duration',0.0))); "
        L"fmts=d.get('formats',[]); "
        L"a_u=next((f['url'] for it in ['140','251','250','249','139','234','233'] for f in fmts if str(f.get('format_id'))==it and f.get('url')),''); "
        L"a_u=a_u or next((f['url'] for f in fmts if f.get('acodec')!='none' and f.get('vcodec')=='none' and f.get('url')),''); "
        L"print('AUDIO_URL=' + a_u); "
        L"vf=[f for f in fmts if f.get('vcodec')!='none' and f.get('url')]; "
        L"vf and print('QUALITY=Auto|0|' + vf[-1]['url']); "
        L"bh={}; [bh.setdefault(f['height'],[]).append(f) for f in vf if f.get('height')]; "
        L"[print(f\"QUALITY={('8K' if h>=4320 else '4K' if h>=2160 else '1440p' if h>=1440 else '1080p' if h>=1080 else '720p' if h>=720 else f'{h}p')}{(' ' + str(int(round(bc.get('fps') or 30))) + 'fps') if int(round(bc.get('fps') or 30))>=45 else ''}|{h}|{bc['url']}\") "
        L"for h in sorted(bh.keys(),reverse=True) "
        L"for bc in [max(bh[h],key=lambda x:(x.get('fps') or 30.0, 3 if (('avc1' in str(x.get('vcodec',''))) if h<=1080 else ('vp9' in str(x.get('vcodec','')) or 'vp09' in str(x.get('vcodec','')))) else 1))]]";

    std::vector<std::vector<std::wstring>> launchers = {
        { L"python3", L"-X", L"utf8" },
        { L"python",  L"-X", L"utf8" },
        { L"py",      L"-3", L"-X", L"utf8" }
    };
    for (auto cmd_args : launchers) {
        if (!script_path.empty()) {
            cmd_args.push_back(win_utf8_to_wide(script_path));
            cmd_args.push_back(wurl);
        } else {
            cmd_args.push_back(L"-c");
            cmd_args.push_back(inline_py);
            cmd_args.push_back(wurl);
        }
        if (win_run_process_capture(cmd_args, raw_output, 40000) && raw_output.find("QUALITY=") != std::string::npos) {
            break;
        }
        raw_output.clear();
    }
    if (raw_output.empty()) {
        std::cerr << "[VMP YouTube] Could not resolve URL (ensure python and yt-dlp are installed)." << std::endl;
        return info;
    }
    std::istringstream iss(raw_output);
    std::string line;
    while (std::getline(iss, line)) {
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        if (line.rfind("TITLE=", 0) == 0) {
            info.title = line.substr(6);
        } else if (line.rfind("DURATION=", 0) == 0) {
            try { info.duration = std::stod(line.substr(9)); } catch (...) {}
        } else if (line.rfind("AUDIO_URL=", 0) == 0) {
            info.audio_url = line.substr(10);
        } else if (line.rfind("QUALITY=", 0) == 0) {
            std::string q_str = line.substr(8);
            size_t p1 = q_str.find('|');
            if (p1 != std::string::npos) {
                size_t p2 = q_str.find('|', p1 + 1);
                if (p2 != std::string::npos) {
                    std::string lbl = q_str.substr(0, p1);
                    int h = 0;
                    try { h = std::stoi(q_str.substr(p1 + 1, p2 - p1 - 1)); } catch (...) {}
                    std::string u = q_str.substr(p2 + 1);
                    YouTubeQualityOption opt;
                    opt.label = lbl;
                    opt.height = h;
                    opt.video_url = u;
                    info.qualities.push_back(opt);
                }
            }
        }
    }
#else
    std::string cmd;
    if (!script_path.empty()) {
        cmd = "python3 " + shell_quote_arg(script_path) + " " + shell_quote_arg(yt_url) + " 2>/dev/null";
    } else {
        cmd = "python3 -c 'import sys,subprocess,json; u=sys.argv[1]; d=json.loads(subprocess.check_output([\"yt-dlp\",\"-J\",\"--no-warnings\",\"--\",u])); "
              "print(\"TITLE=\" + d.get(\"title\", \"YouTube Video\")); print(\"DURATION=\" + str(d.get(\"duration\", 0.0))); "
              "a_u=\"\"; "
              "for itag in [\"140\",\"251\",\"250\",\"249\",\"139\",\"234\"]: "
              "  for f in d.get(\"formats\",[]): "
              "    if str(f.get(\"format_id\"))==itag and f.get(\"url\"): a_u=f.get(\"url\"); break\n"
              "  if a_u: break\n"
              "print(\"AUDIO_URL=\" + a_u); "
              "vf=[f for f in d.get(\"formats\",[]) if f.get(\"vcodec\")!=\"none\" and f.get(\"url\")]; "
              "if vf: print(\"QUALITY=Auto|0|\" + vf[-1][\"url\"]); "
              "bh={}; "
              "for f in vf: "
              "  h=f.get(\"height\"); "
              "  if h: bh.setdefault(h,[]).append(f)\n"
              "for h in sorted(bh.keys(), reverse=True): "
              "  c=bh[h]; "
              "  def sc(x): "
              "    fps=x.get(\"fps\") or 30.0; vc=str(x.get(\"vcodec\",\"\")); "
              "    cs=3 if (\"avc1\" in vc if h<=1080 else (\"vp9\" in vc or \"vp09\" in vc)) else 1; return (fps,cs)\n"
              "  bc=max(c, key=sc); fps_i=int(round(bc.get(\"fps\") or 30.0)); "
              "  lbl=(\"8K\" if h>=4320 else (\"4K\" if h>=2160 else (\"1440p\" if h>=1440 else (\"1080p\" if h>=1080 else (\"720p\" if h>=720 else f\"{h}p\"))))); "
              "  if fps_i>=45: lbl+=f\" {fps_i}fps\"; "
              "  print(f\"QUALITY={lbl}|{h}|\" + bc.get(\"url\"))' " + shell_quote_arg(yt_url) + " 2>/dev/null";
    }

    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) return info;

    char buffer[4096];
    while (fgets(buffer, sizeof(buffer), pipe)) {
        std::string line(buffer);
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        if (line.rfind("TITLE=", 0) == 0) {
            info.title = line.substr(6);
        } else if (line.rfind("DURATION=", 0) == 0) {
            try { info.duration = std::stod(line.substr(9)); } catch (...) {}
        } else if (line.rfind("AUDIO_URL=", 0) == 0) {
            info.audio_url = line.substr(10);
        } else if (line.rfind("QUALITY=", 0) == 0) {
            std::string q_str = line.substr(8);
            size_t p1 = q_str.find('|');
            if (p1 != std::string::npos) {
                size_t p2 = q_str.find('|', p1 + 1);
                if (p2 != std::string::npos) {
                    std::string lbl = q_str.substr(0, p1);
                    int h = 0;
                    try { h = std::stoi(q_str.substr(p1 + 1, p2 - p1 - 1)); } catch (...) {}
                    std::string u = q_str.substr(p2 + 1);
                    YouTubeQualityOption opt;
                    opt.label = lbl;
                    opt.height = h;
                    opt.video_url = u;
                    info.qualities.push_back(opt);
                }
            }
        }
    }
    pclose(pipe);
#endif

    if (!info.qualities.empty()) {
        info.is_valid = true;
        info.selected_quality_idx = 0;
        for (size_t i = 0; i < info.qualities.size(); i++) {
            if (info.qualities[i].height == 1080) {
                info.selected_quality_idx = static_cast<int>(i);
                break;
            }
        }
    }
    return info;
}

static std::vector<PlaylistChannel> parse_m3u_channels(const std::string& content) {
    std::vector<PlaylistChannel> channels;
    channels.reserve(2048);
    std::istringstream stream(content);
    std::string line;
    PlaylistChannel current;
    bool has_channel = false;

    while (std::getline(stream, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.erase(line.begin());
        if (line.empty()) continue;

        if (line.rfind("#EXTINF:", 0) == 0) {
            current = PlaylistChannel();
            has_channel = true;

            size_t grp_pos = line.find("group-title=\"");
            if (grp_pos != std::string::npos) {
                size_t start = grp_pos + 13;
                size_t end = line.find("\"", start);
                if (end != std::string::npos) {
                    current.group = line.substr(start, end - start);
                }
            }

            size_t comma = line.find_last_of(',');
            if (comma != std::string::npos && comma + 1 < line.size()) {
                current.name = line.substr(comma + 1);
                while (!current.name.empty() && current.name.front() == ' ') current.name.erase(current.name.begin());
                while (!current.name.empty() && current.name.back() == ' ') current.name.pop_back();
            } else {
                current.name = "Channel " + std::to_string(channels.size() + 1);
            }
        } else if (!line.empty() && line[0] != '#') {
            current.url = line;
            if (!has_channel) {
                size_t last_slash = line.find_last_of("/\\");
                current.name = (last_slash != std::string::npos && last_slash + 1 < line.size()) ?
                               line.substr(last_slash + 1) : ("Stream " + std::to_string(channels.size() + 1));
            }
            channels.push_back(current);
            has_channel = false;
        }
    }
    return channels;
}

static std::string read_url_or_file(const std::string& path_or_url) {
    if (path_or_url.rfind("http://", 0) == 0 || path_or_url.rfind("https://", 0) == 0) {
        if (has_unsafe_url_chars(path_or_url)) return "";
#ifdef _WIN32
        return win_http_get(path_or_url);
#else
        std::string cmd = "curl -s -L --max-time 15 -- " + shell_quote_arg(path_or_url) + " 2>/dev/null";
        FILE* pipe = popen(cmd.c_str(), "r");
        if (!pipe) return "";
        std::string content;
        char buf[8192];
        while (fgets(buf, sizeof(buf), pipe)) {
            content += buf;
        }
        pclose(pipe);
        return content;
#endif
    } else {
        std::ifstream ifs(vmp_path_from_utf8(path_or_url), std::ios::binary);
        if (!ifs) return "";
        return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }
}

static double g_scroll_y = 0.0;
static void scroll_callback(GLFWwindow* window, double xoffset, double yoffset) {
    (void)window;
    (void)xoffset;
    g_scroll_y += yoffset;
}

static std::vector<std::string> g_dropped_files;
static std::mutex g_dropped_mutex;
static void drop_callback(GLFWwindow* window, int count, const char** paths) {
    (void)window;
    std::lock_guard<std::mutex> lock(g_dropped_mutex);
    for (int i = 0; i < count; i++) {
        if (paths[i]) g_dropped_files.push_back(paths[i]);
    }
}

static void framebuffer_size_callback(GLFWwindow* window, int width, int height) {
    (void)window;
    if (width > 0 && height > 0) {
        glViewport(0, 0, width, height);
    }
}

static std::string g_char_input_buffer = "";
static std::mutex g_char_input_mutex;
static void char_callback(GLFWwindow* window, unsigned int codepoint) {
    (void)window;
    if (codepoint >= 32 && codepoint <= 126) {
        std::lock_guard<std::mutex> lock(g_char_input_mutex);
        g_char_input_buffer += static_cast<char>(codepoint);
    }
}

int main(int argc, char** argv) {
#ifdef _WIN32
    struct WinLogGuard {
        std::ofstream log_file;
        std::mutex log_mtx;
        std::streambuf* orig_cout = nullptr;
        std::streambuf* orig_cerr = nullptr;
        WinLogTeeBuf* cout_tee = nullptr;
        WinLogTeeBuf* cerr_tee = nullptr;

        WinLogGuard() {
            const wchar_t* appdata = _wgetenv(L"APPDATA");
            if (appdata && appdata[0] != L'\0') {
                std::filesystem::path log_dir = std::filesystem::path(appdata) / L"vmp";
                std::error_code ec;
                std::filesystem::create_directories(log_dir, ec);
                log_file.open(log_dir / L"vmp.log", std::ios::trunc);
                if (log_file.is_open()) {
                    orig_cout = std::cout.rdbuf();
                    orig_cerr = std::cerr.rdbuf();
                    cout_tee = new WinLogTeeBuf(orig_cout, &log_file, &log_mtx);
                    cerr_tee = new WinLogTeeBuf(orig_cerr, &log_file, &log_mtx);
                    std::cout.rdbuf(cout_tee);
                    std::cerr.rdbuf(cerr_tee);
                }
            }
        }
        ~WinLogGuard() {
            if (orig_cout) std::cout.rdbuf(orig_cout);
            if (orig_cerr) std::cerr.rdbuf(orig_cerr);
            delete cout_tee;
            delete cerr_tee;
            if (log_file.is_open()) log_file.close();
        }
    } win_log_guard;

    std::vector<std::string> args_utf8;
    int wargc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    if (wargv && wargc > 0) {
        args_utf8.reserve(wargc);
        for (int i = 0; i < wargc; ++i) {
            args_utf8.push_back(win_wide_to_utf8(wargv[i]));
        }
        LocalFree(wargv);
    } else {
        for (int i = 0; i < argc; ++i) args_utf8.emplace_back(argv[i] ? argv[i] : "");
    }
#else
    std::vector<std::string> args_utf8;
    for (int i = 0; i < argc; ++i) args_utf8.emplace_back(argv[i] ? argv[i] : "");
#endif

    std::cout << "============================================================" << std::endl;
    std::cout << "      VMP ENGINE " VMP_VERSION_STRING " - Video Max Player Platform    " << std::endl;
    std::cout << "  High-Performance | Audio Sync | HDR Shaders | Telemetry   " << std::endl;
    std::cout << "============================================================" << std::endl;

    std::vector<std::string> playlist_files;
    std::string export_filepath = "";
    bool hw_accel_cli_override = false;
    for (size_t i = 1; i < args_utf8.size(); i++) {
        std::string arg = args_utf8[i];
        if (arg == "--export-stats") {
            if (i + 1 < args_utf8.size()) {
                export_filepath = args_utf8[i + 1];
                i++;
            }
        } else if (arg == "--hw-accel") {
            if (i + 1 < args_utf8.size()) {
                std::string mode_str = args_utf8[i + 1];
                setenv("VMP_HW_ACCEL", mode_str.c_str(), 1);
                hw_accel_cli_override = true;
                i++;
            }
        } else if (arg == "--no-hw" || arg == "--cpu") {
            setenv("VMP_HW_ACCEL", "cpu", 1);
            setenv("VMP_FORCE_CPU", "1", 1);
            hw_accel_cli_override = true;
        } else if (arg == "--force-hw") {
#if defined(_WIN32) || defined(__APPLE__)
            setenv("VMP_HW_ACCEL", "hw", 1);
#else
            setenv("VMP_HW_ACCEL", "vaapi", 1);
#endif
            hw_accel_cli_override = true;
        } else if (arg == "--vaapi") {
            setenv("VMP_HW_ACCEL", "vaapi", 1);
            hw_accel_cli_override = true;
        } else if (arg == "--version" || arg == "-v") {
#if defined(_WIN32)
            std::string platform = "Windows x64";
#elif defined(__APPLE__)
            std::string platform = "macOS";
#else
            std::string platform = "Linux x86_64";
#endif
            std::cout << "\nVMP " << VMP_VERSION_STRING << " (" << platform << ")" << std::endl;
            std::cout << "Ultra-Native High-Performance Video Max Player Engine" << std::endl;
            std::cout << "Version: " << VMP_VERSION_STRING << " (Beta Preview)" << std::endl;
            std::cout << "Standard: C++23 | Optimizations: Native Hardware, LTO" << std::endl;
            std::cout << "Graphics: OpenGL 3.3 Core Profile | Audio: SDL2" << std::endl;
            std::cout << "Decoders: FFmpeg libavcodec + VA-API / NVDEC / VideoToolbox + Multi-Thread" << std::endl;
            std::cout << "License: Apache-2.0" << std::endl;
            return 0;
        } else if (arg == "--help" || arg == "-h") {
            std::cout << "\n[Usage]: VMP [path_to_video_file] [options]" << std::endl;
#ifdef _WIN32
            std::cout << "         VMP sample.mp4 --hw-accel <auto|d3d11va|dxva2|cuda|qsv|vulkan|cpu>" << std::endl;
#elif defined(__APPLE__)
            std::cout << "         VMP sample.mp4 --hw-accel <auto|videotoolbox|cpu>" << std::endl;
#else
            std::cout << "         VMP sample.mp4 --hw-accel <auto|vaapi|cuda|cpu>" << std::endl;
#endif
            std::cout << "         VMP sample.mp4 --export-stats report.json" << std::endl;
            std::cout << "         VMP --version" << std::endl;
            return 0;
        } else {
            if (is_image_file(arg)) {
                std::cerr << "[VMP Error] Image files are not supported: " << arg 
                          << " (VMP is dedicated to video playback only)" << std::endl;
                return 1;
            } else {
                playlist_files.push_back(arg);
            }
        }
    }

    size_t current_file_idx = 0;
    std::string video_filename = "";
    bool show_stats = false;
    bool loop_mode = false;
    std::string video_size = "N/A";
    std::string video_date = "N/A";

    std::string srt_filepath = "";
    std::vector<SubtitleEntry> subtitle_entries;
    bool show_subtitles = true;
    bool auto_resume_enabled = true;
    std::string osd_notification = "";
    auto osd_notification_time = std::chrono::high_resolution_clock::now();

    if (!glfwInit()) {
        std::cerr << "[VMP Error] Failed to initialize GLFW!" << std::endl;
        return -1;
    }

    Updater::CleanupOldExecutable();

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_AUTO_ICONIFY, GLFW_FALSE);
#ifdef __APPLE__
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#endif

    // Set window class and instance hints so that window managers and taskbars/panels (X11 & Wayland)
    // associate the window with vmp.desktop rather than defaulting to the window title ("VMP").
    // This ensures the app icon remains consistent and does not change or revert to default when multiple windows are open and grouped.
#if defined(GLFW_X11_CLASS_NAME) && defined(GLFW_X11_INSTANCE_NAME)
    glfwWindowHintString(GLFW_X11_CLASS_NAME, "vmp");
    glfwWindowHintString(GLFW_X11_INSTANCE_NAME, "vmp");
#endif
#if defined(GLFW_WAYLAND_APP_ID)
    glfwWindowHintString(GLFW_WAYLAND_APP_ID, "vmp");
#endif

    GLFWwindow* window = glfwCreateWindow(1024, 576, "VMP", NULL, NULL);
    if (!window) {
        std::cerr << "[VMP Error] Failed to create OpenGL Window!" << std::endl;
        glfwTerminate();
        return -1;
    }

#ifdef _WIN32
    auto apply_win32_dark_titlebar = [](HWND hwnd) {
        if (!hwnd) return;
        BOOL dark_mode = TRUE;
        DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark_mode, sizeof(dark_mode));
        DwmSetWindowAttribute(hwnd, 19 /* legacy dark mode attr */, &dark_mode, sizeof(dark_mode));
        COLORREF caption_color = RGB(26, 33, 45); // #1A212D Midnight Navy matching Menu Bar
        DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &caption_color, sizeof(caption_color));
        COLORREF title_text_color = RGB(226, 232, 240); // #E2E8F0 Clean Silver White
        DwmSetWindowAttribute(hwnd, 36 /* DWMWA_TEXT_COLOR */, &title_text_color, sizeof(title_text_color));
    };
    apply_win32_dark_titlebar(glfwGetWin32Window(window));

    auto update_win32_menu_dpi = [](HWND hwnd) {
        typedef UINT (WINAPI *GetDpiForWindowProc)(HWND);
        static GetDpiForWindowProc pGetDpi = reinterpret_cast<GetDpiForWindowProc>(
            GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
        UINT dpi = 96;
        if (pGetDpi && hwnd) {
            UINT d = pGetDpi(hwnd);
            if (d > 0) dpi = d;
        } else if (hwnd) {
            HDC hdc = GetDC(hwnd);
            if (hdc) {
                int dy = GetDeviceCaps(hdc, LOGPIXELSY);
                if (dy > 0) dpi = static_cast<UINT>(dy);
                ReleaseDC(hwnd, hdc);
            }
        }
        ShaderRenderer::set_menu_dpi_scale(static_cast<float>(dpi) / 96.0f);
    };
    update_win32_menu_dpi(glfwGetWin32Window(window));
    glfwSetWindowContentScaleCallback(window, [](GLFWwindow* /*win*/, float xscale, float yscale) {
        ShaderRenderer::set_menu_dpi_scale(std::max(xscale, yscale));
    });
#endif

    // Set Window Icon with multiple resolutions (128, 64, 48, 32, 16)
    // for crisp display across taskbars, alt-tab switchers, and window decorations
    auto downsample_rgba_box = [](const uint8_t* src, int src_w, int src_h, int dst_w, int dst_h) -> std::vector<uint8_t> {
        std::vector<uint8_t> dst(dst_w * dst_h * 4);
        for (int y = 0; y < dst_h; y++) {
            int y0 = (y * src_h) / dst_h;
            int y1 = ((y + 1) * src_h) / dst_h;
            if (y1 <= y0) y1 = y0 + 1;
            for (int x = 0; x < dst_w; x++) {
                int x0 = (x * src_w) / dst_w;
                int x1 = ((x + 1) * src_w) / dst_w;
                if (x1 <= x0) x1 = x0 + 1;
                uint32_t r = 0, g = 0, b = 0, a = 0;
                int count = 0;
                for (int sy = y0; sy < y1; sy++) {
                    for (int sx = x0; sx < x1; sx++) {
                        int idx = (sy * src_w + sx) * 4;
                        r += src[idx + 0];
                        g += src[idx + 1];
                        b += src[idx + 2];
                        a += src[idx + 3];
                        count++;
                    }
                }
                int dst_idx = (y * dst_w + x) * 4;
                dst[dst_idx + 0] = (uint8_t)(r / count);
                dst[dst_idx + 1] = (uint8_t)(g / count);
                dst[dst_idx + 2] = (uint8_t)(b / count);
                dst[dst_idx + 3] = (uint8_t)(a / count);
            }
        }
        return dst;
    };

    std::vector<uint8_t> icon_64 = downsample_rgba_box(VMP_APP_ICON_RGBA, 128, 128, 64, 64);
    std::vector<uint8_t> icon_48 = downsample_rgba_box(VMP_APP_ICON_RGBA, 128, 128, 48, 48);
    std::vector<uint8_t> icon_32 = downsample_rgba_box(VMP_APP_ICON_RGBA, 128, 128, 32, 32);
    std::vector<uint8_t> icon_16 = downsample_rgba_box(VMP_APP_ICON_RGBA, 128, 128, 16, 16);

    GLFWimage app_icons[5];
    app_icons[0] = { VMP_APP_ICON_SIZE, VMP_APP_ICON_SIZE, const_cast<unsigned char*>(VMP_APP_ICON_RGBA) };
    app_icons[1] = { 64, 64, icon_64.data() };
    app_icons[2] = { 48, 48, icon_48.data() };
    app_icons[3] = { 32, 32, icon_32.data() };
    app_icons[4] = { 16, 16, icon_16.data() };
    glfwSetWindowIcon(window, 5, app_icons);

    int windowed_x = 100, windowed_y = 100;
    int windowed_w = 1024, windowed_h = 576;

    // Center Window Immediately on Primary Monitor Workarea
    GLFWmonitor* primary_mon = glfwGetPrimaryMonitor();
    if (primary_mon) {
        int work_x = 0, work_y = 0, work_w = 1920, work_h = 1080;
        glfwGetMonitorWorkarea(primary_mon, &work_x, &work_y, &work_w, &work_h);
        windowed_x = work_x + (work_w - windowed_w) / 2;
        windowed_y = work_y + (work_h - windowed_h) / 2;
        glfwSetWindowPos(window, windowed_x, windowed_y);
    }

    glfwMakeContextCurrent(window);
    glfwSwapInterval(1); // Standard VSync mode for tear-free, smooth rendering and low CPU usage
    glfwSetInputMode(window, GLFW_STICKY_MOUSE_BUTTONS, GLFW_TRUE);
    glfwSetScrollCallback(window, scroll_callback);
    glfwSetDropCallback(window, drop_callback);
    glfwSetFramebufferSizeCallback(window, framebuffer_size_callback);
    glfwSetCharCallback(window, char_callback);

    ShaderRenderer renderer;
    if (!renderer.init_gl_shaders()) {
        std::cerr << "[VMP Error] Failed to initialize Shader Renderer!" << std::endl;
        return -1;
    }

    VideoPlayer player;
    TelemetryExporter telemetry;

    bool is_fullscreen = false;
    int active_menu_idx = -1;
    bool show_about_dialog = false;
    bool show_network_dialog = false;
    std::vector<PlaylistChannel> playlist_channels;
    int current_channel_idx = 0;
    bool show_playlist_panel = false;
    float playlist_scroll_y = 0.0f;
    std::string playlist_filter_query = "";
    bool playlist_search_focused = false;
    std::string network_url_input = "";
    bool network_input_focused = true;
    bool show_more_options_checked = false;
    bool backspace_key_prev = false;
    auto backspace_press_time = std::chrono::high_resolution_clock::now();
    bool enter_key_prev = false;
    bool v_key_prev = false;
    bool context_menu_active = false;
    float context_menu_x = 0.0f;
    float context_menu_y = 0.0f;
    int context_submenu_idx = -1;
    bool mouse_right_prev = false;
    bool opened_from_gallery = false;
    auto last_playback_start_time = std::chrono::high_resolution_clock::now();
    YouTubeVideoInfo current_youtube_info;
    bool is_youtube_active = false;
    bool show_quality_menu = false;

    auto get_window_monitor_fn = [](GLFWwindow* win) -> GLFWmonitor* {
        int wx, wy, ww, wh;
        glfwGetWindowPos(win, &wx, &wy);
        glfwGetWindowSize(win, &ww, &wh);
        int count = 0;
        GLFWmonitor** monitors = glfwGetMonitors(&count);
        if (!monitors || count == 0) return glfwGetPrimaryMonitor();
        GLFWmonitor* best = monitors[0];
        int max_overlap = -1;
        for (int i = 0; i < count; i++) {
            int mx, my;
            glfwGetMonitorPos(monitors[i], &mx, &my);
            const GLFWvidmode* mode = glfwGetVideoMode(monitors[i]);
            if (!mode) continue;
            int overlap_x = std::max(0, std::min(wx + ww, mx + mode->width) - std::max(wx, mx));
            int overlap_y = std::max(0, std::min(wy + wh, my + mode->height) - std::max(wy, my));
            int overlap = overlap_x * overlap_y;
            if (overlap > max_overlap) {
                max_overlap = overlap;
                best = monitors[i];
            }
        }
        return best ? best : glfwGetPrimaryMonitor();
    };

    int width = 1024, height = 576;
    double mx = 0.0, my = 0.0;
#ifdef _WIN32
    WINDOWPLACEMENT win32_saved_placement{};
    RECT win32_saved_rect{};
    LONG_PTR win32_saved_style = 0;
    LONG_PTR win32_saved_ex_style = 0;
    bool win32_was_maximized = false;
    bool win32_has_saved_state = false;
#endif

    auto toggle_fullscreen_fn = [&](GLFWwindow* win) {
        active_menu_idx = -1;
        context_menu_active = false;
        context_submenu_idx = -1;
#ifdef _WIN32
        HWND hwnd = glfwGetWin32Window(win);
        if (hwnd) {
            if (!is_fullscreen) {
                win32_saved_placement = {};
                win32_saved_placement.length = sizeof(WINDOWPLACEMENT);
                GetWindowPlacement(hwnd, &win32_saved_placement);
                GetWindowRect(hwnd, &win32_saved_rect);
                win32_was_maximized = (IsZoomed(hwnd) != FALSE);
                if (win32_was_maximized) {
                    win32_saved_placement.showCmd = SW_SHOWMAXIMIZED;
                } else {
                    glfwGetWindowPos(win, &windowed_x, &windowed_y);
                    glfwGetWindowSize(win, &windowed_w, &windowed_h);
                    windowed_w = std::max(640, windowed_w);
                    windowed_h = std::max(360, windowed_h);
                }
                win32_saved_style = GetWindowLongPtrW(hwnd, GWL_STYLE);
                win32_saved_ex_style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
                win32_has_saved_state = true;

                HMONITOR hmon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi{};
                mi.cbSize = sizeof(MONITORINFO);
                if (GetMonitorInfoW(hmon, &mi)) {
                    // Use DWM-friendly borderless fullscreen to avoid exclusive mode-switch / OpenGL flicker
                    BOOL disable_trans = TRUE;
                    DwmSetWindowAttribute(hwnd, 3 /* DWMWA_TRANSITIONS_FORCEDISABLED */, &disable_trans, sizeof(disable_trans));
                    DWORD corner_pref = 1 /* DWMWCP_DONOTROUND */;
                    DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner_pref, sizeof(corner_pref));

                    LONG_PTR fs_style = (win32_saved_style & ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_MAXIMIZE)) | WS_POPUP | WS_VISIBLE;
                    LONG_PTR fs_ex_style = win32_saved_ex_style & ~(WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE | WS_EX_TOPMOST);
                    SetWindowLongPtrW(hwnd, GWL_STYLE, fs_style);
                    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, fs_ex_style);

                    int mw = mi.rcMonitor.right - mi.rcMonitor.left;
                    int mh = mi.rcMonitor.bottom - mi.rcMonitor.top;
                    SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mw, mh,
                                 SWP_NOOWNERZORDER | SWP_FRAMECHANGED | SWP_NOCOPYBITS | SWP_SHOWWINDOW);

                    disable_trans = FALSE;
                    DwmSetWindowAttribute(hwnd, 3 /* DWMWA_TRANSITIONS_FORCEDISABLED */, &disable_trans, sizeof(disable_trans));
                    is_fullscreen = true;
                    std::cout << "\n[VMP Engine] Fullscreen Mode: ENABLED (" << mw << "x" << mh << ", Borderless)" << std::endl;
                }
            } else {
                if (win32_has_saved_state) {
                    BOOL disable_trans = TRUE;
                    DwmSetWindowAttribute(hwnd, 3 /* DWMWA_TRANSITIONS_FORCEDISABLED */, &disable_trans, sizeof(disable_trans));
                    DWORD corner_pref = 0 /* DWMWCP_DEFAULT */;
                    DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner_pref, sizeof(corner_pref));

                    LONG_PTR restore_style = (win32_saved_style & ~WS_MAXIMIZE) | WS_VISIBLE;
                    SetWindowLongPtrW(hwnd, GWL_STYLE, restore_style);
                    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, win32_saved_ex_style);
                    apply_win32_dark_titlebar(hwnd);

                    if (win32_was_maximized && win32_saved_placement.length == sizeof(WINDOWPLACEMENT)) {
                        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED | SWP_NOCOPYBITS);
                        win32_saved_placement.showCmd = SW_SHOWMAXIMIZED;
                        SetWindowPlacement(hwnd, &win32_saved_placement);
                    } else {
                        int rw = std::max(320L, win32_saved_rect.right - win32_saved_rect.left);
                        int rh = std::max(180L, win32_saved_rect.bottom - win32_saved_rect.top);
                        SetWindowPos(hwnd, HWND_NOTOPMOST, win32_saved_rect.left, win32_saved_rect.top, rw, rh,
                                     SWP_NOOWNERZORDER | SWP_FRAMECHANGED | SWP_NOCOPYBITS | SWP_SHOWWINDOW);
                    }

                    disable_trans = FALSE;
                    DwmSetWindowAttribute(hwnd, 3 /* DWMWA_TRANSITIONS_FORCEDISABLED */, &disable_trans, sizeof(disable_trans));
                } else {
                    glfwSetWindowMonitor(win, NULL, windowed_x, windowed_y, windowed_w, windowed_h, 0);
                }
                is_fullscreen = false;
                std::cout << "\n[VMP Engine] Fullscreen Mode: DISABLED (Windowed)" << std::endl;
            }
        }
#else
        if (!is_fullscreen) {
            glfwGetWindowPos(win, &windowed_x, &windowed_y);
            glfwGetWindowSize(win, &windowed_w, &windowed_h);
            windowed_w = std::max(640, windowed_w);
            windowed_h = std::max(360, windowed_h);
            GLFWmonitor* monitor = get_window_monitor_fn(win);
            if (!monitor) monitor = glfwGetPrimaryMonitor();
            if (monitor) {
                const GLFWvidmode* mode = glfwGetVideoMode(monitor);
                if (mode) {
                    glfwSetWindowMonitor(win, monitor, 0, 0, mode->width, mode->height, mode->refreshRate);
                    is_fullscreen = true;
                    std::cout << "\n[VMP Engine] Fullscreen Mode: ENABLED (" << mode->width << "x" << mode->height << ")" << std::endl;
                }
            }
        } else {
            glfwSetWindowMonitor(win, NULL, windowed_x, windowed_y, windowed_w, windowed_h, 0);
            is_fullscreen = false;
            std::cout << "\n[VMP Engine] Fullscreen Mode: DISABLED (Windowed)" << std::endl;
        }
#endif
        int fb_w = 0, fb_h = 0;
        glfwGetFramebufferSize(win, &fb_w, &fb_h);
        if (fb_w > 0 && fb_h > 0) {
            width = fb_w;
            height = fb_h;
            glViewport(0, 0, fb_w, fb_h);
            int cur_win_w = 0, cur_win_h = 0;
            glfwGetWindowSize(win, &cur_win_w, &cur_win_h);
            double raw_mx = 0.0, raw_my = 0.0;
            glfwGetCursorPos(win, &raw_mx, &raw_my);
            if (cur_win_w > 0 && cur_win_h > 0) {
                mx = raw_mx * (static_cast<double>(fb_w) / cur_win_w);
                my = raw_my * (static_cast<double>(fb_h) / cur_win_h);
            } else {
                mx = raw_mx;
                my = raw_my;
            }
        }
    };

    auto center_and_scale_window_fn = [&](int video_w, int video_h) {
        if (is_fullscreen || glfwGetWindowAttrib(window, GLFW_MAXIMIZED)) return; // Maintain fullscreen or maximized state if user has it active
        if (opened_from_gallery) {
            // Keep window size and position steady when playing from gallery to prevent window flickering / desktop exposure
            return;
        }

        GLFWmonitor* monitor = glfwGetPrimaryMonitor();
        if (!monitor) return;

        int work_x = 0, work_y = 0, work_w = 1920, work_h = 1080;
        glfwGetMonitorWorkarea(monitor, &work_x, &work_y, &work_w, &work_h);

        if (video_w <= 0 || video_h <= 0) {
            video_w = 1280;
            video_h = 720;
        }

        float menu_bar_h = ShaderRenderer::kMenuBarHeight;
        // Proportional comfortable medium bounds: ~70% to 75% max of monitor workarea (accounting for menu bar)
        float max_target_w = static_cast<float>(work_w) * 0.75f;
        float max_target_h = std::max(200.0f, static_cast<float>(work_h) * 0.75f - menu_bar_h);
        float min_target_w = std::min(640.0f, static_cast<float>(work_w) * 0.5f);
        float min_target_h = std::min(360.0f, static_cast<float>(work_h) * 0.5f);

        float target_w = static_cast<float>(video_w);
        float target_h = static_cast<float>(video_h);

        if (target_w > max_target_w || target_h > max_target_h) {
            float scale = std::min(max_target_w / target_w, max_target_h / target_h);
            target_w *= scale;
            target_h *= scale;
        } else if (target_w < min_target_w || target_h < min_target_h) {
            float scale = std::max(min_target_w / target_w, min_target_h / target_h);
            if (target_w * scale <= max_target_w && target_h * scale <= max_target_h) {
                target_w *= scale;
                target_h *= scale;
            }
        }

        int final_video_w = std::max(320, static_cast<int>(std::round(target_w)));
        int final_video_h = std::max(180, static_cast<int>(std::round(target_h)));

        // Window height includes the 26px menu bar so the video retains its exact, full resolution and aspect ratio!
        int final_w = final_video_w;
        int final_h = final_video_h + static_cast<int>(menu_bar_h);

        int pos_x = work_x + (work_w - final_w) / 2;
        int pos_y = work_y + (work_h - final_h) / 2;

        windowed_x = pos_x;
        windowed_y = pos_y;
        windowed_w = final_w;
        windowed_h = final_h;

        int cur_w = 0, cur_h = 0;
        glfwGetWindowSize(window, &cur_w, &cur_h);
        int cur_x = 0, cur_y = 0;
        glfwGetWindowPos(window, &cur_x, &cur_y);

        if (cur_w != final_w || cur_h != final_h) {
            glfwSetWindowSize(window, final_w, final_h);
        }
        if (cur_x != pos_x || cur_y != pos_y) {
            glfwSetWindowPos(window, pos_x, pos_y);
        }

        std::cout << "[VMP Engine] Window Centered & Scaled: Video Area " 
                  << final_video_w << "x" << final_video_h << " (Window " << final_w << "x" << final_h << " with Menu Bar) at (" 
                  << pos_x << ", " << pos_y << ")" << std::endl;
    };

    ThumbnailGenerator thumb_gen;
    std::vector<SubtitleTrack> available_sub_tracks;
    int current_sub_track_idx = -1;
    auto last_resume_save = std::chrono::high_resolution_clock::now();
    MprisManager mpris;

    // Lambda to load a file from playlist
    auto load_playlist_file_fn = [&](size_t idx) -> bool {
        if (idx >= playlist_files.size()) return false;
        
        // Save current video position before switching
        if (!video_filename.empty() && current_file_idx < playlist_files.size()) {
            ResumeManager::get_instance().save_position(playlist_files[current_file_idx], player.get_current_time(), player.get_duration());
        }
        current_file_idx = idx;

        std::string current_filepath = playlist_files[idx];
        std::string new_video_filename = current_filepath;
        if (!playlist_channels.empty() && current_channel_idx >= 0 && current_channel_idx < static_cast<int>(playlist_channels.size())) {
            new_video_filename = playlist_channels[current_channel_idx].name;
        } else {
            size_t last_slash = current_filepath.find_last_of("/\\");
            if (last_slash != std::string::npos) {
                new_video_filename = current_filepath.substr(last_slash + 1);
            }
        }
        
        player.close_file();
        thumb_gen.stop();
        if (!is_youtube_url(current_filepath)) {
            is_youtube_active = false;
            show_quality_menu = false;
            current_youtube_info = YouTubeVideoInfo{};
        }
        
        if (!player.open_file(current_filepath)) {
            std::cerr << "[VMP Error] Could not load file: " << current_filepath << std::endl;
            return false;
        }
        
        video_filename = new_video_filename;
        video_size = get_file_size_string(current_filepath);
        video_date = get_file_date_string(current_filepath);
        
        // Start low-overhead background thumbnail generator
        thumb_gen.start_generation(current_filepath, player.get_duration());

        // Find and load all available subtitles (ASS, SSA, SRT)
        available_sub_tracks = SubtitleParser::find_subtitle_tracks_for_video(current_filepath);
        subtitle_entries.clear();
        current_sub_track_idx = -1;
        if (!available_sub_tracks.empty()) {
            current_sub_track_idx = 0;
            subtitle_entries = available_sub_tracks[0].entries;
            std::cout << "[VMP Subtitles] Auto-loaded track: " << available_sub_tracks[0].title 
                      << " (" << subtitle_entries.size() << " entries)" << std::endl;
        }
        
        // Auto-scale and center window in middle of screen
        int video_w = player.get_stats().width;
        int video_h = player.get_stats().height;
        center_and_scale_window_fn(video_w, video_h);
        
        player.start();
        
        // Check for saved resume position
        double saved_pos = auto_resume_enabled ? ResumeManager::get_instance().get_saved_position(current_filepath) : 0.0;
        if (saved_pos > 8.0) {
            player.seek_to_time(saved_pos);
            bool has_hours = (player.get_duration() >= 3600.0);
            osd_notification = "Resumed: " + format_time(saved_pos, has_hours);
            std::cout << "\n[VMP Resume] Auto-resumed playback from: " << format_time(saved_pos, has_hours) << std::endl;
        } else {
            osd_notification = "Playing: " + video_filename;
        }
        osd_notification_time = std::chrono::high_resolution_clock::now();
        
        mpris.update_metadata(video_filename, player.get_duration());
        mpris.update_playback_status("Playing");
        last_playback_start_time = std::chrono::high_resolution_clock::now();
        
        return true;
    };

    auto run_dialog_cmd = [](const std::string& cmd) -> std::string {
        FILE* fp = popen(cmd.c_str(), "r");
        if (!fp) return "";
        char buf[1024];
        std::string res = "";
        if (fgets(buf, sizeof(buf), fp)) {
            res = buf;
            while (!res.empty() && (res.back() == '\n' || res.back() == '\r')) {
                res.pop_back();
            }
        }
        pclose(fp);
        return res;
    };

    auto open_folder_dialog_fn = [&]() -> std::string {
#ifdef _WIN32
        struct ComInitGuard {
            bool should_uninit = false;
            ComInitGuard() {
                HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
                if (SUCCEEDED(hr)) should_uninit = true;
            }
            ~ComInitGuard() {
                if (should_uninit) CoUninitialize();
            }
        } com_guard;

        IFileOpenDialog* pfd = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&pfd));
        if (SUCCEEDED(hr) && pfd) {
            DWORD opts = 0;
            if (SUCCEEDED(pfd->GetOptions(&opts))) {
                pfd->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
            }
            pfd->SetTitle(L"Select Folder with Videos - VMP Player");
            std::string selected_path;
            if (SUCCEEDED(pfd->Show(glfwGetWin32Window(window)))) {
                IShellItem* psi = nullptr;
                if (SUCCEEDED(pfd->GetResult(&psi)) && psi) {
                    PWSTR psz_path = nullptr;
                    if (SUCCEEDED(psi->GetDisplayName(SIGDN_FILESYSPATH, &psz_path)) && psz_path) {
                        selected_path = win_wide_to_utf8(psz_path);
                        CoTaskMemFree(psz_path);
                    }
                    psi->Release();
                }
            }
            pfd->Release();
            return selected_path;
        }

        // Fallback if IFileOpenDialog cannot be instantiated
        wchar_t path[MAX_PATH] = L"";
        BROWSEINFOW bi = { 0 };
        bi.hwndOwner = glfwGetWin32Window(window);
        bi.lpszTitle = L"Select Folder with Videos - VMP Player";
        bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
        if (pidl != 0) {
            BOOL ok = SHGetPathFromIDListW(pidl, path);
            CoTaskMemFree(pidl);
            return ok ? win_wide_to_utf8(path) : "";
        }
        return "";
#elif defined(__APPLE__)
        std::string res = run_dialog_cmd("osascript -e 'POSIX path of (choose folder with prompt \"Select Folder with Videos - VMP Player\")' 2>/dev/null");
        if (!res.empty()) return res;
        return "";
#else
        if (system("which zenity >/dev/null 2>&1") == 0) {
            std::string res = run_dialog_cmd("zenity --file-selection --directory --title=\"Select Folder with Videos - VMP Player\" 2>/dev/null");
            if (!res.empty()) return res;
        }
        if (system("which kdialog >/dev/null 2>&1") == 0) {
            std::string res = run_dialog_cmd("kdialog --getexistingdirectory . --title \"Select Folder with Videos - VMP Player\" 2>/dev/null");
            if (!res.empty()) return res;
        }
        if (system("which qarma >/dev/null 2>&1") == 0) {
            std::string res = run_dialog_cmd("qarma --file-selection --directory --title=\"Select Folder with Videos - VMP Player\" 2>/dev/null");
            if (!res.empty()) return res;
        }
        return "";
#endif
    };

    auto open_file_dialog_fn = [&]() -> std::string {
#ifdef _WIN32
        std::vector<wchar_t> filename(32768, L'\0');
        OPENFILENAMEW ofn;
        ZeroMemory(&ofn, sizeof(ofn));
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = glfwGetWin32Window(window);
        ofn.lpstrFilter = L"Media & Playlists\0*.mp4;*.mkv;*.webm;*.avi;*.mov;*.flv;*.ts;*.wmv;*.m4v;*.3gp;*.ogv;*.m2ts;*.m3u;*.m3u8\0All Files\0*.*\0";
        ofn.lpstrFile = filename.data();
        ofn.nMaxFile = static_cast<DWORD>(filename.size());
        ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
        ofn.lpstrTitle = L"Select Video / Playlist - VMP Player";
        if (GetOpenFileNameW(&ofn)) {
            return win_wide_to_utf8(filename.data());
        }
        return "";
#elif defined(__APPLE__)
        // Avoid restrictive UTI `of type` filter so .mkv, .webm, .m3u, .m3u8, etc. stay selectable on all Macs
        std::string res = run_dialog_cmd("osascript -e 'POSIX path of (choose file with prompt \"Select Video / Playlist - VMP Player\")' 2>/dev/null");
        if (!res.empty()) return res;
        return "";
#else
        if (system("which zenity >/dev/null 2>&1") == 0) {
            std::string res = run_dialog_cmd("zenity --file-selection --title=\"Select Video / Playlist - VMP Player\" --file-filter=\"Media & Playlists | *.mp4 *.mkv *.webm *.avi *.mov *.flv *.ts *.wmv *.m4v *.3gp *.ogv *.m2ts *.m3u *.m3u8\" 2>/dev/null");
            if (!res.empty()) return res;
        }
        if (system("which kdialog >/dev/null 2>&1") == 0) {
            std::string res = run_dialog_cmd("kdialog --getopenfilename . \"*.mp4 *.mkv *.webm *.avi *.mov *.flv *.ts *.wmv *.m4v *.3gp *.ogv *.m2ts *.m3u *.m3u8|Media & Playlists\" --title \"Select Video / Playlist - VMP Player\" 2>/dev/null");
            if (!res.empty()) return res;
        }
        if (system("which qarma >/dev/null 2>&1") == 0) {
            std::string res = run_dialog_cmd("qarma --file-selection --title=\"Select Video / Playlist - VMP Player\" 2>/dev/null");
            if (!res.empty()) return res;
        }
        return "";
#endif
    };

    auto open_url_dialog_fn = [&]() -> std::string {
#ifdef _WIN32
        return "";
#elif defined(__APPLE__)
        std::string res = run_dialog_cmd("osascript -e 'text returned of (display dialog \"Enter network stream URL (HTTP, HTTPS, RTSP, RTMP):\" default answer \"\" with title \"Open Network Stream - VMP Player\")' 2>/dev/null");
        if (!res.empty()) return res;
        return "";
#else
        if (system("which zenity >/dev/null 2>&1") == 0) {
            std::string res = run_dialog_cmd("zenity --entry --title=\"Open Network Stream - VMP Player\" --text=\"Enter network stream URL (HTTP, HTTPS, RTSP, RTMP):\" 2>/dev/null");
            if (!res.empty()) return res;
        }
        if (system("which kdialog >/dev/null 2>&1") == 0) {
            std::string res = run_dialog_cmd("kdialog --inputbox \"Enter network stream URL (HTTP, HTTPS, RTSP, RTMP):\" --title \"Open Network Stream - VMP Player\" 2>/dev/null");
            if (!res.empty()) return res;
        }
        return "";
#endif
    };

    enum class AppState {
        WELCOME,
        FOLDER_GALLERY,
        PLAYING
    };
    AppState app_state = AppState::WELCOME;
    int welcome_selected_idx = 0; // 0: Open File, 1: Select Folder, 2: Show Videos
    float welcome_pill_pos = 0.0f;
    float welcome_hover_boost = 0.0f;
    int welcome_pending_action = 0; // 0: none, 1: Open File, 2: Select Folder, 3: Show Videos
    auto welcome_pending_start_time = std::chrono::high_resolution_clock::time_point{};
    auto last_welcome_frame_time = std::chrono::high_resolution_clock::time_point{};
    bool welcome_anim_initialized = false;
    std::string current_folder_path = "";
    std::vector<FolderMediaItem> folder_media_items;
    float gallery_scroll_y = 0.0f;
    float gallery_target_scroll_y = 0.0f;
    bool gallery_is_dragging_scrollbar = false;
    float gallery_drag_offset_y = 0.0f;
    auto last_gallery_card_click_time = std::chrono::high_resolution_clock::time_point{};
    int last_gallery_card_click_idx = -1;

    auto play_channel_fn = [&](int ch_idx) {
        if (ch_idx < 0 || ch_idx >= static_cast<int>(playlist_channels.size())) return;
        current_channel_idx = ch_idx;
        const auto& chan = playlist_channels[ch_idx];
        std::cout << "[VMP Engine] Switching to channel [" << ch_idx + 1 << "]: " << chan.name << " (" << chan.url << ")" << std::endl;
        playlist_files = { chan.url };
        current_file_idx = 0;
        opened_from_gallery = false;
        osd_notification = chan.name;
        osd_notification_time = std::chrono::high_resolution_clock::now();
        load_playlist_file_fn(0);
    };

    auto submit_network_url_fn = [&](const std::string& raw_url) -> bool {
        auto trim = [](std::string s) {
            while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
            while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
            return s;
        };
        std::string u = trim(raw_url);
        if (u.empty()) return false;

        std::string lower_u = u;
        for (char& c : lower_u) c = std::tolower(static_cast<unsigned char>(c));

        // 1. YouTube Video Support
        if (is_youtube_url(u)) {
            std::cout << "[VMP YouTube] Resolving YouTube URL: " << u << std::endl;
            osd_notification = "جاري تحميل فيديو يوتيوب... / Resolving YouTube...";
            osd_notification_time = std::chrono::high_resolution_clock::now();

            auto info = resolve_youtube_stream(u);
            if (info.is_valid && !info.qualities.empty()) {
                current_youtube_info = std::move(info);
                is_youtube_active = true;
                show_quality_menu = false;
                playlist_channels.clear();
                show_playlist_panel = false;
                playlist_files = { u };
                current_file_idx = 0;
                opened_from_gallery = false;
                
                const auto& sel_opt = current_youtube_info.qualities[current_youtube_info.selected_quality_idx];
                player.close_file();
                thumb_gen.stop();
                if (player.open_file(sel_opt.video_url, current_youtube_info.audio_url)) {
                    video_filename = current_youtube_info.title.empty() ? "YouTube Video" : current_youtube_info.title;
                    video_size = "Streaming";
                    video_date = "Online";
                    app_state = AppState::PLAYING;
                    player.start();
                    osd_notification = "جودة الفيديو: " + sel_opt.label;
                    osd_notification_time = std::chrono::high_resolution_clock::now();
                    show_network_dialog = false;
                    return true;
                } else {
                    osd_notification = "فشل تشغيل بث يوتيوب / Failed to stream";
                    osd_notification_time = std::chrono::high_resolution_clock::now();
                }
            } else {
                std::cerr << "[VMP Error] Failed to resolve YouTube URL: " << u << std::endl;
                osd_notification = "فشل تحميل فيديو يوتيوب / Resolution failed";
                osd_notification_time = std::chrono::high_resolution_clock::now();
            }
            show_network_dialog = false;
            return false;
        }

        bool is_m3u = (lower_u.find(".m3u") != std::string::npos || lower_u.find(".m3u8") != std::string::npos);

        if (is_m3u) {
            std::cout << "[VMP Engine] Fetching & parsing playlist: " << u << std::endl;
            std::string content = read_url_or_file(u);
            if (!content.empty()) {
                auto parsed = parse_m3u_channels(content);
                if (!parsed.empty()) {
                    std::cout << "[VMP Engine] Successfully loaded playlist with " << parsed.size() << " channels!" << std::endl;
                    playlist_channels = std::move(parsed);
                    current_channel_idx = 0;
                    show_playlist_panel = true;
                    playlist_filter_query.clear();
                    playlist_scroll_y = 0.0f;

                    playlist_files = { playlist_channels[0].url };
                    current_file_idx = 0;
                    opened_from_gallery = false;
                    osd_notification = playlist_channels[0].name;
                    osd_notification_time = std::chrono::high_resolution_clock::now();
                    app_state = AppState::PLAYING;
                    if (!load_playlist_file_fn(0)) {
                        osd_notification = "Select a channel from playlist";
                        osd_notification_time = std::chrono::high_resolution_clock::now();
                    }
                    show_network_dialog = false;
                    return true;
                }
            }
        }

        playlist_channels.clear();
        show_playlist_panel = false;
        playlist_files = { u };
        current_file_idx = 0;
        opened_from_gallery = false;
        if (load_playlist_file_fn(0)) {
            app_state = AppState::PLAYING;
        }
        show_network_dialog = false;
        return true;
    };

    auto switch_youtube_quality_fn = [&](int quality_idx) {
        if (!is_youtube_active || quality_idx < 0 || quality_idx >= static_cast<int>(current_youtube_info.qualities.size())) return;
        double current_time = player.get_current_time();
        current_youtube_info.selected_quality_idx = quality_idx;
        const auto& opt = current_youtube_info.qualities[quality_idx];
        
        std::cout << "[VMP YouTube] Switching to quality: " << opt.label << std::endl;
        osd_notification = "جودة الفيديو: " + opt.label;
        osd_notification_time = std::chrono::high_resolution_clock::now();

        player.stop();
        player.close_file();
        if (player.open_file(opt.video_url, current_youtube_info.audio_url)) {
            player.start();
            player.seek_to_time(current_time);
        }
    };

    auto handle_dialog_clicks_fn = [&](int win_w, int win_h, double mouse_x, double mouse_y) -> bool {
        if (show_network_dialog) {
            int hit = renderer.hit_test_network_dialog(win_w, win_h, mouse_x, mouse_y);
            if (hit == 1) { // Play
                submit_network_url_fn(network_url_input);
            } else if (hit == 2 || hit == -1) { // Cancel or [X] or backdrop
                show_network_dialog = false;
            } else if (hit == 3) { // Input box
                network_input_focused = true;
            } else if (hit == 4) { // Show more options
                show_more_options_checked = !show_more_options_checked;
            } else if (hit >= 10 && hit <= 13) {
                static const std::vector<std::string> ex_urls = {
                    "https://iptv-org.github.io/iptv/index.m3u",
                    "http://commondatastorage.googleapis.com/gtv-videos-bucket/sample/BigBuckBunny.mp4",
                    "rtsp://server.example.org:8080/test.sdp",
                    "http://www.example.com/stream.avi"
                };
                if (hit - 10 < static_cast<int>(ex_urls.size())) {
                    network_url_input = ex_urls[hit - 10];
                    network_input_focused = true;
                }
            } else if (hit == 0) {
                network_input_focused = false;
            }
            return true;
        }
        if (show_about_dialog) {
            int hit = renderer.hit_test_about_dialog(win_w, win_h, mouse_x, mouse_y);
            if (hit == 1 || hit == -1) {
                show_about_dialog = false;
            } else if (hit == 2) {
#ifdef _WIN32
                ShellExecuteW(nullptr, L"open", L"https://github.com/hamzabellouch/vmp", nullptr, nullptr, SW_SHOWNORMAL);
#elif defined(__APPLE__)
                int ret = system("open https://github.com/hamzabellouch/vmp >/dev/null 2>&1 &");
                (void)ret;
#else
                int ret = system("xdg-open https://github.com/hamzabellouch/vmp >/dev/null 2>&1 &");
                (void)ret;
#endif
            }
            return true;
        }
        return false;
    };

    auto scan_folder_fn = [&](const std::string& dir_path) -> bool {
        current_folder_path = dir_path;
        for (auto& item : folder_media_items) {
            if (item.thumb_tex != 0) {
                glDeleteTextures(1, &item.thumb_tex);
                item.thumb_tex = 0;
            }
        }
        folder_media_items.clear();
        playlist_files.clear();
        try {
            std::filesystem::path dir_fs = vmp_path_from_utf8(dir_path);
            std::error_code dir_ec;
            if (!std::filesystem::exists(dir_fs, dir_ec) || dir_ec || !std::filesystem::is_directory(dir_fs, dir_ec) || dir_ec) {
                return false;
            }
            std::error_code iter_ec;
            std::filesystem::directory_iterator it(dir_fs, std::filesystem::directory_options::skip_permission_denied, iter_ec);
            std::filesystem::directory_iterator end;
            for (; !iter_ec && it != end; it.increment(iter_ec)) {
                std::error_code entry_ec;
                if (it->is_regular_file(entry_ec) && !entry_ec) {
                    std::string fpath = vmp_path_to_utf8(it->path());
                    if (is_video_file(fpath)) {
                        FolderMediaItem item;
                        item.filepath = fpath;
                        item.filename = vmp_path_to_utf8(it->path().filename());
                        item.folder_name = vmp_path_to_utf8(it->path().parent_path().filename());
                        if (item.folder_name.empty()) item.folder_name = "Folder";
                        item.size_str = get_file_size_string(item.filepath);
                        item.date_str = get_file_date_string(item.filepath);

                        std::vector<uint8_t> thumb_rgb;
                        int tw = 0, th = 0;
                        extract_media_metadata_and_thumb(item.filepath, item.duration_str, item.duration_sec, thumb_rgb, tw, th);
                        if (!thumb_rgb.empty()) {
                            item.thumb_tex = ShaderRenderer::create_rgb_texture(thumb_rgb.data(), tw, th);
                            item.thumb_w = tw;
                            item.thumb_h = th;
                        }
                        folder_media_items.push_back(item);
                    }
                }
            }
            std::sort(folder_media_items.begin(), folder_media_items.end(), [](const FolderMediaItem& a, const FolderMediaItem& b) {
                return a.filename < b.filename;
            });
            for (const auto& item : folder_media_items) {
                playlist_files.push_back(item.filepath);
            }
            return !folder_media_items.empty();
        } catch (...) {
            return false;
        }
    };

    auto scan_all_system_videos_fn = [&]() -> bool {
        current_folder_path = "ALL_VIDEOS";
        for (auto& item : folder_media_items) {
            if (item.thumb_tex != 0) {
                glDeleteTextures(1, &item.thumb_tex);
                item.thumb_tex = 0;
            }
        }
        folder_media_items.clear();
        playlist_files.clear();

#ifdef _WIN32
        const wchar_t* userprofile = _wgetenv(L"USERPROFILE");
        std::string home_dir = (userprofile && userprofile[0] != L'\0') ? win_wide_to_utf8(userprofile) : "C:\\";

        std::vector<std::string> search_roots = {
            home_dir + "\\Videos",
            home_dir + "\\Downloads",
            home_dir + "\\Desktop",
            home_dir + "\\Documents",
            home_dir
        };
#else
        const char* home_env = std::getenv("HOME");
        std::string home_dir = home_env ? home_env : "/home";

        std::vector<std::string> search_roots = {
            home_dir + "/Videos",
            home_dir + "/Downloads",
            home_dir + "/Desktop",
            home_dir + "/Movies",
            home_dir + "/Documents",
            home_dir
        };

        std::error_code mount_ec;
        if (std::filesystem::exists("/media", mount_ec) && !mount_ec) search_roots.push_back("/media");
        mount_ec.clear();
        if (std::filesystem::exists("/mnt", mount_ec) && !mount_ec) search_roots.push_back("/mnt");
#endif

        std::unordered_set<std::string> visited_canonical_paths;
        std::vector<std::string> found_video_paths;

        auto should_skip_dir = [](const std::filesystem::path& p) -> bool {
            std::string name = vmp_path_to_utf8(p.filename());
            if (name.empty()) return false;
            if (name[0] == '.') return true;
            static const std::unordered_set<std::string> skip_names = {
                "build", "node_modules", "CMakeFiles", "__pycache__", ".git", "venv", ".venv", "env"
            };
            return skip_names.count(name) > 0;
        };

        for (const auto& root_dir : search_roots) {
            try {
                std::filesystem::path root_fs = vmp_path_from_utf8(root_dir);
                std::error_code root_ec;
                if (!std::filesystem::exists(root_fs, root_ec) || root_ec || !std::filesystem::is_directory(root_fs, root_ec) || root_ec) {
                    continue;
                }

                bool is_home_root = (root_dir == home_dir);
                int max_depth = is_home_root ? 2 : 4;

                std::error_code iter_ec;
                std::filesystem::recursive_directory_iterator it(root_fs, std::filesystem::directory_options::skip_permission_denied, iter_ec);
                std::filesystem::recursive_directory_iterator end;
                for (; !iter_ec && it != end; it.increment(iter_ec)) {
                    std::error_code entry_ec;
                    if (it->is_directory(entry_ec) && !entry_ec) {
                        if (it.depth() >= max_depth || should_skip_dir(it->path())) {
                            it.disable_recursion_pending();
                        }
                        continue;
                    }

                    entry_ec.clear();
                    if (it->is_regular_file(entry_ec) && !entry_ec) {
                        std::string fpath = vmp_path_to_utf8(it->path());
                        if (is_video_file(fpath)) {
                            std::error_code canon_ec;
                            auto canon = std::filesystem::canonical(it->path(), canon_ec);
                            std::string canonical_str = canon_ec ? fpath : vmp_path_to_utf8(canon);
                            if (visited_canonical_paths.insert(canonical_str).second) {
                                found_video_paths.push_back(fpath);
                            }
                        }
                    }
                }
            } catch (...) {
            }
        }

        for (const auto& fpath : found_video_paths) {
            FolderMediaItem item;
            item.filepath = fpath;
            std::filesystem::path p = vmp_path_from_utf8(fpath);
            item.filename = vmp_path_to_utf8(p.filename());
            item.folder_name = vmp_path_to_utf8(p.parent_path().filename());
            if (item.folder_name.empty()) item.folder_name = "Home";
            item.size_str = get_file_size_string(item.filepath);
            item.date_str = get_file_date_string(item.filepath);

            std::vector<uint8_t> thumb_rgb;
            int tw = 0, th = 0;
            extract_media_metadata_and_thumb(item.filepath, item.duration_str, item.duration_sec, thumb_rgb, tw, th);
            if (!thumb_rgb.empty()) {
                item.thumb_tex = ShaderRenderer::create_rgb_texture(thumb_rgb.data(), tw, th);
                item.thumb_w = tw;
                item.thumb_h = th;
            }
            folder_media_items.push_back(item);
        }

        std::sort(folder_media_items.begin(), folder_media_items.end(), [](const FolderMediaItem& a, const FolderMediaItem& b) {
            if (a.folder_name != b.folder_name) {
                return a.folder_name < b.folder_name;
            }
            return a.filename < b.filename;
        });

        for (const auto& item : folder_media_items) {
            playlist_files.push_back(item.filepath);
        }

        return !folder_media_items.empty();
    };

    ConfigManager& config = ConfigManager::get_instance();
    bool hdr_toggle = config.get_bool("video", "hdr_tone_mapping", false);
    renderer.set_hdr_tone_mapping(hdr_toggle);
    bool vsync_enabled = config.get_bool("video", "vsync", true);
    glfwSwapInterval(vsync_enabled ? 1 : 0);
    float initial_vol = config.get_float("audio", "volume", 1.0f);
    player.set_volume(initial_vol);
    if (config.get_bool("audio", "muted", false)) {
        player.toggle_mute();
    }
    show_subtitles = config.get_bool("subtitles", "enabled", true);
    double subtitle_delay_sec_init = static_cast<double>(config.get_float("subtitles", "delay_sec", 0.0f));
    auto_resume_enabled = config.get_bool("general", "auto_resume", true);
    if (!hw_accel_cli_override && !std::getenv("VMP_HW_ACCEL") && !std::getenv("VMP_FORCE_CPU")) {
        std::string hw_cfg = config.get_string("video", "hw_accel", "auto");
        for (char& c : hw_cfg) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (hw_cfg == "cpu" || hw_cfg == "none" || hw_cfg == "off" || hw_cfg == "0") {
            player.set_hw_accel_mode(VideoPlayer::HWAccelMode::FORCE_CPU);
        } else if (hw_cfg == "hw" || hw_cfg == "force" || hw_cfg == "d3d11va" || hw_cfg == "dxva2" || hw_cfg == "vaapi" || hw_cfg == "cuda") {
            player.set_hw_accel_mode(VideoPlayer::HWAccelMode::FORCE_HW);
        } else {
            player.set_hw_accel_mode(VideoPlayer::HWAccelMode::AUTO);
        }
    }

    if (!playlist_files.empty()) {
        std::string first_arg = playlist_files[0];
        std::error_code dir_ec;
        if (std::filesystem::is_directory(vmp_path_from_utf8(first_arg), dir_ec)) {
            if (scan_folder_fn(first_arg)) {
                app_state = AppState::FOLDER_GALLERY;
            } else {
                std::cerr << "[VMP Error] No video files found in folder: " << first_arg << std::endl;
                return 1;
            }
        } else {
            if (!submit_network_url_fn(first_arg)) {
                std::cerr << "[VMP Error] Failed to open media: " << first_arg << std::endl;
                return 1;
            }
        }
    } else {
        app_state = AppState::WELCOME;
    }

    mpris.init({
        /* on_play */ [&]() { player.set_paused(false); mpris.update_playback_status("Playing"); },
        /* on_pause */ [&]() { player.set_paused(true); mpris.update_playback_status("Paused"); },
        /* on_play_pause */ [&]() { player.toggle_pause(); mpris.update_playback_status(player.is_paused() ? "Paused" : "Playing"); },
        /* on_stop */ [&]() { player.stop(); mpris.update_playback_status("Stopped"); app_state = AppState::WELCOME; },
        /* on_next */ [&]() {
            if (current_file_idx + 1 < playlist_files.size()) {
                current_file_idx++;
                load_playlist_file_fn(current_file_idx);
            }
        },
        /* on_prev */ [&]() {
            if (current_file_idx > 0) {
                current_file_idx--;
                load_playlist_file_fn(current_file_idx);
            }
        },
        /* on_seek_relative */ [&](double offset) { player.seek_relative(offset); },
        /* on_seek_absolute */ [&](double pos) { player.seek_to_time(pos); },
        /* on_set_volume */ [&](float vol) { player.set_volume(vol); config.set_float("audio", "volume", vol); },
        /* on_raise */ [&]() { glfwFocusWindow(window); },
        /* on_quit */ [&]() { glfwSetWindowShouldClose(window, GLFW_TRUE); }
    });

    auto last_title_update = std::chrono::high_resolution_clock::now();
    auto start_time_global = std::chrono::high_resolution_clock::now();
    auto last_user_activity = std::chrono::high_resolution_clock::now();

    bool space_pressed_prev = false;
    bool h_pressed_prev = false;
    bool c_pressed_prev = false;
    bool f_pressed_prev = false;
    bool p_pressed_prev = false;
    bool w_pressed_prev = false;
    bool v_pressed_prev = false;
    bool ctrl_n_pressed_prev = false;
    bool left_pressed_prev = false;
    bool right_pressed_prev = false;
    bool up_pressed_prev = false;
    bool down_pressed_prev = false;
    auto vol_up_press_start = std::chrono::high_resolution_clock::now();
    auto vol_down_press_start = std::chrono::high_resolution_clock::now();
    auto last_vol_up_time = std::chrono::high_resolution_clock::now();
    auto last_vol_down_time = std::chrono::high_resolution_clock::now();
    bool j_pressed_prev = false;
    bool k_pressed_prev = false;
    bool o_pressed_prev = false;
    bool g_pressed_prev = false;
    bool l_pressed_prev = false;
    bool s_pressed_prev = false;
    bool d_pressed_prev = false;
    bool a_pressed_prev = false;
    bool m_pressed_prev = false;
    bool left_bracket_prev = false;
    bool right_bracket_prev = false;
    bool bs_prev = false;
    bool f12_pressed_prev = false;
    bool z_pressed_prev = false;
    bool x_pressed_prev = false;
    bool k1_prev = false, k2_prev = false, k3_prev = false, k4_prev = false, k5_prev = false, k6_prev = false, k0_prev = false;
    double subtitle_delay_sec = subtitle_delay_sec_init;
    bool n_pressed_prev = false;
    bool b_pressed_prev = false;
    bool esc_pressed_prev = false;
    bool mouse_left_prev = false;
    bool is_scrubbing = false;
    bool eof_handled = false;
    double last_mouse_x = 0, last_mouse_y = 0;
    auto last_video_click_time = std::chrono::high_resolution_clock::time_point{};

    while (!glfwWindowShouldClose(window)) {
        mpris.update();
        glfwGetFramebufferSize(window, &width, &height);
        if (width > 0 && height > 0) {
            glViewport(0, 0, width, height);
        }
        auto now = std::chrono::high_resolution_clock::now();

        // Cursor coordinates
        mx = 0.0;
        my = 0.0;
        glfwGetCursorPos(window, &mx, &my);
        int win_w = 0, win_h = 0;
        glfwGetWindowSize(window, &win_w, &win_h);
        if (win_w > 0 && win_h > 0) {
            mx = mx * (static_cast<double>(width) / win_w);
            my = my * (static_cast<double>(height) / win_h);
        }
        if (mx != last_mouse_x || my != last_mouse_y) {
            last_mouse_x = mx;
            last_mouse_y = my;
            last_user_activity = now;

            // If a top menu is open, hovering over another category switches to it (only if not fullscreen)
            if (active_menu_idx >= 0 && !is_fullscreen) {
                int hovered_menu = renderer.hit_test_vlc_menu_bar(width, height, mx, my);
                if (hovered_menu >= 0 && hovered_menu != active_menu_idx) {
                    active_menu_idx = hovered_menu;
                }
            }
            // If context menu is open, hovering over another category switches to it
            if (context_menu_active) {
                int hovered_cat = renderer.hit_test_vlc_context_menu_category(width, height, mx, my, context_menu_x, context_menu_y);
                if (hovered_cat >= 0) {
                    context_submenu_idx = hovered_cat;
                }
            }
        }

        auto handle_vlc_menu_action_fn = [&](VlcMenuAction action) {
            switch (action) {
                case VlcMenuAction::MEDIA_OPEN_FILE: {
                    std::string file = open_file_dialog_fn();
                    if (!file.empty()) {
                        submit_network_url_fn(file);
                    }
                    break;
                }
                case VlcMenuAction::MEDIA_OPEN_URL: {
                    show_network_dialog = true;
                    network_input_focused = true;
                    active_menu_idx = -1;
                    context_menu_active = false;
                    break;
                }
                case VlcMenuAction::MEDIA_OPEN_FOLDER: {
                    std::string dir = open_folder_dialog_fn();
                    if (!dir.empty()) {
                        if (scan_folder_fn(dir)) {
                            gallery_scroll_y = 0.0f;
                            gallery_target_scroll_y = 0.0f;
                            gallery_is_dragging_scrollbar = false;
                            app_state = AppState::FOLDER_GALLERY;
                        }
                    }
                    break;
                }
                case VlcMenuAction::MEDIA_QUIT: {
                    if (!video_filename.empty() && current_file_idx < playlist_files.size()) {
                        ResumeManager::get_instance().save_position(playlist_files[current_file_idx], player.get_current_time(), player.get_duration());
                    }
                    glfwSetWindowShouldClose(window, true);
                    break;
                }
                case VlcMenuAction::PLAYBACK_TOGGLE_PAUSE: {
                    if (app_state == AppState::PLAYING) {
                        player.toggle_pause();
                    }
                    break;
                }
                case VlcMenuAction::PLAYBACK_FORWARD: {
                    if (app_state == AppState::PLAYING) {
                        player.seek_relative(5.0);
                        osd_notification = "Seek: +5s";
                        osd_notification_time = now;
                    }
                    break;
                }
                case VlcMenuAction::PLAYBACK_REWIND: {
                    if (app_state == AppState::PLAYING) {
                        player.seek_relative(-5.0);
                        osd_notification = "Seek: -5s";
                        osd_notification_time = now;
                    }
                    break;
                }
                case VlcMenuAction::AUDIO_VOL_UP: {
                    float cur_vol = player.get_volume();
                    float new_vol = std::min(1.5f, cur_vol + 0.05f);
                    player.set_volume(new_vol);
                    int vol_pct = static_cast<int>(std::round(new_vol * 100));
                    std::string vol_icon = (vol_pct == 0) ? "🔇" : (vol_pct > 100 ? "⚡" : "🔊");
                    osd_notification = "Volume: " + std::to_string(vol_pct) + "% " + vol_icon;
                    osd_notification_time = now;
                    break;
                }
                case VlcMenuAction::AUDIO_VOL_DOWN: {
                    float cur_vol = player.get_volume();
                    float new_vol = std::max(0.0f, cur_vol - 0.05f);
                    player.set_volume(new_vol);
                    int vol_pct = static_cast<int>(std::round(new_vol * 100));
                    std::string vol_icon = (vol_pct == 0) ? "🔇" : (vol_pct > 100 ? "⚡" : "🔊");
                    osd_notification = "Volume: " + std::to_string(vol_pct) + "% " + vol_icon;
                    osd_notification_time = now;
                    break;
                }
                case VlcMenuAction::AUDIO_MUTE: {
                    player.toggle_mute();
                    if (player.is_muted()) {
                        osd_notification = "Mute: ON 🔇";
                    } else {
                        int vol_pct = static_cast<int>(std::round(player.get_volume() * 100));
                        std::string vol_icon = (vol_pct == 0) ? "🔇" : (vol_pct > 100 ? "⚡" : "🔊");
                        osd_notification = "Volume: " + std::to_string(vol_pct) + "% " + vol_icon;
                    }
                    osd_notification_time = now;
                    break;
                }
                case VlcMenuAction::VIDEO_FULLSCREEN: {
                    toggle_fullscreen_fn(window);
                    break;
                }
                case VlcMenuAction::VIDEO_ASPECT_RATIO: {
                    auto cur_ratio = renderer.get_aspect_ratio_mode();
                    using AR = ShaderRenderer::AspectRatioMode;
                    AR next_ratio = AR::AUTO;
                    if (cur_ratio == AR::AUTO) next_ratio = AR::RATIO_16_9;
                    else if (cur_ratio == AR::RATIO_16_9) next_ratio = AR::RATIO_4_3;
                    else if (cur_ratio == AR::RATIO_4_3) next_ratio = AR::RATIO_21_9;
                    else if (cur_ratio == AR::RATIO_21_9) next_ratio = AR::RATIO_1_1;
                    else if (cur_ratio == AR::RATIO_1_1) next_ratio = AR::RATIO_FILL;
                    else next_ratio = AR::AUTO;
                    renderer.set_aspect_ratio_mode(next_ratio);
                    osd_notification = "Aspect: " + renderer.get_aspect_ratio_name();
                    osd_notification_time = now;
                    break;
                }
                case VlcMenuAction::SUBTITLE_TOGGLE: {
                    show_subtitles = !show_subtitles;
                    osd_notification = show_subtitles ? "Subtitles: ON" : "Subtitles: OFF";
                    osd_notification_time = now;
                    break;
                }
                case VlcMenuAction::SUBTITLE_DELAY_MINUS: {
                    subtitle_delay_sec -= 0.1;
                    int ms = static_cast<int>(std::round(subtitle_delay_sec * 1000.0));
                    osd_notification = std::string("Sub Delay: ") + (ms >= 0 ? "+" : "") + std::to_string(ms) + " ms";
                    osd_notification_time = now;
                    break;
                }
                case VlcMenuAction::SUBTITLE_DELAY_PLUS: {
                    subtitle_delay_sec += 0.1;
                    int ms = static_cast<int>(std::round(subtitle_delay_sec * 1000.0));
                    osd_notification = std::string("Sub Delay: ") + (ms >= 0 ? "+" : "") + std::to_string(ms) + " ms";
                    osd_notification_time = now;
                    break;
                }
                case VlcMenuAction::TOOLS_STATS: {
                    show_stats = !show_stats;
                    osd_notification = show_stats ? "Telemetry: ON" : "Telemetry: OFF";
                    osd_notification_time = now;
                    break;
                }
                case VlcMenuAction::VIEW_GALLERY: {
                    if (!folder_media_items.empty()) {
                        app_state = AppState::FOLDER_GALLERY;
                    } else if (scan_all_system_videos_fn()) {
                        app_state = AppState::FOLDER_GALLERY;
                    } else {
                        app_state = AppState::WELCOME;
                    }
                    break;
                }
                case VlcMenuAction::HELP_CHECK_UPDATES: {
                    active_menu_idx = -1;
                    context_menu_active = false;
                    context_submenu_idx = -1;
#ifdef _WIN32
                    Updater::CheckForUpdates(glfwGetWin32Window(window));
#else
                    Updater::CheckForUpdates();
#endif
                    break;
                }
                case VlcMenuAction::HELP_ABOUT: {
                    show_about_dialog = true;
                    active_menu_idx = -1;
                    context_menu_active = false;
                    context_submenu_idx = -1;
                    break;
                }
                default:
                    break;
            }
        };

        auto check_vlc_menu_click_fn = [&]() -> bool {
            if (context_menu_active) {
                if (context_submenu_idx >= 0) {
                    float card_w = ShaderRenderer::kContextCardWidth;
                    float card_h = 8.0f * ShaderRenderer::kMenuItemHeight + 8.0f;
                    float root_x = std::max(4.0f, std::min(context_menu_x, static_cast<float>(width) - card_w - 10.0f));
                    float root_y = std::max(4.0f, std::min(context_menu_y, static_cast<float>(height) - card_h - 10.0f));
                    float sub_x = root_x + card_w + 2.0f;
                    if (sub_x + ShaderRenderer::kDropdownWidth > static_cast<float>(width)) sub_x = root_x - (ShaderRenderer::kDropdownWidth + 2.0f);
                    float sub_y = root_y + 4.0f + static_cast<float>(context_submenu_idx) * ShaderRenderer::kMenuItemHeight;

                    VlcMenuAction action = renderer.hit_test_vlc_dropdown(width, height, mx, my, context_submenu_idx, sub_x, sub_y);
                    if (action != VlcMenuAction::NONE) {
                        handle_vlc_menu_action_fn(action);
                        context_menu_active = false;
                        context_submenu_idx = -1;
                        return true;
                    }
                }

                int cat = renderer.hit_test_vlc_context_menu_category(width, height, mx, my, context_menu_x, context_menu_y);
                if (cat >= 0) {
                    context_submenu_idx = cat;
                    return true;
                }

                context_menu_active = false;
                context_submenu_idx = -1;
                return false;
            }

            if (is_fullscreen) return false;
            int clicked_top = renderer.hit_test_vlc_menu_bar(width, height, mx, my);
            if (clicked_top >= 0) {
                if (active_menu_idx == clicked_top) {
                    active_menu_idx = -1;
                } else {
                    active_menu_idx = clicked_top;
                }
                return true;
            }
            if (active_menu_idx >= 0) {
                VlcMenuAction action = renderer.hit_test_vlc_dropdown(width, height, mx, my, active_menu_idx);
                if (action != VlcMenuAction::NONE) {
                    handle_vlc_menu_action_fn(action);
                    active_menu_idx = -1;
                    return true;
                }
                if (renderer.is_mouse_inside_dropdown(width, height, mx, my, active_menu_idx)) {
                    return true;
                }
                active_menu_idx = -1;
                return false;
            }
            return false;
        };

        // Handle in-dialog input when Open Network Stream modal is active
        if (show_network_dialog) {
            last_user_activity = now;
            // 1. Text codepoint input
            if (network_input_focused) {
                std::lock_guard<std::mutex> lock(g_char_input_mutex);
                if (!g_char_input_buffer.empty()) {
                    network_url_input += g_char_input_buffer;
                    g_char_input_buffer.clear();
                }
            }

            // 2. Backspace
            bool bs_down = (glfwGetKey(window, GLFW_KEY_BACKSPACE) == GLFW_PRESS);
            if (bs_down && !backspace_key_prev) {
                if (network_input_focused && !network_url_input.empty()) {
                    network_url_input.pop_back();
                }
                backspace_press_time = now;
                backspace_key_prev = true;
            } else if (bs_down && backspace_key_prev) {
                double dt = std::chrono::duration<double>(now - backspace_press_time).count();
                if (dt > 0.40) {
                    if (network_input_focused && !network_url_input.empty()) {
                        network_url_input.pop_back();
                    }
                    backspace_press_time = now - std::chrono::milliseconds(360);
                }
            } else if (!bs_down) {
                backspace_key_prev = false;
            }

            // 3. Paste (Ctrl+V)
            bool ctrl_down = (glfwGetKey(window, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS);
            bool v_down = (glfwGetKey(window, GLFW_KEY_V) == GLFW_PRESS);
            if (ctrl_down && v_down && !v_key_prev) {
                if (network_input_focused) {
                    const char* clip = glfwGetClipboardString(window);
                    if (clip) {
                        for (const char* p = clip; *p; ++p) {
                            if (*p >= 32 && *p <= 126) {
                                network_url_input += *p;
                            }
                        }
                    }
                }
                v_key_prev = true;
            } else if (!v_down || !ctrl_down) {
                v_key_prev = false;
            }

            // 4. Enter / KP_Enter -> Play Stream!
            bool enter_down = (glfwGetKey(window, GLFW_KEY_ENTER) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_KP_ENTER) == GLFW_PRESS);
            if (enter_down && !enter_key_prev) {
                submit_network_url_fn(network_url_input);
                enter_key_prev = true;
            } else if (!enter_down) {
                enter_key_prev = false;
            }

            // 5. Escape -> Close Dialog
            if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS) {
                show_network_dialog = false;
            }
        } else if (show_playlist_panel && playlist_search_focused) {
            last_user_activity = now;
            // 1. Text codepoint input for playlist search filter
            {
                std::lock_guard<std::mutex> lock(g_char_input_mutex);
                if (!g_char_input_buffer.empty()) {
                    playlist_filter_query += g_char_input_buffer;
                    playlist_scroll_y = 0.0f;
                    g_char_input_buffer.clear();
                }
            }

            // 2. Backspace
            bool bs_down = (glfwGetKey(window, GLFW_KEY_BACKSPACE) == GLFW_PRESS);
            if (bs_down && !backspace_key_prev) {
                if (!playlist_filter_query.empty()) {
                    playlist_filter_query.pop_back();
                    playlist_scroll_y = 0.0f;
                }
                backspace_press_time = now;
                backspace_key_prev = true;
            } else if (bs_down && backspace_key_prev) {
                double dt = std::chrono::duration<double>(now - backspace_press_time).count();
                if (dt > 0.40) {
                    if (!playlist_filter_query.empty()) {
                        playlist_filter_query.pop_back();
                        playlist_scroll_y = 0.0f;
                    }
                    backspace_press_time = now - std::chrono::milliseconds(360);
                }
            } else if (!bs_down) {
                backspace_key_prev = false;
            }

            // 3. Escape or Enter -> unfocus search
            if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_ENTER) == GLFW_PRESS) {
                playlist_search_focused = false;
            }
        } else {
            std::lock_guard<std::mutex> lock(g_char_input_mutex);
            g_char_input_buffer.clear();
        }

        bool is_typing_active = show_network_dialog || (show_playlist_panel && playlist_search_focused);

        // Global Fullscreen Toggle Key Handler (F, F11, Alt+Enter)
        bool f_key_pressed = !show_about_dialog && !is_typing_active && (glfwGetKey(window, GLFW_KEY_F) == GLFW_PRESS || 
                              glfwGetKey(window, GLFW_KEY_F11) == GLFW_PRESS ||
                              ((glfwGetKey(window, GLFW_KEY_LEFT_ALT) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_RIGHT_ALT) == GLFW_PRESS) && glfwGetKey(window, GLFW_KEY_ENTER) == GLFW_PRESS));
        if (f_key_pressed && !f_pressed_prev) {
            toggle_fullscreen_fn(window);
            last_user_activity = now;
            f_pressed_prev = true;
        } else if (!f_key_pressed) {
            f_pressed_prev = false;
        }

        // Drag & Drop Files Processing
        std::vector<std::string> dropped_to_process;
        {
            std::lock_guard<std::mutex> lock(g_dropped_mutex);
            if (!g_dropped_files.empty()) {
                dropped_to_process = g_dropped_files;
                g_dropped_files.clear();
            }
        }
        for (const auto& d_path : dropped_to_process) {
            std::error_code drop_ec;
            if (std::filesystem::is_directory(vmp_path_from_utf8(d_path), drop_ec)) {
                if (scan_folder_fn(d_path)) {
                    gallery_scroll_y = 0.0f;
                    gallery_target_scroll_y = 0.0f;
                    gallery_is_dragging_scrollbar = false;
                    app_state = AppState::FOLDER_GALLERY;
                }
            } else {
                std::string ext = "";
                size_t dot = d_path.find_last_of('.');
                if (dot != std::string::npos) {
                    ext = d_path.substr(dot);
                    for (char& c : ext) c = std::tolower(c);
                }
                if (ext == ".srt" || ext == ".ass" || ext == ".ssa") {
                    SubtitleTrack track;
                    track.title = vmp_path_to_utf8(vmp_path_from_utf8(d_path).filename());
                    track.filepath = d_path;
                    track.entries = SubtitleParser::parse_file(d_path);
                    available_sub_tracks.insert(available_sub_tracks.begin(), track);
                    current_sub_track_idx = 0;
                    subtitle_entries = track.entries;
                    show_subtitles = true;
                    osd_notification = "Subtitles Loaded: " + track.title;
                    osd_notification_time = now;
                    last_user_activity = now;
                    std::cout << "\n[VMP Subtitles] Dropped subtitle file loaded: " << track.title 
                              << " (" << track.entries.size() << " entries)" << std::endl;
                } else if (is_image_file(d_path)) {
                    osd_notification = "Images not supported (Video only)";
                    osd_notification_time = now;
                    last_user_activity = now;
                    std::cout << "\n[VMP Engine] Dropped file is an image: " << d_path 
                              << " (rejected: VMP is dedicated to video only)." << std::endl;
                } else {
                    submit_network_url_fn(d_path);
                    last_user_activity = now;
                }
            }
        }

        // Open Folder dialog shortcut (Ctrl+O or O)
        bool o_pressed_now = !show_network_dialog && (glfwGetKey(window, GLFW_KEY_O) == GLFW_PRESS);
        if (o_pressed_now && !o_pressed_prev) {
            std::string dir = open_folder_dialog_fn();
            if (!dir.empty()) {
                if (scan_folder_fn(dir)) {
                    gallery_scroll_y = 0.0f;
                    gallery_target_scroll_y = 0.0f;
                    gallery_is_dragging_scrollbar = false;
                    app_state = AppState::FOLDER_GALLERY;
                } else {
                    osd_notification = "No media files in folder";
                    osd_notification_time = now;
                }
            }
            last_user_activity = now;
            o_pressed_prev = true;
        } else if (!o_pressed_now) {
            o_pressed_prev = false;
        }

        // Open Network Stream dialog shortcut (Ctrl+N)
        bool ctrl_held_stream = (glfwGetKey(window, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS);
        bool n_pressed_stream = (glfwGetKey(window, GLFW_KEY_N) == GLFW_PRESS);
        if (ctrl_held_stream && n_pressed_stream && !ctrl_n_pressed_prev) {
            show_network_dialog = true;
            network_input_focused = true;
            active_menu_idx = -1;
            context_menu_active = false;
            ctrl_n_pressed_prev = true;
        } else if (!n_pressed_stream || !ctrl_held_stream) {
            ctrl_n_pressed_prev = false;
        }

        // Toggle Folder Gallery shortcut (G key)
        bool g_pressed_now = !show_network_dialog && (glfwGetKey(window, GLFW_KEY_G) == GLFW_PRESS);
        if (g_pressed_now && !g_pressed_prev) {
            if (!folder_media_items.empty()) {
                if (app_state == AppState::PLAYING) {
                    player.set_paused(true);
                    app_state = AppState::FOLDER_GALLERY;
                } else if (app_state == AppState::FOLDER_GALLERY) {
                    app_state = AppState::PLAYING;
                    player.set_paused(false);
                }
            } else if (scan_all_system_videos_fn()) {
                if (app_state == AppState::PLAYING) {
                    player.set_paused(true);
                }
                app_state = AppState::FOLDER_GALLERY;
            }
            g_pressed_prev = true;
        } else if (!g_pressed_now) {
            g_pressed_prev = false;
        }

        // Mouse scroll in Gallery mode
        if (app_state == AppState::FOLDER_GALLERY) {
            auto geom = ShaderRenderer::get_gallery_geometry(width, height, folder_media_items.size(), gallery_scroll_y, is_fullscreen);
            if (std::abs(g_scroll_y) > 0.01) {
                gallery_target_scroll_y -= static_cast<float>(g_scroll_y) * 110.0f;
                gallery_target_scroll_y = std::clamp(gallery_target_scroll_y, 0.0f, geom.max_scroll_y);
                g_scroll_y = 0.0;
            }
            if (!gallery_is_dragging_scrollbar) {
                gallery_scroll_y += (gallery_target_scroll_y - gallery_scroll_y) * 0.28f;
                if (std::abs(gallery_target_scroll_y - gallery_scroll_y) < 0.5f) {
                    gallery_scroll_y = gallery_target_scroll_y;
                }
            }
        }

        // Handle Welcome Screen
        if (app_state == AppState::WELCOME) {
            if (width <= 0 || height <= 0 || glfwGetWindowAttrib(window, GLFW_ICONIFIED)) {
                welcome_anim_initialized = false;
                glfwWaitEvents();
                continue;
            }
            float welcome_dt = 0.016f;
            if (welcome_anim_initialized) {
                welcome_dt = static_cast<float>(std::chrono::duration<double>(now - last_welcome_frame_time).count());
                welcome_dt = std::clamp(welcome_dt, 0.001f, 0.05f);
            }
            last_welcome_frame_time = now;
            welcome_anim_initialized = true;

            auto execute_welcome_action_fn = [&](int action) {
                if (action == 1) {
                    // Open File button
                    std::string file = open_file_dialog_fn();
                    last_welcome_frame_time = std::chrono::high_resolution_clock::now();
                    mouse_left_prev = (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS);
                    if (!file.empty()) {
                        submit_network_url_fn(file);
                    }
                } else if (action == 2) {
                    // Select Folder
                    std::string dir = open_folder_dialog_fn();
                    last_welcome_frame_time = std::chrono::high_resolution_clock::now();
                    mouse_left_prev = (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS);
                    if (!dir.empty()) {
                        if (scan_folder_fn(dir)) {
                            gallery_scroll_y = 0.0f;
                            gallery_target_scroll_y = 0.0f;
                            gallery_is_dragging_scrollbar = false;
                            app_state = AppState::FOLDER_GALLERY;
                        }
                    }
                } else if (action == 3) {
                    // Show Videos
                    if (!folder_media_items.empty() && current_folder_path == "ALL_VIDEOS") {
                        gallery_scroll_y = 0.0f;
                        gallery_target_scroll_y = 0.0f;
                        gallery_is_dragging_scrollbar = false;
                        app_state = AppState::FOLDER_GALLERY;
                    } else if (scan_all_system_videos_fn()) {
                        gallery_scroll_y = 0.0f;
                        gallery_target_scroll_y = 0.0f;
                        gallery_is_dragging_scrollbar = false;
                        app_state = AppState::FOLDER_GALLERY;
                    }
                }
            };

            if (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS) {
                if (!mouse_left_prev) {
                    if (handle_dialog_clicks_fn(width, height, mx, my)) {
                        welcome_pending_action = 0;
                        // Handled by modal dialog
                    } else if (check_vlc_menu_click_fn()) {
                        welcome_pending_action = 0;
                        // Handled by VLC menu bar
                    } else {
                        int hit = ShaderRenderer::hit_test_welcome_screen(width, height, mx, my, is_fullscreen);
                        if (hit >= 1 && hit <= 3) {
                            int clicked_idx = hit - 1;
                            welcome_selected_idx = clicked_idx;
                            if (std::abs(welcome_pill_pos - static_cast<float>(clicked_idx)) > 0.03f) {
                                welcome_pending_action = hit;
                                welcome_pending_start_time = now;
                            } else {
                                welcome_pending_action = 0;
                                execute_welcome_action_fn(hit);
                            }
                        } else {
                            welcome_pending_action = 0;
                            auto wgeom = ShaderRenderer::get_welcome_geometry(width, height, is_fullscreen);
                            float dx = static_cast<float>(mx) - wgeom.center_x;
                            float dy = static_cast<float>(my) - wgeom.center_y;
                            float icon_r = 28.0f * wgeom.scale;
                            if (dx * dx + dy * dy <= icon_r * icon_r) {
                                // Center play icon is strictly non-interactive (ignore single & double click)
                                last_video_click_time = std::chrono::high_resolution_clock::time_point{};
                            } else {
                                // Double-click on background area toggles fullscreen
                                double click_delta_ms = std::chrono::duration<double, std::milli>(now - last_video_click_time).count();
                                if (click_delta_ms > 40.0 && click_delta_ms < 350.0) {
                                    toggle_fullscreen_fn(window);
                                    last_video_click_time = std::chrono::high_resolution_clock::time_point{};
                                } else {
                                    last_video_click_time = now;
                                }
                            }
                        }
                    }
                    mouse_left_prev = true;
                }
            } else if (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_RELEASE) {
                mouse_left_prev = false;
            }

            if (!show_about_dialog && !show_network_dialog && glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS) {
                if (!mouse_right_prev) {
                    welcome_pending_action = 0;
                    active_menu_idx = -1;
                    context_menu_active = true;
                    context_menu_x = static_cast<float>(mx);
                    context_menu_y = static_cast<float>(my);
                    context_submenu_idx = -1;
                    mouse_right_prev = true;
                }
            } else if (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_RELEASE) {
                mouse_right_prev = false;
            }

            if (show_about_dialog || show_network_dialog || app_state != AppState::WELCOME) {
                welcome_pending_action = 0;
            }

            bool welcome_overlay_open = show_about_dialog || show_network_dialog || context_menu_active || active_menu_idx >= 0;
            int dock_hover_hit = welcome_overlay_open ? 0 : ShaderRenderer::hit_test_welcome_screen(width, height, mx, my, is_fullscreen);
            int target_dock_idx = welcome_selected_idx;
            float target_hover_boost = 0.0f;
            if (welcome_pending_action > 0) {
                target_dock_idx = welcome_pending_action - 1;
                target_hover_boost = 1.0f;
            } else if (dock_hover_hit >= 1 && dock_hover_hit <= 3) {
                target_dock_idx = dock_hover_hit - 1;
                target_hover_boost = 1.0f;
            }

            float pill_step = 1.0f - std::exp(-16.0f * welcome_dt);
            float target_pill_pos = static_cast<float>(target_dock_idx);
            welcome_pill_pos += (target_pill_pos - welcome_pill_pos) * pill_step;
            if (std::abs(target_pill_pos - welcome_pill_pos) < 0.002f) {
                welcome_pill_pos = target_pill_pos;
            }
            float hover_step = 1.0f - std::exp(-14.0f * welcome_dt);
            welcome_hover_boost += (target_hover_boost - welcome_hover_boost) * hover_step;
            if (std::abs(target_hover_boost - welcome_hover_boost) < 0.002f) {
                welcome_hover_boost = target_hover_boost;
            }

            renderer.render_welcome_screen(width, height, mx, my, is_fullscreen, "", welcome_pill_pos, welcome_hover_boost);
            if (!is_fullscreen) {
                renderer.render_vlc_menu_bar(width, height, mx, my, active_menu_idx, 1.0f);
                if (active_menu_idx >= 0) {
                    renderer.render_vlc_dropdown(width, height, mx, my, active_menu_idx);
                }
            }
            if (context_menu_active) {
                renderer.render_vlc_context_menu(width, height, mx, my, context_menu_x, context_menu_y, context_submenu_idx);
            }
            if (show_about_dialog) {
                renderer.render_about_dialog(width, height, mx, my);
            }
            if (show_network_dialog) {
                double now_sec = std::chrono::duration<double>(now.time_since_epoch()).count();
                renderer.render_network_dialog(width, height, mx, my, network_url_input, network_input_focused, show_more_options_checked, now_sec);
            }
            glfwSwapBuffers(window);

            if (welcome_pending_action > 0 && app_state == AppState::WELCOME) {
                double pending_elapsed_ms = std::chrono::duration<double, std::milli>(now - welcome_pending_start_time).count();
                if (pending_elapsed_ms >= 220.0) {
                    int action_to_run = welcome_pending_action;
                    welcome_pending_action = 0;
                    execute_welcome_action_fn(action_to_run);
                }
            }

            bool welcome_animating = (welcome_pending_action > 0) ||
                                     (std::abs(target_pill_pos - welcome_pill_pos) > 0.002f) ||
                                     (std::abs(target_hover_boost - welcome_hover_boost) > 0.002f);
            if (welcome_animating) {
                glfwPollEvents();
            } else {
                glfwWaitEventsTimeout(show_network_dialog ? 0.05 : 0.25);
            }

            bool esc_now = (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS);
            if (esc_now && !esc_pressed_prev) {
                if (show_network_dialog) {
                    show_network_dialog = false;
                } else if (show_about_dialog) {
                    show_about_dialog = false;
                } else if (context_menu_active) {
                    context_menu_active = false;
                    context_submenu_idx = -1;
                } else if (active_menu_idx >= 0) {
                    active_menu_idx = -1;
                } else if (welcome_pending_action > 0) {
                    welcome_pending_action = 0;
                } else if (is_fullscreen) {
                    toggle_fullscreen_fn(window);
                } else {
                    glfwSetWindowShouldClose(window, true);
                }
                esc_pressed_prev = true;
            } else if (!esc_now) {
                esc_pressed_prev = false;
            }
            continue;
        }

        // Handle Folder Media Gallery
        if (app_state == AppState::FOLDER_GALLERY) {
            if (width <= 0 || height <= 0 || glfwGetWindowAttrib(window, GLFW_ICONIFIED)) {
                glfwWaitEvents();
                continue;
            }
            auto geom = ShaderRenderer::get_gallery_geometry(width, height, folder_media_items.size(), gallery_scroll_y, is_fullscreen);

            if (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS) {
                if (!mouse_left_prev) {
                    if (handle_dialog_clicks_fn(width, height, mx, my)) {
                        // Handled by modal dialog
                    } else if (check_vlc_menu_click_fn()) {
                        // Handled by VLC menu bar
                    } else if (mx >= (width - 170.0f - 24.0f) && mx <= (width - 24.0f) &&
                               my >= (geom.header_y + 12.0f) && my <= (geom.header_y + 44.0f)) {
                        // Prioritize "SELECT FOLDER" button on top right (immediate single-click response)
                        active_menu_idx = -1;
                        context_menu_active = false;
                        std::string dir = open_folder_dialog_fn();
                        if (!dir.empty()) {
                            if (scan_folder_fn(dir)) {
                                gallery_scroll_y = 0.0f;
                                gallery_target_scroll_y = 0.0f;
                                gallery_is_dragging_scrollbar = false;
                            }
                        }
                    } else if (geom.max_scroll_y > 0.0f && mx >= geom.sbar_x - 8.0f && mx <= width &&
                               my >= geom.sbar_track_y && my <= geom.sbar_track_y + geom.sbar_track_h) {
                        // Click on Right-Side Scrollbar
                        gallery_is_dragging_scrollbar = true;
                        if (my >= geom.thumb_y_bar && my <= geom.thumb_y_bar + geom.thumb_h_bar) {
                            gallery_drag_offset_y = static_cast<float>(my) - geom.thumb_y_bar;
                        } else {
                            // Click on track: jump thumb center to click position
                            float new_thumb_y = static_cast<float>(my) - geom.thumb_h_bar * 0.5f;
                            float pct = (geom.sbar_track_h > geom.thumb_h_bar) ?
                                        (new_thumb_y - geom.sbar_track_y) / (geom.sbar_track_h - geom.thumb_h_bar) : 0.0f;
                            gallery_target_scroll_y = std::clamp(pct * geom.max_scroll_y, 0.0f, geom.max_scroll_y);
                            gallery_scroll_y = gallery_target_scroll_y;
                            gallery_drag_offset_y = geom.thumb_h_bar * 0.5f;
                        }
                    } else {
                        // Responsive grid hit-testing: play video immediately on single click!
                        for (size_t i = 0; i < folder_media_items.size(); i++) {
                            int r = static_cast<int>(i) / geom.num_cols;
                            int c = static_cast<int>(i) % geom.num_cols;
                            float card_x = geom.pad_x + static_cast<float>(c) * (geom.card_w + geom.gap_x);
                            float card_y = geom.grid_top + static_cast<float>(r) * (geom.card_h + geom.gap_y) - gallery_scroll_y;

                            // Only test visible cards below header
                            if (card_y + geom.card_h < geom.grid_top || card_y > height) continue;

                            if (mx >= card_x && mx <= card_x + geom.card_w &&
                                my >= std::max(geom.grid_top, card_y) && my <= std::min(static_cast<float>(height), card_y + geom.card_h)) {
                                
                                // SINGLE CLICK: Instantly play video from inside VMP gallery
                                current_file_idx = i;
                                opened_from_gallery = true;
                                active_menu_idx = -1;
                                context_menu_active = false;
                                if (load_playlist_file_fn(current_file_idx)) {
                                    app_state = AppState::PLAYING;
                                }
                                break;
                            }
                        }
                    }
                    mouse_left_prev = true;
                } else if (gallery_is_dragging_scrollbar) {
                    // Continuous dragging while mouse button is held
                    float new_thumb_y = static_cast<float>(my) - gallery_drag_offset_y;
                    float pct = (geom.sbar_track_h > geom.thumb_h_bar) ?
                                (new_thumb_y - geom.sbar_track_y) / (geom.sbar_track_h - geom.thumb_h_bar) : 0.0f;
                    gallery_target_scroll_y = std::clamp(pct * geom.max_scroll_y, 0.0f, geom.max_scroll_y);
                    gallery_scroll_y = gallery_target_scroll_y;
                }
            } else if (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_RELEASE) {
                gallery_is_dragging_scrollbar = false;
                mouse_left_prev = false;
            }

            if (!show_about_dialog && !show_network_dialog && glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS) {
                if (!mouse_right_prev) {
                    active_menu_idx = -1;
                    context_menu_active = true;
                    context_menu_x = static_cast<float>(mx);
                    context_menu_y = static_cast<float>(my);
                    context_submenu_idx = -1;
                    mouse_right_prev = true;
                }
            } else if (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_RELEASE) {
                mouse_right_prev = false;
            }

            renderer.render_folder_gallery(width, height, mx, my, current_folder_path, folder_media_items, gallery_scroll_y, is_fullscreen, gallery_is_dragging_scrollbar);
            if (!is_fullscreen) {
                renderer.render_vlc_menu_bar(width, height, mx, my, active_menu_idx, 1.0f);
                if (active_menu_idx >= 0) {
                    renderer.render_vlc_dropdown(width, height, mx, my, active_menu_idx);
                }
            }
            if (context_menu_active) {
                renderer.render_vlc_context_menu(width, height, mx, my, context_menu_x, context_menu_y, context_submenu_idx);
            }
            if (show_about_dialog) {
                renderer.render_about_dialog(width, height, mx, my);
            }
            if (show_network_dialog) {
                double now_sec = std::chrono::duration<double>(now.time_since_epoch()).count();
                renderer.render_network_dialog(width, height, mx, my, network_url_input, network_input_focused, show_more_options_checked, now_sec);
            }
            glfwSwapBuffers(window);
            bool gallery_animating = gallery_is_dragging_scrollbar ||
                                     (std::abs(gallery_target_scroll_y - gallery_scroll_y) >= 0.5f) ||
                                     (std::abs(g_scroll_y) > 0.01);
            if (gallery_animating) {
                glfwPollEvents();
            } else {
                glfwWaitEventsTimeout(show_network_dialog ? 0.05 : 0.25);
            }

            if (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS) {
                if (show_network_dialog) {
                    show_network_dialog = false;
                } else if (show_about_dialog) {
                    show_about_dialog = false;
                } else if (context_menu_active) {
                    context_menu_active = false;
                    context_submenu_idx = -1;
                } else if (active_menu_idx >= 0) {
                    active_menu_idx = -1;
                } else if (is_fullscreen) {
                    toggle_fullscreen_fn(window);
                } else {
                    app_state = AppState::WELCOME;
                }
            }
            continue;
        }

        // Calculate OSD UI Fade Alpha (Stays visible for 2.5s, then smooth 0.5s fade out)
        double inactive_sec = std::chrono::duration<double>(now - last_user_activity).count();
        float ui_alpha = 1.0f;
        if (inactive_sec > 2.5) {
            ui_alpha = std::max(0.0f, 1.0f - static_cast<float>((inactive_sec - 2.5) / 0.5));
        }

        // Show/hide mouse cursor based on UI activity/visibility
        if (ui_alpha < 0.05f) {
            glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_HIDDEN);
        } else {
            glfwSetInputMode(window, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
        }

        // Mouse Drag Scrubbing & Click Controls
        float center_y = height - 40.0f;
        float icon_size = 26.0f;

        float replay_x = 24.0f;
        float play_x = 62.0f;
        float forward_x = 100.0f;
        float icon_y = center_y - (icon_size / 2.0f);

        bool has_hours = (player.get_duration() >= 3600.0);
        std::string full_time_str = format_time(player.get_current_time(), has_hours) + " / " + format_time(player.get_duration(), has_hours);
        float time_x = forward_x + icon_size + 14.0f;
        float time_text_w = renderer.get_text_width(full_time_str, 14.0f);

        float bar_x = time_x + time_text_w + 15.0f;
        float fs_x = width - 42.0f;
        float fs_y = center_y - (icon_size / 2.0f);

        float back_btn_w = 30.0f;
        float back_btn_h = 30.0f;
        float back_btn_x = 20.0f;
        float back_btn_y = is_fullscreen ? 16.0f : (ShaderRenderer::kMenuBarHeight + 4.0f);

        float stats_x = width - icon_size - 20.0f;
        float stats_y = back_btn_y + (back_btn_h - icon_size) / 2.0f;

        float q_btn_w_offset = is_youtube_active ? 56.0f : 0.0f;
        float pl_btn_w = (!playlist_channels.empty()) ? 38.0f : 0.0f;
        float bar_w = (fs_x - 15.0f - q_btn_w_offset - pl_btn_w) - bar_x;
        float bar_y = center_y;

        if (!show_about_dialog && !show_network_dialog && glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS) {
            last_user_activity = now;
            if (!mouse_right_prev) {
                active_menu_idx = -1;
                context_menu_active = true;
                context_menu_x = static_cast<float>(mx);
                context_menu_y = static_cast<float>(my);
                context_submenu_idx = -1;
                mouse_right_prev = true;
            }
        } else if (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_RELEASE) {
            mouse_right_prev = false;
        }

        if (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS) {
            last_user_activity = now;
            if (!mouse_left_prev) {
                double since_start_ms = std::chrono::duration<double, std::milli>(now - last_playback_start_time).count();
                if (since_start_ms < 400.0) {
                    // Ignore clicks within 400ms of entering playback (protects against the 2nd click of a double-click)
                    last_video_click_time = std::chrono::high_resolution_clock::time_point{};
                    mouse_left_prev = true;
                }
                else if (handle_dialog_clicks_fn(width, height, mx, my)) {
                    // Handled by modal dialog
                }
                // Check click on Playlist Panel (if open)
                else if (show_playlist_panel && !playlist_channels.empty() &&
                         renderer.hit_test_playlist_panel(width, height, mx, my, playlist_channels, playlist_scroll_y, is_fullscreen, playlist_filter_query) >= 0) {
                    int hit = renderer.hit_test_playlist_panel(width, height, mx, my, playlist_channels, playlist_scroll_y, is_fullscreen, playlist_filter_query);
                    if (hit == 1) { // [X] Close button
                        show_playlist_panel = false;
                        playlist_search_focused = false;
                    } else if (hit == 2) { // Search input box
                        playlist_search_focused = true;
                    } else if (hit >= 100) { // Channel clicked!
                        int ch_idx = hit - 100;
                        if (ch_idx >= 0 && ch_idx < static_cast<int>(playlist_channels.size())) {
                            play_channel_fn(ch_idx);
                        }
                    } else if (hit == 0) {
                        playlist_search_focused = false;
                    }
                }
                // Check click on Quality Menu (if open)
                else if (is_youtube_active && show_quality_menu &&
                         ShaderRenderer::is_mouse_inside_quality_menu(width, height, mx, my, current_youtube_info.qualities.size())) {
                    int hit_opt = ShaderRenderer::hit_test_quality_menu(width, height, mx, my, current_youtube_info.qualities.size());
                    if (hit_opt >= 0 && hit_opt < static_cast<int>(current_youtube_info.qualities.size())) {
                        if (hit_opt != current_youtube_info.selected_quality_idx) {
                            switch_youtube_quality_fn(hit_opt);
                        }
                        show_quality_menu = false;
                    }
                }
                // Check click on Quality button icon (next to Fullscreen)
                else if (is_youtube_active && ShaderRenderer::hit_test_quality_button(width, height, mx, my)) {
                    show_quality_menu = !show_quality_menu;
                    if (show_quality_menu) {
                        show_playlist_panel = false;
                    }
                }
                // Check click on Playlist button icon (next to Fullscreen)
                else if (!playlist_channels.empty() && ShaderRenderer::hit_test_playlist_button(width, height, mx, my, is_youtube_active)) {
                    show_playlist_panel = !show_playlist_panel;
                    if (show_playlist_panel) {
                        show_quality_menu = false;
                    }
                    if (!show_playlist_panel) {
                        playlist_search_focused = false;
                    }
                }
                // Check click on BACK button (top-left, returns to Welcome screen or Gallery)
                else if (mx >= back_btn_x - 4.0f && mx <= back_btn_x + back_btn_w + 4.0f &&
                         my >= back_btn_y - 4.0f && my <= back_btn_y + back_btn_h + 4.0f) {
                    active_menu_idx = -1;
                    context_menu_active = false;
                    show_quality_menu = false;
                    show_playlist_panel = false;
                    is_youtube_active = false;
                    if (!video_filename.empty() && current_file_idx < playlist_files.size()) {
                        ResumeManager::get_instance().save_position(playlist_files[current_file_idx], player.get_current_time(), player.get_duration());
                    }
                    player.stop();
                    player.close_file();
                    renderer.clear_video_frame();
                    thumb_gen.stop();
                    video_filename.clear();
                    glfwSetWindowTitle(window, "VMP");
                    if (opened_from_gallery && !folder_media_items.empty()) {
                        app_state = AppState::FOLDER_GALLERY;
                    } else {
                        app_state = AppState::WELCOME;
                    }
                }
                // Check click on Stats button icon (at top-right, in both windowed and fullscreen modes)
                else if (mx >= stats_x - 10.0f && mx <= stats_x + icon_size + 10.0f &&
                         my >= stats_y - 10.0f && my <= stats_y + icon_size + 10.0f) {
                    show_stats = !show_stats;
                    std::cout << "[VMP Engine] Toggle Stats Display: " << (show_stats ? "ON" : "OFF") << std::endl;
                }
                // Check VLC menu bar or context menu
                else if (check_vlc_menu_click_fn()) {
                    // Handled by VLC menu bar or context menu
                }
                // Check click on Fullscreen button icon (at bottom-right)
                else if (mx >= fs_x - 12.0f && mx <= fs_x + icon_size + 12.0f && my >= fs_y - 12.0f && my <= fs_y + icon_size + 12.0f) {
                    toggle_fullscreen_fn(window);
                }
                // Check click on Replay 5s button icon
                else if (mx >= replay_x - 10.0f && mx <= replay_x + icon_size + 10.0f && my >= icon_y - 12.0f && my <= icon_y + icon_size + 12.0f) {
                    player.seek_relative(-5.0);
                    osd_notification = "Seek: -5s";
                    osd_notification_time = now;
                }
                // Check click on Play/Pause button icon
                else if (mx >= play_x - 10.0f && mx <= play_x + icon_size + 10.0f && my >= icon_y - 12.0f && my <= icon_y + icon_size + 12.0f) {
                    player.toggle_pause();
                }
                // Check click on Forward 5s button icon
                else if (mx >= forward_x - 10.0f && mx <= forward_x + icon_size + 10.0f && my >= icon_y - 12.0f && my <= icon_y + icon_size + 12.0f) {
                    player.seek_relative(5.0);
                    osd_notification = "Seek: +5s";
                    osd_notification_time = now;
                }
                // Check if click started on progress bar timeline area
                else if (mx >= bar_x - 10.0f && mx <= bar_x + bar_w + 10.0f && my >= bar_y - 20.0f && my <= bar_y + 20.0f) {
                    is_scrubbing = true;
                }
                // Click in the middle of the screen (main video area) -> Double Click for Fullscreen, Single Click for Play/Pause
                else if (my >= 60.0f && my < height - 70.0f) {
                    if (show_quality_menu) {
                        show_quality_menu = false;
                    } else {
                        double click_delta_ms = std::chrono::duration<double, std::milli>(now - last_video_click_time).count();
                        if (click_delta_ms > 40.0 && click_delta_ms < 350.0) {
                            toggle_fullscreen_fn(window);
                            last_video_click_time = std::chrono::high_resolution_clock::time_point{};
                        } else {
                            player.toggle_pause();
                            last_video_click_time = now;
                        }
                    }
                }
                mouse_left_prev = true;
            }

            if (is_scrubbing) {
                double ratio = std::max(0.0, std::min(1.0, (mx - bar_x) / bar_w));
                player.seek_to_ratio(ratio);
            }
        } else if (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_RELEASE) {
            mouse_left_prev = false;
            is_scrubbing = false;
        }

        bool is_hover = (mx >= bar_x - 10.0f && mx <= bar_x + bar_w + 10.0f && my >= bar_y - 20.0f && my <= bar_y + 20.0f);
        if ((is_hover || is_scrubbing) && player.get_duration() > 0.0) {
            double hover_ratio = std::max(0.0, std::min(1.0, (mx - bar_x) / bar_w));
            double hover_sec = hover_ratio * player.get_duration();
            std::vector<uint8_t> thumb_rgb;
            int tw = 0, th = 0;
            if (thumb_gen.get_thumbnail_at_time(hover_sec, thumb_rgb, tw, th)) {
                renderer.upload_thumbnail_frame(thumb_rgb.data(), tw, th);
            }
        }

        // Mouse Scroll Wheel Volume Control (0% - 150%) or Playlist Scrolling
        if (std::abs(g_scroll_y) > 0.01) {
            if (show_playlist_panel && !playlist_channels.empty() &&
                renderer.hit_test_playlist_panel(width, height, mx, my, playlist_channels, playlist_scroll_y, is_fullscreen, playlist_filter_query) >= 0) {
                playlist_scroll_y -= static_cast<float>(g_scroll_y * 42.0);
                if (playlist_scroll_y < 0.0f) playlist_scroll_y = 0.0f;
                g_scroll_y = 0.0;
            } else {
                float cur_vol = player.get_volume();
                float new_vol = std::max(0.0f, std::min(1.5f, cur_vol + static_cast<float>(g_scroll_y * 0.05)));
                player.set_volume(new_vol);
                g_scroll_y = 0.0;
                int vol_pct = static_cast<int>(std::round(new_vol * 100));
                std::string vol_icon = (vol_pct == 0) ? "🔇" : (vol_pct > 100 ? "⚡" : "🔊");
                osd_notification = "Volume: " + std::to_string(vol_pct) + "% " + vol_icon;
                osd_notification_time = now;
                last_user_activity = now;
            }
        }

        // Periodic auto-save of current playback position every 3 seconds
        if (std::chrono::duration<double>(now - last_resume_save).count() >= 3.0) {
            if (!video_filename.empty() && !playlist_files.empty() && current_file_idx < playlist_files.size() &&
                (player.get_duration() > 0.0 || player.get_current_time() > 0.0)) {
                ResumeManager::get_instance().save_position(playlist_files[current_file_idx], player.get_current_time(), player.get_duration());
            }
            last_resume_save = now;
        }

        // Keyboard Controls
        if (!show_about_dialog && !show_network_dialog) {
            if (glfwGetKey(window, GLFW_KEY_SPACE) == GLFW_PRESS && !space_pressed_prev) {
                player.toggle_pause();
                osd_notification = player.is_paused() ? "Pause" : "Play";
                osd_notification_time = now;
                last_user_activity = now;
                space_pressed_prev = true;
            } else if (glfwGetKey(window, GLFW_KEY_SPACE) == GLFW_RELEASE) {
                space_pressed_prev = false;
            }

        if (glfwGetKey(window, GLFW_KEY_LEFT) == GLFW_PRESS && !left_pressed_prev) {
            player.seek_relative(-5.0);
            osd_notification = "Seek: -5s";
            osd_notification_time = now;
            last_user_activity = now;
            left_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_LEFT) == GLFW_RELEASE) {
            left_pressed_prev = false;
        }

        if (glfwGetKey(window, GLFW_KEY_RIGHT) == GLFW_PRESS && !right_pressed_prev) {
            player.seek_relative(5.0);
            osd_notification = "Seek: +5s";
            osd_notification_time = now;
            last_user_activity = now;
            right_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_RIGHT) == GLFW_RELEASE) {
            right_pressed_prev = false;
        }

        if (glfwGetKey(window, GLFW_KEY_J) == GLFW_PRESS && !j_pressed_prev) {
            player.seek_relative(-10.0);
            osd_notification = "Seek: -10s";
            osd_notification_time = now;
            last_user_activity = now;
            j_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_J) == GLFW_RELEASE) {
            j_pressed_prev = false;
        }

        if (glfwGetKey(window, GLFW_KEY_K) == GLFW_PRESS && !k_pressed_prev) {
            player.toggle_pause();
            osd_notification = player.is_paused() ? "Pause" : "Play";
            osd_notification_time = now;
            last_user_activity = now;
            k_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_K) == GLFW_RELEASE) {
            k_pressed_prev = false;
        }
        
        // Volume Controls (Up / Down Arrow Keys)
        if (glfwGetKey(window, GLFW_KEY_UP) == GLFW_PRESS) {
            bool trigger = false;
            if (!up_pressed_prev) {
                trigger = true;
                vol_up_press_start = now;
                last_vol_up_time = now;
            } else {
                double held_time = std::chrono::duration<double>(now - vol_up_press_start).count();
                double step_time = std::chrono::duration<double>(now - last_vol_up_time).count();
                if (held_time >= 0.25 && step_time >= 0.08) {
                    trigger = true;
                    last_vol_up_time = now;
                }
            }
            if (trigger) {
                float cur_vol = player.get_volume();
                float new_vol = std::min(1.5f, cur_vol + 0.05f);
                player.set_volume(new_vol);
                int vol_pct = static_cast<int>(std::round(new_vol * 100));
                std::string vol_icon = (vol_pct == 0) ? "🔇" : (vol_pct > 100 ? "⚡" : "🔊");
                osd_notification = "Volume: " + std::to_string(vol_pct) + "% " + vol_icon;
                osd_notification_time = now;
                last_user_activity = now;
            }
            up_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_UP) == GLFW_RELEASE) {
            up_pressed_prev = false;
        }

        if (glfwGetKey(window, GLFW_KEY_DOWN) == GLFW_PRESS) {
            bool trigger = false;
            if (!down_pressed_prev) {
                trigger = true;
                vol_down_press_start = now;
                last_vol_down_time = now;
            } else {
                double held_time = std::chrono::duration<double>(now - vol_down_press_start).count();
                double step_time = std::chrono::duration<double>(now - last_vol_down_time).count();
                if (held_time >= 0.25 && step_time >= 0.08) {
                    trigger = true;
                    last_vol_down_time = now;
                }
            }
            if (trigger) {
                float cur_vol = player.get_volume();
                float new_vol = std::max(0.0f, cur_vol - 0.05f);
                player.set_volume(new_vol);
                int vol_pct = static_cast<int>(std::round(new_vol * 100));
                std::string vol_icon = (vol_pct == 0) ? "🔇" : (vol_pct > 100 ? "⚡" : "🔊");
                osd_notification = "Volume: " + std::to_string(vol_pct) + "% " + vol_icon;
                osd_notification_time = now;
                last_user_activity = now;
            }
            down_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_DOWN) == GLFW_RELEASE) {
            down_pressed_prev = false;
        }

        bool shift_held = (glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS);

        if (glfwGetKey(window, GLFW_KEY_H) == GLFW_PRESS && !h_pressed_prev) {
            if (shift_held) {
                // Shift+H: Cycle Hardware Acceleration Mode (AUTO -> FORCE_CPU -> FORCE_HW -> AUTO)
                auto cur_hw = player.get_hw_accel_mode();
                if (cur_hw == VideoPlayer::HWAccelMode::AUTO) {
                    player.set_hw_accel_mode(VideoPlayer::HWAccelMode::FORCE_CPU);
                    osd_notification = "Decoder: CPU Multi-Threaded Engine (AVX2)";
                } else if (cur_hw == VideoPlayer::HWAccelMode::FORCE_CPU) {
                    player.set_hw_accel_mode(VideoPlayer::HWAccelMode::FORCE_HW);
#ifdef _WIN32
                    osd_notification = "Decoder: Hardware Acceleration (D3D11VA/DXVA2/CUDA)";
#elif defined(__APPLE__)
                    osd_notification = "Decoder: Hardware Acceleration (VideoToolbox)";
#else
                    osd_notification = "Decoder: Hardware Acceleration (VAAPI/CUDA)";
#endif
                } else {
                    player.set_hw_accel_mode(VideoPlayer::HWAccelMode::AUTO);
                    osd_notification = "Decoder: AUTO (Smart Routing)";
                }
                osd_notification_time = now;
                std::cout << "\n[VMP Engine] " << osd_notification << std::endl;
                if (current_file_idx < playlist_files.size()) {
                    load_playlist_file_fn(current_file_idx);
                }
            } else {
                hdr_toggle = !hdr_toggle;
                renderer.set_hdr_tone_mapping(hdr_toggle);
                osd_notification = hdr_toggle ? "HDR: ON" : "HDR: OFF";
                osd_notification_time = now;
                std::cout << "\n[VMP Engine] HDR Tone Mapping: " << (hdr_toggle ? "ENABLED" : "DISABLED") << std::endl;
            }
            last_user_activity = now;
            h_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_H) == GLFW_RELEASE) {
            h_pressed_prev = false;
        }

        // GPU Contrast-Adaptive Sharpening (CAS) Clarity toggle (C key)
        if (glfwGetKey(window, GLFW_KEY_C) == GLFW_PRESS && !c_pressed_prev) {
            bool sharp_toggle = !renderer.is_sharpness_filter_enabled();
            renderer.set_sharpness_filter(sharp_toggle);
            osd_notification = sharp_toggle ? "CAS Clarity: ON" : "CAS Clarity: OFF";
            osd_notification_time = now;
            std::cout << "\n[VMP Engine] CAS GPU Clarity Filter: " << (sharp_toggle ? "ENABLED (Ultra Sharp)" : "DISABLED") << std::endl;
            last_user_activity = now;
            c_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_C) == GLFW_RELEASE) {
            c_pressed_prev = false;
        }

        if (glfwGetKey(window, GLFW_KEY_P) == GLFW_PRESS && !p_pressed_prev) {
            ShaderRenderer::RenderMode next_mode;
            std::string mode_name;
            switch (renderer.get_render_mode()) {
                case ShaderRenderer::RenderMode::FIT:
                    next_mode = ShaderRenderer::RenderMode::PIXEL_PERFECT;
                    mode_name = "Pixel-Perfect";
                    break;
                case ShaderRenderer::RenderMode::PIXEL_PERFECT:
                    next_mode = ShaderRenderer::RenderMode::STRETCH;
                    mode_name = "Stretch";
                    break;
                case ShaderRenderer::RenderMode::STRETCH:
                default:
                    next_mode = ShaderRenderer::RenderMode::FIT;
                    mode_name = "Fit";
                    break;
            }
            renderer.set_render_mode(next_mode);
            osd_notification = "Mode: " + mode_name;
            osd_notification_time = now;
            std::cout << "\n[VMP Engine] Presentation Mode changed to: " << mode_name << std::endl;
            last_user_activity = now;
            p_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_P) == GLFW_RELEASE) {
            p_pressed_prev = false;
        }

        // Aspect Ratio Override cycle (W key or Shift+A)
        bool w_pressed_now = (glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS || (glfwGetKey(window, GLFW_KEY_A) == GLFW_PRESS && shift_held));
        if (w_pressed_now && !w_pressed_prev) {
            ShaderRenderer::AspectRatioMode cur_aspect = renderer.get_aspect_ratio_mode();
            ShaderRenderer::AspectRatioMode next_aspect;
            switch (cur_aspect) {
                case ShaderRenderer::AspectRatioMode::AUTO:
                    next_aspect = ShaderRenderer::AspectRatioMode::RATIO_16_9;
                    break;
                case ShaderRenderer::AspectRatioMode::RATIO_16_9:
                    next_aspect = ShaderRenderer::AspectRatioMode::RATIO_4_3;
                    break;
                case ShaderRenderer::AspectRatioMode::RATIO_4_3:
                    next_aspect = ShaderRenderer::AspectRatioMode::RATIO_21_9;
                    break;
                case ShaderRenderer::AspectRatioMode::RATIO_21_9:
                    next_aspect = ShaderRenderer::AspectRatioMode::RATIO_1_1;
                    break;
                case ShaderRenderer::AspectRatioMode::RATIO_1_1:
                    next_aspect = ShaderRenderer::AspectRatioMode::RATIO_FILL;
                    break;
                case ShaderRenderer::AspectRatioMode::RATIO_FILL:
                default:
                    next_aspect = ShaderRenderer::AspectRatioMode::AUTO;
                    break;
            }
            renderer.set_aspect_ratio_mode(next_aspect);
            osd_notification = "Aspect: " + renderer.get_aspect_ratio_name();
            osd_notification_time = now;
            std::cout << "\n[VMP Engine] Aspect Ratio Override: " << renderer.get_aspect_ratio_name() << std::endl;
            last_user_activity = now;
            w_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_W) == GLFW_RELEASE && (!shift_held || glfwGetKey(window, GLFW_KEY_A) == GLFW_RELEASE)) {
            w_pressed_prev = false;
        }

        // VSync / Benchmark Mode toggle (V key)
        if (glfwGetKey(window, GLFW_KEY_V) == GLFW_PRESS && !v_pressed_prev) {
            vsync_enabled = !vsync_enabled;
            glfwSwapInterval(vsync_enabled ? 1 : 0);
            osd_notification = vsync_enabled ? "VSync: ON" : "VSync: OFF (Benchmark)";
            osd_notification_time = now;
            std::cout << "\n[VMP Engine] VSync Mode: " << (vsync_enabled ? "ENABLED (Smooth)" : "DISABLED (Benchmark)") << std::endl;
            last_user_activity = now;
            v_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_V) == GLFW_RELEASE) {
            v_pressed_prev = false;
        }

        // Loop toggle or Playlist drawer toggle (L key)
        if (!is_typing_active && glfwGetKey(window, GLFW_KEY_L) == GLFW_PRESS && !l_pressed_prev) {
            if (!playlist_channels.empty()) {
                show_playlist_panel = !show_playlist_panel;
                if (!show_playlist_panel) playlist_search_focused = false;
                osd_notification = show_playlist_panel ? "Playlist: Opened" : "Playlist: Closed";
                osd_notification_time = now;
            } else {
                loop_mode = !loop_mode;
                osd_notification = loop_mode ? "Loop: ON" : "Loop: OFF";
                osd_notification_time = now;
                std::cout << "\n[VMP Engine] Video Loop Mode: " << (loop_mode ? "ENABLED" : "DISABLED") << std::endl;
            }
            last_user_activity = now;
            l_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_L) == GLFW_RELEASE) {
            l_pressed_prev = false;
        }

        // Subtitles toggle (S key) & Cycle (Shift+S or D key)
        if (glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS && !s_pressed_prev) {
            if (shift_held) {
                if (!available_sub_tracks.empty()) {
                    current_sub_track_idx = (current_sub_track_idx + 1) % available_sub_tracks.size();
                    subtitle_entries = available_sub_tracks[current_sub_track_idx].entries;
                    osd_notification = "Sub: " + available_sub_tracks[current_sub_track_idx].title;
                    osd_notification_time = now;
                    std::cout << "\n[VMP Subtitles] Switched to track: " << available_sub_tracks[current_sub_track_idx].title << std::endl;
                }
            } else {
                show_subtitles = !show_subtitles;
                osd_notification = show_subtitles ? "Subtitles: ON" : "Subtitles: OFF";
                osd_notification_time = now;
                std::cout << "\n[VMP Engine] Subtitles Display: " << (show_subtitles ? "ON" : "OFF") << std::endl;
            }
            last_user_activity = now;
            s_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_S) == GLFW_RELEASE) {
            s_pressed_prev = false;
        }

        // Subtitle track cycle dedicated key (D key)
        if (glfwGetKey(window, GLFW_KEY_D) == GLFW_PRESS && !d_pressed_prev) {
            if (!available_sub_tracks.empty()) {
                current_sub_track_idx = (current_sub_track_idx + 1) % available_sub_tracks.size();
                subtitle_entries = available_sub_tracks[current_sub_track_idx].entries;
                osd_notification = "Sub: " + available_sub_tracks[current_sub_track_idx].title;
                osd_notification_time = now;
                std::cout << "\n[VMP Subtitles] Switched to track: " << available_sub_tracks[current_sub_track_idx].title << std::endl;
            } else {
                osd_notification = "Sub: No tracks";
                osd_notification_time = now;
            }
            last_user_activity = now;
            d_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_D) == GLFW_RELEASE) {
            d_pressed_prev = false;
        }

        // Audio track cycle (A key alone, without Shift)
        if (glfwGetKey(window, GLFW_KEY_A) == GLFW_PRESS && !a_pressed_prev && !shift_held) {
            std::vector<std::string> tracks = player.get_audio_track_list();
            if (!tracks.empty()) {
                int cur_track = player.get_current_audio_track();
                int next_track = (cur_track + 1) % tracks.size();
                if (player.select_audio_track(next_track)) {
                    std::string short_desc = tracks[next_track];
                    size_t brace_pos = short_desc.find(")");
                    if (brace_pos != std::string::npos) {
                        short_desc = short_desc.substr(0, brace_pos + 1);
                    }
                    osd_notification = "Audio: " + short_desc;
                    osd_notification_time = now;
                    std::cout << "\n[VMP Engine] " << osd_notification << std::endl;
                }
            } else {
                osd_notification = "Audio: No tracks";
                osd_notification_time = now;
            }
            last_user_activity = now;
            a_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_A) == GLFW_RELEASE) {
            a_pressed_prev = false;
        }

        // Next file or channel in playlist (N key)
        if (!is_typing_active && glfwGetKey(window, GLFW_KEY_N) == GLFW_PRESS && !n_pressed_prev) {
            if (!playlist_channels.empty()) {
                if (current_channel_idx + 1 < static_cast<int>(playlist_channels.size())) {
                    play_channel_fn(current_channel_idx + 1);
                } else {
                    osd_notification = "End of playlist";
                    osd_notification_time = now;
                }
            } else if (current_file_idx + 1 < playlist_files.size()) {
                current_file_idx++;
                std::cout << "\n[VMP Engine] Playlist: Next file requested." << std::endl;
                load_playlist_file_fn(current_file_idx);
            } else {
                osd_notification = "End of playlist";
                osd_notification_time = now;
            }
            last_user_activity = now;
            n_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_N) == GLFW_RELEASE) {
            n_pressed_prev = false;
        }

        // Previous file or channel in playlist (B key)
        if (!is_typing_active && glfwGetKey(window, GLFW_KEY_B) == GLFW_PRESS && !b_pressed_prev) {
            if (!playlist_channels.empty()) {
                if (current_channel_idx > 0) {
                    play_channel_fn(current_channel_idx - 1);
                } else {
                    osd_notification = "Start of playlist";
                    osd_notification_time = now;
                }
            } else if (current_file_idx > 0) {
                current_file_idx--;
                std::cout << "\n[VMP Engine] Playlist: Previous file requested." << std::endl;
                load_playlist_file_fn(current_file_idx);
            } else {
                osd_notification = "Start of playlist";
                osd_notification_time = now;
            }
            last_user_activity = now;
            b_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_B) == GLFW_RELEASE) {
            b_pressed_prev = false;
        }

        // Mute / Unmute (M key)
        if (glfwGetKey(window, GLFW_KEY_M) == GLFW_PRESS && !m_pressed_prev) {
            player.toggle_mute();
            if (player.is_muted()) {
                osd_notification = "Mute: ON 🔇";
            } else {
                int vol_pct = static_cast<int>(std::round(player.get_volume() * 100));
                osd_notification = "Volume: " + std::to_string(vol_pct) + "% 🔊";
            }
            osd_notification_time = now;
            last_user_activity = now;
            m_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_M) == GLFW_RELEASE) {
            m_pressed_prev = false;
        }

        // Playback Speed Controls ([ / ] / Backslash / Backspace)
        static const float speed_presets[] = { 0.5f, 0.75f, 1.0f, 1.25f, 1.5f, 2.0f };
        if (glfwGetKey(window, GLFW_KEY_LEFT_BRACKET) == GLFW_PRESS && !left_bracket_prev) {
            float cur_spd = player.get_playback_speed();
            float new_spd = 0.5f;
            for (int i = 5; i >= 0; i--) {
                if (speed_presets[i] < cur_spd - 0.05f) {
                    new_spd = speed_presets[i];
                    break;
                }
            }
            player.set_playback_speed(new_spd);
            char spd_buf[32];
            snprintf(spd_buf, sizeof(spd_buf), "Speed: %.2fx", new_spd);
            osd_notification = std::string(spd_buf);
            osd_notification_time = now;
            last_user_activity = now;
            left_bracket_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_LEFT_BRACKET) == GLFW_RELEASE) {
            left_bracket_prev = false;
        }

        if (glfwGetKey(window, GLFW_KEY_RIGHT_BRACKET) == GLFW_PRESS && !right_bracket_prev) {
            float cur_spd = player.get_playback_speed();
            float new_spd = 2.0f;
            for (int i = 0; i < 6; i++) {
                if (speed_presets[i] > cur_spd + 0.05f) {
                    new_spd = speed_presets[i];
                    break;
                }
            }
            player.set_playback_speed(new_spd);
            char spd_buf[32];
            snprintf(spd_buf, sizeof(spd_buf), "Speed: %.2fx", new_spd);
            osd_notification = std::string(spd_buf);
            osd_notification_time = now;
            last_user_activity = now;
            right_bracket_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_RIGHT_BRACKET) == GLFW_RELEASE) {
            right_bracket_prev = false;
        }

        if ((glfwGetKey(window, GLFW_KEY_BACKSLASH) == GLFW_PRESS || glfwGetKey(window, GLFW_KEY_BACKSPACE) == GLFW_PRESS) && !bs_prev) {
            player.set_playback_speed(1.0f);
            osd_notification = "Speed: 1.00x (Normal)";
            osd_notification_time = now;
            last_user_activity = now;
            bs_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_BACKSLASH) == GLFW_RELEASE && glfwGetKey(window, GLFW_KEY_BACKSPACE) == GLFW_RELEASE) {
            bs_prev = false;
        }

        // Screenshot capture (F12 key)
        if (glfwGetKey(window, GLFW_KEY_F12) == GLFW_PRESS && !f12_pressed_prev) {
            auto t_now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
            std::tm* tm_now = std::localtime(&t_now);
            char name_buf[128];
            std::strftime(name_buf, sizeof(name_buf), "vmp_screenshot_%Y%m%d_%H%M%S.bmp", tm_now);
            
#ifdef _WIN32
            const wchar_t* userprofile = _wgetenv(L"USERPROFILE");
            std::string shot_dir = ".";
            if (userprofile && userprofile[0] != L'\0') {
                std::filesystem::path pics = std::filesystem::path(userprofile) / L"Pictures";
                std::error_code pic_ec;
                if (std::filesystem::exists(pics, pic_ec)) {
                    shot_dir = vmp_path_to_utf8(pics);
                }
            }
            std::string shot_path = shot_dir + "\\" + name_buf;
#else
            const char* home = std::getenv("HOME");
            std::string shot_dir = (home && std::filesystem::exists(std::string(home) + "/Pictures")) ? std::string(home) + "/Pictures" : ".";
            std::string shot_path = shot_dir + "/" + name_buf;
#endif

            if (ShaderRenderer::save_framebuffer_screenshot(width, height, shot_path)) {
                osd_notification = "Screenshot Saved! 📸";
                std::cout << "\n[VMP Engine] Screenshot saved to: " << shot_path << std::endl;
            } else {
                osd_notification = "Screenshot Failed!";
            }
            osd_notification_time = now;
            last_user_activity = now;
            f12_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_F12) == GLFW_RELEASE) {
            f12_pressed_prev = false;
        }

        // Subtitle Delay Offset (Z / X keys)
        if (glfwGetKey(window, GLFW_KEY_Z) == GLFW_PRESS && !z_pressed_prev) {
            subtitle_delay_sec -= 0.1;
            int ms = static_cast<int>(std::round(subtitle_delay_sec * 1000.0));
            osd_notification = "Sub Delay: " + std::string(ms > 0 ? "+" : "") + std::to_string(ms) + " ms";
            osd_notification_time = now;
            last_user_activity = now;
            z_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_Z) == GLFW_RELEASE) {
            z_pressed_prev = false;
        }

        if (glfwGetKey(window, GLFW_KEY_X) == GLFW_PRESS && !x_pressed_prev) {
            subtitle_delay_sec += 0.1;
            int ms = static_cast<int>(std::round(subtitle_delay_sec * 1000.0));
            osd_notification = "Sub Delay: " + std::string(ms > 0 ? "+" : "") + std::to_string(ms) + " ms";
            osd_notification_time = now;
            last_user_activity = now;
            x_pressed_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_X) == GLFW_RELEASE) {
            x_pressed_prev = false;
        }

        // GPU Color Grading Controls (1-2: Brightness, 3-4: Contrast, 5-6: Saturation, 0: Reset)
        if (glfwGetKey(window, GLFW_KEY_1) == GLFW_PRESS && !k1_prev) {
            renderer.set_brightness(renderer.get_brightness() - 0.05f);
            int val = static_cast<int>(std::round(renderer.get_brightness() * 100));
            osd_notification = "Brightness: " + std::string(val > 0 ? "+" : "") + std::to_string(val) + "%";
            osd_notification_time = now; last_user_activity = now; k1_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_1) == GLFW_RELEASE) k1_prev = false;

        if (glfwGetKey(window, GLFW_KEY_2) == GLFW_PRESS && !k2_prev) {
            renderer.set_brightness(renderer.get_brightness() + 0.05f);
            int val = static_cast<int>(std::round(renderer.get_brightness() * 100));
            osd_notification = "Brightness: " + std::string(val > 0 ? "+" : "") + std::to_string(val) + "%";
            osd_notification_time = now; last_user_activity = now; k2_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_2) == GLFW_RELEASE) k2_prev = false;

        if (glfwGetKey(window, GLFW_KEY_3) == GLFW_PRESS && !k3_prev) {
            renderer.set_contrast(renderer.get_contrast() - 0.1f);
            int val = static_cast<int>(std::round(renderer.get_contrast() * 100));
            osd_notification = "Contrast: " + std::to_string(val) + "%";
            osd_notification_time = now; last_user_activity = now; k3_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_3) == GLFW_RELEASE) k3_prev = false;

        if (glfwGetKey(window, GLFW_KEY_4) == GLFW_PRESS && !k4_prev) {
            renderer.set_contrast(renderer.get_contrast() + 0.1f);
            int val = static_cast<int>(std::round(renderer.get_contrast() * 100));
            osd_notification = "Contrast: " + std::to_string(val) + "%";
            osd_notification_time = now; last_user_activity = now; k4_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_4) == GLFW_RELEASE) k4_prev = false;

        if (glfwGetKey(window, GLFW_KEY_5) == GLFW_PRESS && !k5_prev) {
            renderer.set_saturation(renderer.get_saturation() - 0.1f);
            int val = static_cast<int>(std::round(renderer.get_saturation() * 100));
            osd_notification = "Saturation: " + std::to_string(val) + "%";
            osd_notification_time = now; last_user_activity = now; k5_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_5) == GLFW_RELEASE) k5_prev = false;

        if (glfwGetKey(window, GLFW_KEY_6) == GLFW_PRESS && !k6_prev) {
            renderer.set_saturation(renderer.get_saturation() + 0.1f);
            int val = static_cast<int>(std::round(renderer.get_saturation() * 100));
            osd_notification = "Saturation: " + std::to_string(val) + "%";
            osd_notification_time = now; last_user_activity = now; k6_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_6) == GLFW_RELEASE) k6_prev = false;

        if (glfwGetKey(window, GLFW_KEY_0) == GLFW_PRESS && !k0_prev) {
            renderer.reset_color_grading();
            osd_notification = "Color Grading: Reset";
            osd_notification_time = now; last_user_activity = now; k0_prev = true;
        } else if (glfwGetKey(window, GLFW_KEY_0) == GLFW_RELEASE) k0_prev = false;
        }

        renderer.set_transform(1.0f, 0.0f, 0.0f);

        // Check for video end (next file transition or loop)
        if (player.get_duration() > 0.0 && player.get_current_time() >= player.get_duration() - 0.25) {
            if (!eof_handled) {
                if (loop_mode) {
                    std::cout << "\n[VMP Engine] Looping: Seeking back to start." << std::endl;
                    player.seek_to_time(0.0);
                } else if (current_file_idx + 1 < playlist_files.size()) {
                    current_file_idx++;
                    std::cout << "\n[VMP Engine] Playlist: Auto-transition to next file." << std::endl;
                    if (!load_playlist_file_fn(current_file_idx)) {
                        std::cerr << "[VMP Error] Failed to auto-load next playlist file." << std::endl;
                    }
                } else {
                    // Explicitly pause and rewind to start
                    player.set_paused(true);
                    player.seek_to_time(0.0);
                    osd_notification = "Playlist: Ended";
                    osd_notification_time = now;
                }
                eof_handled = true;
            }
        } else {
            eof_handled = false;
        }

        // Skip GPU rendering while minimized (keeps audio playback running smoothly)
        if (width <= 0 || height <= 0 || glfwGetWindowAttrib(window, GLFW_ICONIFIED)) {
            glfwWaitEventsTimeout(0.016);
            continue;
        }

        auto t_loop_start = std::chrono::high_resolution_clock::now();
        player.render_current_frame(renderer, width, height, !is_fullscreen);
        auto t_render_done = std::chrono::high_resolution_clock::now();

        // Fetch active subtitle (with user delay offset)
        std::string active_sub = "";
        if (show_subtitles && !subtitle_entries.empty()) {
            active_sub = SubtitleParser::get_active_subtitle(subtitle_entries, player.get_current_time(), subtitle_delay_sec);
        }

        // Fetch active OSD notification
        std::string active_note = "";
        if (std::chrono::duration<double>(now - osd_notification_time).count() < 2.0) {
            active_note = osd_notification;
        }

        // Render OSD Control Bar Overlay
        VMPStats stats = player.get_stats();
        std::string video_res = std::to_string(stats.width) + "x" + std::to_string(stats.height);
        std::string current_q_label = "Auto";
        if (is_youtube_active && !current_youtube_info.qualities.empty() &&
            current_youtube_info.selected_quality_idx >= 0 &&
            current_youtube_info.selected_quality_idx < static_cast<int>(current_youtube_info.qualities.size())) {
            current_q_label = current_youtube_info.qualities[current_youtube_info.selected_quality_idx].label;
        }

        renderer.render_ui_overlay(width, height, player.get_current_time(), player.get_duration(), 
                                   player.is_paused(), is_fullscreen, ui_alpha, mx, my, is_scrubbing, 
                                   show_stats, video_filename, video_size, video_date, 
                                   video_res, stats.codec_name, stats.fps, stats.hw_acceleration_status,
                                   active_sub, active_note, /* show_back_btn */ true,
                                   !playlist_channels.empty(), show_playlist_panel,
                                   is_youtube_active, current_q_label, show_quality_menu);

        if (is_youtube_active && show_quality_menu && !current_youtube_info.qualities.empty()) {
            std::vector<std::string> quality_menu_options;
            for (const auto& q : current_youtube_info.qualities) {
                std::string q_display = q.label;
                if (q.height >= 4320) q_display += " (Ultra HD)";
                else if (q.height >= 2160) q_display += " (Ultra HD)";
                else if (q.height >= 1440) q_display += " (2K QHD)";
                else if (q.height == 1080) q_display += " (Full HD)";
                else if (q.height == 720) q_display += " (HD)";
                else if (q.height == 480) q_display += " (SD)";
                else if (q.height == 0) q_display = "Auto (تلقائي)";
                quality_menu_options.push_back(q_display);
            }
            renderer.render_quality_menu(width, height, mx, my, quality_menu_options, current_youtube_info.selected_quality_idx);
        }

        if (show_playlist_panel && !playlist_channels.empty()) {
            renderer.render_playlist_panel(width, height, mx, my, playlist_channels, current_channel_idx,
                                           playlist_scroll_y, playlist_filter_query, playlist_search_focused,
                                           is_fullscreen);
        }

        if (!is_fullscreen) {
            renderer.render_vlc_menu_bar(width, height, mx, my, active_menu_idx, 1.0f);
            if (active_menu_idx >= 0) {
                renderer.render_vlc_dropdown(width, height, mx, my, active_menu_idx);
            }
        }
        if (context_menu_active) {
            renderer.render_vlc_context_menu(width, height, mx, my, context_menu_x, context_menu_y, context_submenu_idx);
        }
        if (show_about_dialog) {
            renderer.render_about_dialog(width, height, mx, my);
        }
        if (show_network_dialog) {
            double now_sec = std::chrono::duration<double>(now.time_since_epoch()).count();
            renderer.render_network_dialog(width, height, mx, my, network_url_input, network_input_focused, show_more_options_checked, now_sec);
        }
        auto t_ui_done = std::chrono::high_resolution_clock::now();

        auto t_swap_start = std::chrono::high_resolution_clock::now();
        glfwSwapBuffers(window);
        auto t_swap_done = std::chrono::high_resolution_clock::now();
        bool osd_fading = (inactive_sec >= 2.4 && inactive_sec <= 3.1);
        if (player.is_paused() && !is_scrubbing && !osd_fading) {
            glfwWaitEventsTimeout(show_network_dialog ? 0.05 : 0.04);
        } else {
            glfwPollEvents();
        }

        if (std::chrono::duration<double>(now - last_title_update).count() >= 0.2) {
            double elapsed_sec = std::chrono::duration<double>(now - start_time_global).count();
            
            telemetry.record_sample(elapsed_sec, stats.fps, stats.decode_time_ms);

            std::string status_str = player.is_paused() ? "PAUSED ❚❚" : "PLAYING ▶";
            std::string time_str = format_time(player.get_current_time(), has_hours) + " / " + format_time(player.get_duration(), has_hours);
            std::string title = video_filename.empty() ? "VMP" : (video_filename + " - VMP");
            glfwSetWindowTitle(window, title.c_str());

            double ms_render = std::chrono::duration<double, std::milli>(t_render_done - t_loop_start).count();
            double ms_ui = std::chrono::duration<double, std::milli>(t_ui_done - t_render_done).count();
            double ms_swap = std::chrono::duration<double, std::milli>(t_swap_done - t_swap_start).count();

            std::cout << "\r[VMP Status] " << status_str << " | Time: " << time_str
                      << " | FPS: " << std::setw(3) << static_cast<int>(stats.fps)
                      << " | Dec: " << std::fixed << std::setprecision(1) << stats.decode_time_ms << "ms"
                      << " | Rnd: " << ms_render << "ms"
                      << " | UI: " << ms_ui << "ms"
                      << " | Swp: " << ms_swap << "ms"
                      << " | Buf: " << stats.buffered_frames << std::flush;

            last_title_update = now;
        }

        bool esc_pressed_now = (glfwGetKey(window, GLFW_KEY_ESCAPE) == GLFW_PRESS);
        if (esc_pressed_now && !esc_pressed_prev) {
            if (show_network_dialog) {
                show_network_dialog = false;
            } else if (show_playlist_panel) {
                show_playlist_panel = false;
                playlist_search_focused = false;
            } else if (show_about_dialog) {
                show_about_dialog = false;
            } else if (context_menu_active) {
                context_menu_active = false;
                context_submenu_idx = -1;
            } else if (active_menu_idx >= 0) {
                active_menu_idx = -1;
            } else if (is_fullscreen) {
                toggle_fullscreen_fn(window);
            } else {
                if (!video_filename.empty() && current_file_idx < playlist_files.size()) {
                    ResumeManager::get_instance().save_position(playlist_files[current_file_idx], player.get_current_time(), player.get_duration());
                }
                player.close_file();
                renderer.clear_video_frame();
                thumb_gen.stop();
                video_filename.clear();
                glfwSetWindowTitle(window, "VMP");
                if (opened_from_gallery && !folder_media_items.empty()) {
                    app_state = AppState::FOLDER_GALLERY;
                } else {
                    app_state = AppState::WELCOME;
                }
            }
            esc_pressed_prev = true;
        } else if (!esc_pressed_now) {
            esc_pressed_prev = false;
        }
    }

    std::cout << "\n\n[VMP Engine] Shutting down clean." << std::endl;
    thumb_gen.stop();
    player.stop();

    if (app_state == AppState::PLAYING && !video_filename.empty() && !playlist_files.empty() && current_file_idx < playlist_files.size()) {
        ResumeManager::get_instance().save_position(playlist_files[current_file_idx], player.get_current_time(), player.get_duration());
    }
    ResumeManager::get_instance().flush();

    config.set_float("audio", "volume", player.get_volume());
    config.set_bool("audio", "muted", player.is_muted());
    config.set_bool("video", "vsync", vsync_enabled);
    config.set_bool("video", "hdr_tone_mapping", hdr_toggle);
    config.set_bool("subtitles", "enabled", show_subtitles);
    config.set_float("subtitles", "delay_sec", static_cast<float>(subtitle_delay_sec));
    config.save();

    if (!export_filepath.empty()) {
        VMPStats stats = player.get_stats();
        telemetry.export_json(export_filepath, stats.codec_name, stats.width, stats.height, stats.hw_acceleration_status);
    }

    glfwDestroyWindow(window);
    glfwTerminate();

    return 0;
}
