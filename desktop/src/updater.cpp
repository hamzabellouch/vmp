#include "updater.h"
#include "update_utils.h"
#include <cstdlib>

#ifdef _WIN32

#include <unknwn.h>
#include <objidl.h>
#include <objbase.h>
#include <shellapi.h>
#include <wininet.h>
#include <dwmapi.h>
#include <gdiplus.h>
#include <shlwapi.h>
#include <thread>
#include <atomic>
#include <mutex>
#include <sstream>
#include <vector>
#include <algorithm>
#include <cwctype>

#ifndef VMP_VERSION_STRING
#define VMP_VERSION_STRING "v0.1.2-beta"
#endif

#ifndef IDI_VMP_APP_ICON
#define IDI_VMP_APP_ICON 101
#endif

namespace {
    const wchar_t* GITHUB_REPO_URL      = L"https://github.com/hamzabellouch/vmp";
    const wchar_t* GITHUB_RELEASES_URL  = L"https://github.com/hamzabellouch/vmp/releases";
    const wchar_t* GITHUB_API_URL       = L"https://api.github.com/repos/hamzabellouch/vmp/releases?per_page=15";

    std::wstring Utf8ToWide(const std::string& s) {
        if (s.empty()) return L"";
        int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
        if (len <= 0) return L"";
        std::wstring out(len, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &out[0], len);
        return out;
    }

    std::string WideToUtf8(const std::wstring& s) {
        if (s.empty()) return "";
        int len = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
        if (len <= 0) return "";
        std::string out(len, '\0');
        WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &out[0], len, nullptr, nullptr);
        return out;
    }

    bool VerifyPeExecutableW(const std::wstring& path) {
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER sz = { 0 };
        bool ok = false;
        if (GetFileSizeEx(h, &sz) && sz.QuadPart >= 65536) {
            BYTE hdr[2] = { 0, 0 };
            DWORD readBytes = 0;
            if (ReadFile(h, hdr, 2, &readBytes, NULL) && readBytes == 2) {
                ok = (hdr[0] == 0x4D && hdr[1] == 0x5A); // MZ
            }
        }
        CloseHandle(h);
        return ok;
    }

    // Midnight Navy Theme Palette (matching Zero)
    const COLORREF CLR_BG           = RGB(20, 26, 36);     // #141A24 Deep Midnight Navy
    const COLORREF CLR_CARD_BG      = RGB(26, 33, 45);     // #1A212D Title Bar Match
    const COLORREF CLR_BORDER       = RGB(40, 53, 72);     // #283548 Soft Midnight Border
    const COLORREF CLR_ACCENT       = RGB(0, 120, 215);    // #0078D7 Windows Accent Blue
    const COLORREF CLR_ACCENT_HOVER = RGB(24, 140, 235);
    const COLORREF CLR_ACCENT_PRESS = RGB(0, 95, 175);
    const COLORREF CLR_TEXT_NORMAL  = RGB(226, 232, 240);  // #E2E8F0 Clean Silver White
    const COLORREF CLR_TEXT_MUTED   = RGB(141, 155, 176);  // #8D9BB0 Slate
    const COLORREF CLR_BTN_BG       = RGB(34, 44, 61);     // #222C3D
    const COLORREF CLR_BTN_HOVER    = RGB(44, 58, 80);
    const COLORREF CLR_BTN_BORDER   = RGB(55, 70, 95);     // #37465F
    const COLORREF CLR_BTN_PRESSED  = RGB(20, 26, 36);     // #141A24
    const COLORREF CLR_BAR_BG       = RGB(20, 26, 36);

    const UINT WM_APP_CHECK_FINISHED    = WM_APP + 201;
    const UINT WM_APP_DOWNLOAD_PROGRESS = WM_APP + 202;
    const UINT WM_APP_DOWNLOAD_FINISHED = WM_APP + 203;

    const int IDC_BTN_ACTION_PRIMARY    = 6001;
    const int IDC_BTN_ACTION_SECONDARY  = 6002;
    const int IDC_BTN_ACTION_CANCEL     = 6003;

    enum class UpdateState {
        Checking,
        UpToDate,
        UpdateAvailable,
        Downloading,
        Restarting,
        Error
    };

    struct AssetInfo {
        std::wstring name;
        std::wstring downloadUrl;
    };

    struct ReleaseInfo {
        std::wstring tagName;
        std::wstring releaseTitle;
        std::wstring releaseNotes;
        std::wstring htmlUrl;
        std::wstring downloadUrl;
        std::wstring assetName;
        bool isUpdateAvailable = false;
        bool checkSucceeded = false;
        std::wstring errorMessage;
    };

    std::wstring GetCurrentVersionW() {
        const char* ver = VMP_VERSION_STRING;
        if (!ver) return L"0.1.2-beta";
        if (ver[0] == 'v' || ver[0] == 'V') ver++;
        int len = MultiByteToWideChar(CP_UTF8, 0, ver, -1, nullptr, 0);
        if (len <= 1) return L"0.1.2-beta";
        std::wstring out(len - 1, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, ver, -1, &out[0], len);
        return out;
    }

    UINT GetDlgDpi(HWND hWnd) {
        typedef UINT (WINAPI *GetDpiForWindowProc)(HWND);
        static GetDpiForWindowProc pGetDpi = (GetDpiForWindowProc)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
        if (pGetDpi && hWnd) {
            UINT dpi = pGetDpi(hWnd);
            if (dpi != 0) return dpi;
        }
        HDC hdc = GetDC(hWnd);
        UINT dpi = GetDeviceCaps(hdc, LOGPIXELSY);
        ReleaseDC(hWnd, hdc);
        return dpi ? dpi : 96;
    }

    int ScaleDpi(int value, UINT dpi) {
        return MulDiv(value, dpi, 96);
    }

    bool EndsWithIgnoreCase(const std::wstring& str, const std::wstring& suffix) {
        if (str.length() < suffix.length()) return false;
        std::wstring s1 = str.substr(str.length() - suffix.length());
        return _wcsicmp(s1.c_str(), suffix.c_str()) == 0;
    }

    bool ContainsIgnoreCase(const std::wstring& str, const std::wstring& sub) {
        auto it = std::search(
            str.begin(), str.end(),
            sub.begin(), sub.end(),
            [](wchar_t ch1, wchar_t ch2) { return towlower(ch1) == towlower(ch2); }
        );
        return (it != str.end());
    }

    bool IsInstalledSetupMode() {
        wchar_t exePath[MAX_PATH] = { 0 };
        if (!GetModuleFileNameW(NULL, exePath, MAX_PATH)) return false;

        wchar_t dirPath[MAX_PATH] = { 0 };
        wcscpy_s(dirPath, exePath);
        PathRemoveFileSpecW(dirPath);

        std::wstring uninsPath = std::wstring(dirPath) + L"\\unins000.exe";
        if (GetFileAttributesW(uninsPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
            return true;
        }
        if (ContainsIgnoreCase(exePath, L"\\Program Files\\") ||
            ContainsIgnoreCase(exePath, L"\\Programs\\VMP\\")) {
            return true;
        }
        return false;
    }

    bool RunHiddenProcess(const std::wstring& cmd) {
        STARTUPINFOW si = { sizeof(si) };
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi = { 0 };
        std::vector<wchar_t> buf(cmd.begin(), cmd.end());
        buf.push_back(L'\0');

        if (CreateProcessW(NULL, buf.data(), NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
            WaitForSingleObject(pi.hProcess, 30000);
            DWORD exitCode = 1;
            GetExitCodeProcess(pi.hProcess, &exitCode);
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
            return (exitCode == 0);
        }
        return false;
    }

    struct UpdateContext {
        HWND hWnd = nullptr;
        HWND hBtnPrimary = nullptr;
        HWND hBtnSecondary = nullptr;
        HWND hBtnCancel = nullptr;

        HFONT hFontTitle = nullptr;
        HFONT hFontSubtitle = nullptr;
        HFONT hFontBody = nullptr;
        HFONT hFontBold = nullptr;
        HFONT hFontSmall = nullptr;
        HBRUSH hBrushBg = nullptr;

        UpdateState state = UpdateState::Checking;
        ReleaseInfo releaseInfo;
        bool isSetupInstall = false;
        std::wstring downloadedSetupPath;

        std::atomic<bool> cancelToken{false};
        std::atomic<bool> isDialogActive{true};

        std::atomic<int> downloadPercent{0};
        std::atomic<size_t> downloadedBytes{0};
        std::atomic<size_t> totalBytes{0};
        std::mutex mtx;
        std::wstring downloadError;

        std::thread checkThread;
        std::thread downloadThread;
    };

    void DrawDarkCapsuleButton(HDC hdc, RECT rc, const wchar_t* text, bool isHovered, bool isPressed, bool isAccent, HFONT hFont) {
        HBRUSH hBrParent = CreateSolidBrush(CLR_BG);
        FillRect(hdc, &rc, hBrParent);
        DeleteObject(hBrParent);

        Gdiplus::Graphics g(hdc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

        float x = (float)rc.left + 1.0f;
        float y = (float)rc.top + 1.0f;
        float w = (float)(rc.right - rc.left) - 2.0f;
        float h = (float)(rc.bottom - rc.top) - 2.0f;
        float r = h;

        Gdiplus::GraphicsPath path;
        path.AddArc(x, y, r, r, 90, 180);
        path.AddArc(x + w - r, y, r, r, 270, 180);
        path.CloseFigure();

        Gdiplus::Color fillCol;
        Gdiplus::Color borderCol;

        if (isAccent) {
            if (isPressed) {
                fillCol = Gdiplus::Color(255, GetRValue(CLR_ACCENT_PRESS), GetGValue(CLR_ACCENT_PRESS), GetBValue(CLR_ACCENT_PRESS));
                borderCol = Gdiplus::Color(255, 0, 120, 215);
            } else if (isHovered) {
                fillCol = Gdiplus::Color(255, GetRValue(CLR_ACCENT_HOVER), GetGValue(CLR_ACCENT_HOVER), GetBValue(CLR_ACCENT_HOVER));
                borderCol = Gdiplus::Color(255, 70, 175, 255);
            } else {
                fillCol = Gdiplus::Color(255, GetRValue(CLR_ACCENT), GetGValue(CLR_ACCENT), GetBValue(CLR_ACCENT));
                borderCol = Gdiplus::Color(255, 40, 150, 255);
            }
        } else {
            if (isPressed) {
                fillCol = Gdiplus::Color(255, GetRValue(CLR_BTN_PRESSED), GetGValue(CLR_BTN_PRESSED), GetBValue(CLR_BTN_PRESSED));
                borderCol = Gdiplus::Color(255, 40, 53, 72);
            } else if (isHovered) {
                fillCol = Gdiplus::Color(255, GetRValue(CLR_BTN_HOVER), GetGValue(CLR_BTN_HOVER), GetBValue(CLR_BTN_HOVER));
                borderCol = Gdiplus::Color(255, 70, 90, 120);
            } else {
                fillCol = Gdiplus::Color(255, GetRValue(CLR_BTN_BG), GetGValue(CLR_BTN_BG), GetBValue(CLR_BTN_BG));
                borderCol = Gdiplus::Color(255, GetRValue(CLR_BTN_BORDER), GetGValue(CLR_BTN_BORDER), GetBValue(CLR_BTN_BORDER));
            }
        }

        Gdiplus::SolidBrush br(fillCol);
        g.FillPath(&br, &path);

        Gdiplus::Pen pen(borderCol, 1.2f);
        g.DrawPath(&pen, &path);

        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 255));
        HFONT hOld = (HFONT)SelectObject(hdc, hFont);
        DrawTextW(hdc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(hdc, hOld);
    }

    void LayoutControls(UpdateContext* ctx) {
        if (!ctx || !ctx->hWnd) return;

        RECT rcClient;
        GetClientRect(ctx->hWnd, &rcClient);
        int width = rcClient.right;
        int height = rcClient.bottom;

        UINT dpi = GetDlgDpi(ctx->hWnd);
        int margin = ScaleDpi(20, dpi);
        int btnHeight = ScaleDpi(32, dpi);
        int btnY = height - margin - btnHeight;

        switch (ctx->state) {
        case UpdateState::Checking: {
            int btnW = ScaleDpi(110, dpi);
            ShowWindow(ctx->hBtnPrimary, SW_HIDE);
            ShowWindow(ctx->hBtnSecondary, SW_HIDE);
            SetWindowPos(ctx->hBtnCancel, nullptr, width - margin - btnW, btnY, btnW, btnHeight, SWP_NOZORDER | SWP_SHOWWINDOW);
            SetWindowTextW(ctx->hBtnCancel, L"Cancel");
            break;
        }
        case UpdateState::UpToDate: {
            int btnW1 = ScaleDpi(130, dpi);
            int btnW2 = ScaleDpi(90, dpi);
            ShowWindow(ctx->hBtnCancel, SW_HIDE);

            SetWindowPos(ctx->hBtnPrimary, nullptr, width - margin - btnW2, btnY, btnW2, btnHeight, SWP_NOZORDER | SWP_SHOWWINDOW);
            SetWindowTextW(ctx->hBtnPrimary, L"OK");

            SetWindowPos(ctx->hBtnSecondary, nullptr, width - margin - btnW2 - ScaleDpi(10, dpi) - btnW1, btnY, btnW1, btnHeight, SWP_NOZORDER | SWP_SHOWWINDOW);
            SetWindowTextW(ctx->hBtnSecondary, L"Go to GitHub");
            break;
        }
        case UpdateState::UpdateAvailable: {
            bool hasDownloadUrl = false;
            {
                std::lock_guard<std::mutex> lk(ctx->mtx);
                hasDownloadUrl = !ctx->releaseInfo.downloadUrl.empty();
            }
            if (hasDownloadUrl) {
                int btnW1 = ScaleDpi(145, dpi);
                int btnW2 = ScaleDpi(120, dpi);
                int btnW3 = ScaleDpi(90, dpi);

                int x = width - margin;

                x -= btnW3;
                SetWindowPos(ctx->hBtnCancel, nullptr, x, btnY, btnW3, btnHeight, SWP_NOZORDER | SWP_SHOWWINDOW);
                SetWindowTextW(ctx->hBtnCancel, L"Later");

                x -= (btnW2 + ScaleDpi(10, dpi));
                SetWindowPos(ctx->hBtnSecondary, nullptr, x, btnY, btnW2, btnHeight, SWP_NOZORDER | SWP_SHOWWINDOW);
                SetWindowTextW(ctx->hBtnSecondary, L"Go to GitHub");

                x -= (btnW1 + ScaleDpi(10, dpi));
                SetWindowPos(ctx->hBtnPrimary, nullptr, x, btnY, btnW1, btnHeight, SWP_NOZORDER | SWP_SHOWWINDOW);
                SetWindowTextW(ctx->hBtnPrimary, ctx->isSetupInstall ? L"Install Update" : L"Update In-Place");
            } else {
                int btnW1 = ScaleDpi(130, dpi);
                int btnW2 = ScaleDpi(90, dpi);

                ShowWindow(ctx->hBtnCancel, SW_HIDE);

                SetWindowPos(ctx->hBtnSecondary, nullptr, width - margin - btnW2 - ScaleDpi(10, dpi) - btnW1, btnY, btnW1, btnHeight, SWP_NOZORDER | SWP_SHOWWINDOW);
                SetWindowTextW(ctx->hBtnSecondary, L"Go to GitHub");

                SetWindowPos(ctx->hBtnPrimary, nullptr, width - margin - btnW2, btnY, btnW2, btnHeight, SWP_NOZORDER | SWP_SHOWWINDOW);
                SetWindowTextW(ctx->hBtnPrimary, L"Close");
            }
            break;
        }
        case UpdateState::Downloading: {
            int btnW = ScaleDpi(110, dpi);
            ShowWindow(ctx->hBtnPrimary, SW_HIDE);
            ShowWindow(ctx->hBtnSecondary, SW_HIDE);
            SetWindowPos(ctx->hBtnCancel, nullptr, width - margin - btnW, btnY, btnW, btnHeight, SWP_NOZORDER | SWP_SHOWWINDOW);
            SetWindowTextW(ctx->hBtnCancel, L"Cancel");
            break;
        }
        case UpdateState::Restarting: {
            ShowWindow(ctx->hBtnPrimary, SW_HIDE);
            ShowWindow(ctx->hBtnSecondary, SW_HIDE);
            ShowWindow(ctx->hBtnCancel, SW_HIDE);
            break;
        }
        case UpdateState::Error: {
            int btnW1 = ScaleDpi(130, dpi);
            int btnW2 = ScaleDpi(90, dpi);
            ShowWindow(ctx->hBtnCancel, SW_HIDE);

            SetWindowPos(ctx->hBtnSecondary, nullptr, width - margin - btnW2 - ScaleDpi(10, dpi) - btnW1, btnY, btnW1, btnHeight, SWP_NOZORDER | SWP_SHOWWINDOW);
            SetWindowTextW(ctx->hBtnSecondary, L"Go to GitHub");

            SetWindowPos(ctx->hBtnPrimary, nullptr, width - margin - btnW2, btnY, btnW2, btnHeight, SWP_NOZORDER | SWP_SHOWWINDOW);
            SetWindowTextW(ctx->hBtnPrimary, L"Close");
            break;
        }
        }
    }

    void CheckThreadProc(UpdateContext* ctx) {
        auto finishWith = [&](const ReleaseInfo& info) {
            {
                std::lock_guard<std::mutex> lk(ctx->mtx);
                ctx->releaseInfo = info;
            }
            if (ctx->isDialogActive.load()) PostMessageW(ctx->hWnd, WM_APP_CHECK_FINISHED, 0, 0);
        };

        HINTERNET hInternet = InternetOpenW(L"VMP-Updater/1.0", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
        if (!hInternet) {
            ReleaseInfo info;
            info.checkSucceeded = false;
            info.errorMessage = L"Failed to initialize network interface.";
            finishWith(info);
            return;
        }

        DWORD timeoutMs = 8000;
        InternetSetOptionW(hInternet, INTERNET_OPTION_CONNECT_TIMEOUT, &timeoutMs, sizeof(timeoutMs));
        InternetSetOptionW(hInternet, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeoutMs, sizeof(timeoutMs));

        DWORD flags = INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_SECURE;
        HINTERNET hUrl = InternetOpenUrlW(
            hInternet,
            GITHUB_API_URL,
            L"User-Agent: VMP-Updater/1.0\r\nAccept: application/vnd.github.v3+json\r\n",
            -1,
            flags,
            0
        );

        if (!hUrl) {
            InternetCloseHandle(hInternet);
            ReleaseInfo info;
            info.checkSucceeded = false;
            info.errorMessage = L"Unable to connect to GitHub. Please check your internet connection.";
            finishWith(info);
            return;
        }

        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        HttpQueryInfoW(hUrl, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &statusCode, &statusSize, NULL);

        if (statusCode == 404) {
            InternetCloseHandle(hUrl);
            InternetCloseHandle(hInternet);
            ReleaseInfo info;
            info.checkSucceeded = true;
            info.isUpdateAvailable = false;
            finishWith(info);
            return;
        }

        if (statusCode != 200) {
            InternetCloseHandle(hUrl);
            InternetCloseHandle(hInternet);
            ReleaseInfo info;
            info.checkSucceeded = false;
            info.errorMessage = L"GitHub API responded with code: " + std::to_wstring(statusCode);
            finishWith(info);
            return;
        }

        std::string rawJson;
        char buffer[4096];
        DWORD bytesRead = 0;
        BOOL readOk = FALSE;
        while (!ctx->cancelToken.load() && (readOk = InternetReadFile(hUrl, buffer, sizeof(buffer), &bytesRead)) != FALSE && bytesRead > 0) {
            rawJson.append(buffer, bytesRead);
        }

        InternetCloseHandle(hUrl);
        InternetCloseHandle(hInternet);

        if (ctx->cancelToken.load()) return;

        if (!readOk || rawJson.empty()) {
            ReleaseInfo info;
            info.checkSucceeded = false;
            info.errorMessage = readOk ? L"Empty response received from GitHub." : L"Connection interrupted while reading GitHub response.";
            finishWith(info);
            return;
        }

        vmp_update::UpdateRelease latest;
        if (!vmp_update::pick_latest_release(rawJson, latest)) {
            ReleaseInfo info;
            info.checkSucceeded = true;
            info.isUpdateAvailable = false;
            finishWith(info);
            return;
        }

        ReleaseInfo info;
        info.tagName = Utf8ToWide(latest.tag_name);
        info.releaseTitle = Utf8ToWide(latest.name);
        info.htmlUrl = latest.html_url.empty() ? GITHUB_RELEASES_URL : Utf8ToWide(latest.html_url);
        info.checkSucceeded = true;

        std::vector<AssetInfo> assets;
        assets.reserve(latest.assets.size());
        for (const auto& a : latest.assets) {
            if (!vmp_update::is_trusted_github_url(a.download_url)) continue;
            assets.push_back({ Utf8ToWide(a.name), Utf8ToWide(a.download_url) });
        }

        if (ctx->isSetupInstall) {
            for (const auto& a : assets) {
                if (ContainsIgnoreCase(a.name, L"windows") && ContainsIgnoreCase(a.name, L"setup") && EndsWithIgnoreCase(a.name, L".exe")) {
                    info.downloadUrl = a.downloadUrl;
                    info.assetName = a.name;
                    break;
                }
            }
        } else {
            for (const auto& a : assets) {
                if (ContainsIgnoreCase(a.name, L"windows") && ContainsIgnoreCase(a.name, L"portable") && EndsWithIgnoreCase(a.name, L".exe")) {
                    info.downloadUrl = a.downloadUrl;
                    info.assetName = a.name;
                    break;
                }
            }
            if (info.downloadUrl.empty()) {
                for (const auto& a : assets) {
                    if (ContainsIgnoreCase(a.name, L"windows") && !ContainsIgnoreCase(a.name, L"setup") && EndsWithIgnoreCase(a.name, L".exe")) {
                        info.downloadUrl = a.downloadUrl;
                        info.assetName = a.name;
                        break;
                    }
                }
            }
            if (info.downloadUrl.empty()) {
                for (const auto& a : assets) {
                    if (ContainsIgnoreCase(a.name, L"windows") && EndsWithIgnoreCase(a.name, L".zip")) {
                        info.downloadUrl = a.downloadUrl;
                        info.assetName = a.name;
                        break;
                    }
                }
            }
        }

        vmp_update::SemVer remoteVer = vmp_update::parse_semver(latest.tag_name);
        vmp_update::SemVer localVer = vmp_update::parse_semver(VMP_VERSION_STRING);
        info.isUpdateAvailable = vmp_update::is_remote_newer(remoteVer, localVer);

        finishWith(info);
    }

    void DownloadThreadProc(UpdateContext* ctx) {
        wchar_t exePath[MAX_PATH] = { 0 };
        GetModuleFileNameW(NULL, exePath, MAX_PATH);

        wchar_t dirPath[MAX_PATH] = { 0 };
        wcscpy_s(dirPath, exePath);
        PathRemoveFileSpecW(dirPath);

        std::wstring targetTmp;
        std::wstring newExePath = std::wstring(dirPath) + L"\\VMP.new.exe";
        if (ctx->isSetupInstall) {
            wchar_t tempDir[MAX_PATH] = { 0 };
            GetTempPathW(MAX_PATH, tempDir);
            targetTmp = std::wstring(tempDir) + L"VMP-Setup-Update.exe";
        } else {
            targetTmp = std::wstring(dirPath) + L"\\VMP.download.tmp";
            DeleteFileW(newExePath.c_str());
        }
        DeleteFileW(targetTmp.c_str());

        HINTERNET hInternet = InternetOpenW(L"VMP-Updater/1.0", INTERNET_OPEN_TYPE_PRECONFIG, NULL, NULL, 0);
        if (!hInternet) {
            {
                std::lock_guard<std::mutex> lk(ctx->mtx);
                ctx->downloadError = L"Failed to initiate download session.";
            }
            if (ctx->isDialogActive.load()) PostMessageW(ctx->hWnd, WM_APP_DOWNLOAD_FINISHED, FALSE, 0);
            return;
        }

        DWORD connectTimeoutMs = 10000;
        DWORD receiveTimeoutMs = 20000;
        InternetSetOptionW(hInternet, INTERNET_OPTION_CONNECT_TIMEOUT, &connectTimeoutMs, sizeof(connectTimeoutMs));
        InternetSetOptionW(hInternet, INTERNET_OPTION_RECEIVE_TIMEOUT, &receiveTimeoutMs, sizeof(receiveTimeoutMs));

        std::wstring downloadUrl;
        std::wstring assetName;
        {
            std::lock_guard<std::mutex> lk(ctx->mtx);
            downloadUrl = ctx->releaseInfo.downloadUrl;
            assetName = ctx->releaseInfo.assetName;
        }
        std::wstring currentUrl = downloadUrl;
        if (!vmp_update::is_trusted_github_url(WideToUtf8(currentUrl))) {
            InternetCloseHandle(hInternet);
            {
                std::lock_guard<std::mutex> lk(ctx->mtx);
                ctx->downloadError = L"Untrusted update download URL rejected.";
            }
            if (ctx->isDialogActive.load()) PostMessageW(ctx->hWnd, WM_APP_DOWNLOAD_FINISHED, FALSE, 0);
            return;
        }

        HINTERNET hUrl = NULL;
        DWORD finalStatusCode = 0;
        bool redirectRejected = false;
        for (int redirectCount = 0; redirectCount < 5; ++redirectCount) {
            hUrl = InternetOpenUrlW(hInternet, currentUrl.c_str(),
                                    L"User-Agent: VMP-Updater/1.0\r\n", -1,
                                    INTERNET_FLAG_RELOAD | INTERNET_FLAG_SECURE | INTERNET_FLAG_NO_AUTO_REDIRECT, 0);
            if (!hUrl) break;

            DWORD statusCode = 0;
            DWORD statusSize = sizeof(statusCode);
            if (HttpQueryInfoW(hUrl, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER, &statusCode, &statusSize, NULL)) {
                finalStatusCode = statusCode;
                if (statusCode == 301 || statusCode == 302 || statusCode == 307 || statusCode == 308) {
                    wchar_t redirectLocation[2048] = { 0 };
                    DWORD locSize = sizeof(redirectLocation);
                    if (HttpQueryInfoW(hUrl, HTTP_QUERY_LOCATION, redirectLocation, &locSize, NULL)) {
                        InternetCloseHandle(hUrl);
                        hUrl = NULL;
                        if (!vmp_update::is_trusted_github_url(WideToUtf8(redirectLocation))) {
                            redirectRejected = true;
                            break;
                        }
                        currentUrl = redirectLocation;
                        continue;
                    }
                }
            }
            break;
        }

        if (redirectRejected || !hUrl || finalStatusCode != 200) {
            if (hUrl) InternetCloseHandle(hUrl);
            InternetCloseHandle(hInternet);
            {
                std::lock_guard<std::mutex> lk(ctx->mtx);
                if (redirectRejected) {
                    ctx->downloadError = L"Update redirect pointed to an untrusted host.";
                } else {
                    ctx->downloadError = (finalStatusCode != 0 && finalStatusCode != 200)
                        ? (L"GitHub download returned HTTP " + std::to_wstring(finalStatusCode) + L".")
                        : L"Failed to open download stream from GitHub.";
                }
            }
            if (ctx->isDialogActive.load()) PostMessageW(ctx->hWnd, WM_APP_DOWNLOAD_FINISHED, FALSE, 0);
            return;
        }

        DWORD totalSize = 0;
        DWORD querySize = sizeof(totalSize);
        bool hasContentLength = (HttpQueryInfoW(hUrl, HTTP_QUERY_CONTENT_LENGTH | HTTP_QUERY_FLAG_NUMBER, &totalSize, &querySize, NULL) != FALSE);
        ctx->totalBytes.store(hasContentLength ? totalSize : 0);

        HANDLE hFile = CreateFileW(targetTmp.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hFile == INVALID_HANDLE_VALUE) {
            DWORD fileErr = GetLastError();
            InternetCloseHandle(hUrl);
            InternetCloseHandle(hInternet);
            {
                std::lock_guard<std::mutex> lk(ctx->mtx);
                ctx->downloadError = (fileErr == ERROR_ACCESS_DENIED && !ctx->isSetupInstall)
                    ? L"No write permission in the current folder. Move VMP Portable to a writable folder (e.g. Desktop or Downloads) and retry."
                    : L"Failed to create temporary file for update.";
            }
            if (ctx->isDialogActive.load()) PostMessageW(ctx->hWnd, WM_APP_DOWNLOAD_FINISHED, FALSE, 0);
            return;
        }

        char buffer[32768];
        DWORD bytesRead = 0;
        DWORD totalDownloaded = 0;
        BOOL readOk = FALSE;

        while ((readOk = InternetReadFile(hUrl, buffer, sizeof(buffer), &bytesRead)) != FALSE && bytesRead > 0) {
            if (ctx->cancelToken.load()) {
                CloseHandle(hFile);
                DeleteFileW(targetTmp.c_str());
                InternetCloseHandle(hUrl);
                InternetCloseHandle(hInternet);
                return;
            }

            DWORD written = 0;
            if (!WriteFile(hFile, buffer, bytesRead, &written, NULL) || written != bytesRead) {
                CloseHandle(hFile);
                DeleteFileW(targetTmp.c_str());
                InternetCloseHandle(hUrl);
                InternetCloseHandle(hInternet);
                {
                    std::lock_guard<std::mutex> lk(ctx->mtx);
                    ctx->downloadError = L"Failed to write update data to disk.";
                }
                if (ctx->isDialogActive.load()) PostMessageW(ctx->hWnd, WM_APP_DOWNLOAD_FINISHED, FALSE, 0);
                return;
            }
            totalDownloaded += written;
            ctx->downloadedBytes.store(totalDownloaded);

            int pct = (hasContentLength && totalSize > 0) ? (int)((totalDownloaded * 100ULL) / totalSize) : 0;
            ctx->downloadPercent.store(pct);

            if (ctx->isDialogActive.load()) PostMessageW(ctx->hWnd, WM_APP_DOWNLOAD_PROGRESS, (WPARAM)pct, 0);
        }

        CloseHandle(hFile);
        InternetCloseHandle(hUrl);
        InternetCloseHandle(hInternet);

        if (ctx->cancelToken.load()) {
            DeleteFileW(targetTmp.c_str());
            return;
        }

        if (!readOk || totalDownloaded == 0 || (hasContentLength && totalSize > 0 && totalDownloaded != totalSize)) {
            DeleteFileW(targetTmp.c_str());
            {
                std::lock_guard<std::mutex> lk(ctx->mtx);
                ctx->downloadError = (totalDownloaded == 0)
                    ? L"Downloaded update file is empty."
                    : L"Download was interrupted or incomplete. Please try again.";
            }
            if (ctx->isDialogActive.load()) PostMessageW(ctx->hWnd, WM_APP_DOWNLOAD_FINISHED, FALSE, 0);
            return;
        }

        if (ctx->isSetupInstall) {
            if (!VerifyPeExecutableW(targetTmp)) {
                DeleteFileW(targetTmp.c_str());
                {
                    std::lock_guard<std::mutex> lk(ctx->mtx);
                    ctx->downloadError = L"Downloaded installer failed integrity validation.";
                }
                if (ctx->isDialogActive.load()) PostMessageW(ctx->hWnd, WM_APP_DOWNLOAD_FINISHED, FALSE, 0);
                return;
            }
            {
                std::lock_guard<std::mutex> lk(ctx->mtx);
                ctx->downloadedSetupPath = targetTmp;
            }
            if (ctx->isDialogActive.load()) PostMessageW(ctx->hWnd, WM_APP_DOWNLOAD_FINISHED, TRUE, 0);
            return;
        }

        bool isZip = EndsWithIgnoreCase(assetName, L".zip");
        if (isZip) {
            std::wstring stagingDir = std::wstring(dirPath) + L"\\VMP_staging";
            CreateDirectoryW(stagingDir.c_str(), NULL);

            wchar_t sysDir[MAX_PATH] = { 0 };
            GetSystemDirectoryW(sysDir, MAX_PATH);
            std::wstring tarExe = std::wstring(sysDir) + L"\\tar.exe";
            std::wstring tarCmd = L"\"" + tarExe + L"\" -xf \"" + targetTmp + L"\" -C \"" + stagingDir + L"\"";
            RunHiddenProcess(tarCmd);

            std::wstring extractedExe = stagingDir + L"\\VMP.exe";
            if (GetFileAttributesW(extractedExe.c_str()) != INVALID_FILE_ATTRIBUTES) {
                MoveFileExW(extractedExe.c_str(), newExePath.c_str(), MOVEFILE_REPLACE_EXISTING);
            } else {
                WIN32_FIND_DATAW fd;
                HANDLE hFind = FindFirstFileW((stagingDir + L"\\*.exe").c_str(), &fd);
                if (hFind != INVALID_HANDLE_VALUE) {
                    MoveFileExW((stagingDir + L"\\" + fd.cFileName).c_str(), newExePath.c_str(), MOVEFILE_REPLACE_EXISTING);
                    FindClose(hFind);
                }
            }

            DeleteFileW(targetTmp.c_str());
            RemoveDirectoryW(stagingDir.c_str());
        } else {
            MoveFileExW(targetTmp.c_str(), newExePath.c_str(), MOVEFILE_REPLACE_EXISTING);
        }

        if (!VerifyPeExecutableW(newExePath)) {
            DeleteFileW(newExePath.c_str());
            {
                std::lock_guard<std::mutex> lk(ctx->mtx);
                ctx->downloadError = L"Downloaded VMP executable failed integrity validation.";
            }
            if (ctx->isDialogActive.load()) PostMessageW(ctx->hWnd, WM_APP_DOWNLOAD_FINISHED, FALSE, 0);
            return;
        }

        if (ctx->isDialogActive.load()) PostMessageW(ctx->hWnd, WM_APP_DOWNLOAD_FINISHED, TRUE, 0);
    }

    LRESULT CALLBACK UpdateWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        UpdateContext* ctx = reinterpret_cast<UpdateContext*>(GetWindowLongPtr(hWnd, GWLP_USERDATA));

        switch (msg) {
        case WM_CREATE: {
            CREATESTRUCT* pcs = reinterpret_cast<CREATESTRUCT*>(lParam);
            ctx = reinterpret_cast<UpdateContext*>(pcs->lpCreateParams);
            SetWindowLongPtr(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ctx));
            ctx->hWnd = hWnd;

            // Dark Midnight Navy Title Bar
            BOOL darkMode = TRUE;
            DwmSetWindowAttribute(hWnd, 20, &darkMode, sizeof(darkMode));
            DwmSetWindowAttribute(hWnd, 19, &darkMode, sizeof(darkMode));
            COLORREF capColor = CLR_CARD_BG;
            DwmSetWindowAttribute(hWnd, 35, &capColor, sizeof(capColor));
            COLORREF txtColor = CLR_TEXT_NORMAL;
            DwmSetWindowAttribute(hWnd, 36, &txtColor, sizeof(txtColor));

            HICON hBigIcon = LoadIconW(GetModuleHandle(nullptr), MAKEINTRESOURCEW(IDI_VMP_APP_ICON));
            HICON hSmallIcon = (HICON)LoadImageW(GetModuleHandle(nullptr), MAKEINTRESOURCEW(IDI_VMP_APP_ICON), IMAGE_ICON,
                                                 GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR | LR_SHARED);
            if (hBigIcon) SendMessage(hWnd, WM_SETICON, ICON_BIG, (LPARAM)hBigIcon);
            if (hSmallIcon) SendMessage(hWnd, WM_SETICON, ICON_SMALL, (LPARAM)hSmallIcon);

            ctx->hBrushBg = CreateSolidBrush(CLR_BG);
            UINT dpi = GetDlgDpi(hWnd);

            ctx->hFontTitle = CreateFontW(ScaleDpi(-18, dpi), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                          CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
            ctx->hFontSubtitle = CreateFontW(ScaleDpi(-13, dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
            ctx->hFontBody = CreateFontW(ScaleDpi(-14, dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                         CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
            ctx->hFontBold = CreateFontW(ScaleDpi(-14, dpi), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                         DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                         CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
            ctx->hFontSmall = CreateFontW(ScaleDpi(-12, dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                          CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

            ctx->hBtnPrimary = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                               0, 0, 0, 0, hWnd, (HMENU)(INT_PTR)IDC_BTN_ACTION_PRIMARY, GetModuleHandle(nullptr), nullptr);
            ctx->hBtnSecondary = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                                 0, 0, 0, 0, hWnd, (HMENU)(INT_PTR)IDC_BTN_ACTION_SECONDARY, GetModuleHandle(nullptr), nullptr);
            ctx->hBtnCancel = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                                              0, 0, 0, 0, hWnd, (HMENU)(INT_PTR)IDC_BTN_ACTION_CANCEL, GetModuleHandle(nullptr), nullptr);

            LayoutControls(ctx);
            ctx->checkThread = std::thread(CheckThreadProc, ctx);
            return 0;
        }

        case WM_DRAWITEM: {
            if (!ctx) return FALSE;
            DRAWITEMSTRUCT* pDIS = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
            bool isPressed = (pDIS->itemState & ODS_SELECTED) != 0;
            bool isAccent = false;

            bool hasDownloadUrl = false;
            {
                std::lock_guard<std::mutex> lk(ctx->mtx);
                hasDownloadUrl = !ctx->releaseInfo.downloadUrl.empty();
            }
            if (pDIS->CtlID == IDC_BTN_ACTION_PRIMARY) {
                if (ctx->state == UpdateState::UpdateAvailable && hasDownloadUrl) {
                    isAccent = true;
                } else if (ctx->state == UpdateState::UpToDate) {
                    isAccent = true;
                }
            } else if (pDIS->CtlID == IDC_BTN_ACTION_SECONDARY) {
                if (ctx->state == UpdateState::UpdateAvailable && !hasDownloadUrl) {
                    isAccent = true;
                }
            }

            wchar_t text[128] = { 0 };
            GetWindowTextW(pDIS->hwndItem, text, 128);
            DrawDarkCapsuleButton(pDIS->hDC, pDIS->rcItem, text, false, isPressed, isAccent, isAccent ? ctx->hFontBold : ctx->hFontBody);
            return TRUE;
        }

        case WM_COMMAND: {
            int wmId = LOWORD(wParam);
            switch (wmId) {
            case IDC_BTN_ACTION_PRIMARY: {
                bool hasDownloadUrl = false;
                {
                    std::lock_guard<std::mutex> lk(ctx->mtx);
                    hasDownloadUrl = !ctx->releaseInfo.downloadUrl.empty();
                }
                if (ctx->state == UpdateState::UpdateAvailable && hasDownloadUrl) {
                    if (ctx->downloadThread.joinable()) {
                        ctx->downloadThread.join();
                    }
                    ctx->cancelToken.store(false);
                    ctx->state = UpdateState::Downloading;
                    ctx->downloadPercent.store(0);
                    ctx->downloadedBytes.store(0);
                    ctx->totalBytes.store(0);
                    LayoutControls(ctx);
                    InvalidateRect(hWnd, nullptr, FALSE);
                    ctx->downloadThread = std::thread(DownloadThreadProc, ctx);
                } else {
                    ctx->isDialogActive = false;
                    DestroyWindow(hWnd);
                }
                return 0;
            }
            case IDC_BTN_ACTION_SECONDARY: {
                std::wstring targetUrl;
                {
                    std::lock_guard<std::mutex> lk(ctx->mtx);
                    targetUrl = ctx->releaseInfo.htmlUrl.empty() ? GITHUB_RELEASES_URL : ctx->releaseInfo.htmlUrl;
                }
                ShellExecuteW(nullptr, L"open", targetUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                return 0;
            }
            case IDC_BTN_ACTION_CANCEL:
            case IDCANCEL: {
                if (ctx->state == UpdateState::Downloading || ctx->state == UpdateState::Checking) {
                    ctx->cancelToken.store(true);
                    if (ctx->state == UpdateState::Downloading) {
                        ctx->state = UpdateState::UpdateAvailable;
                        LayoutControls(ctx);
                        InvalidateRect(hWnd, nullptr, FALSE);
                        return 0;
                    }
                }
                ctx->isDialogActive = false;
                DestroyWindow(hWnd);
                return 0;
            }
            }
            break;
        }

        case WM_APP_CHECK_FINISHED: {
            ReleaseInfo snap;
            {
                std::lock_guard<std::mutex> lk(ctx->mtx);
                snap = ctx->releaseInfo;
            }
            if (!snap.checkSucceeded) {
                ctx->state = UpdateState::Error;
            } else if (snap.isUpdateAvailable) {
                ctx->state = UpdateState::UpdateAvailable;
            } else {
                ctx->state = UpdateState::UpToDate;
            }
            LayoutControls(ctx);
            InvalidateRect(hWnd, nullptr, FALSE);
            return 0;
        }

        case WM_APP_DOWNLOAD_PROGRESS: {
            InvalidateRect(hWnd, nullptr, FALSE);
            return 0;
        }

        case WM_APP_DOWNLOAD_FINISHED: {
            BOOL ok = (BOOL)wParam;
            if (ctx->cancelToken.load()) return 0;

            if (ok) {
                ctx->state = UpdateState::Restarting;
                LayoutControls(ctx);
                InvalidateRect(hWnd, nullptr, FALSE);
                UpdateWindow(hWnd);

                if (ctx->isSetupInstall) {
                    std::wstring setupPath;
                    {
                        std::lock_guard<std::mutex> lk(ctx->mtx);
                        setupPath = ctx->downloadedSetupPath;
                    }
                    HINSTANCE res = ShellExecuteW(NULL, L"open", setupPath.c_str(), NULL, NULL, SW_SHOWNORMAL);
                    if ((INT_PTR)res > 32) {
                        ExitProcess(0);
                    }
                    {
                        std::lock_guard<std::mutex> lk(ctx->mtx);
                        ctx->releaseInfo.errorMessage = L"Failed to launch downloaded installer.";
                    }
                    ctx->state = UpdateState::Error;
                    LayoutControls(ctx);
                    InvalidateRect(hWnd, nullptr, FALSE);
                    return 0;
                }

                wchar_t szExePath[MAX_PATH] = { 0 };
                GetModuleFileNameW(NULL, szExePath, MAX_PATH);

                wchar_t szDirPath[MAX_PATH] = { 0 };
                wcscpy_s(szDirPath, szExePath);
                PathRemoveFileSpecW(szDirPath);

                wchar_t szNewExePath[MAX_PATH] = { 0 };
                wcscpy_s(szNewExePath, szDirPath);
                PathAppendW(szNewExePath, L"VMP.new.exe");

                wchar_t szOldExePath[MAX_PATH] = { 0 };
                wcscpy_s(szOldExePath, szDirPath);
                PathAppendW(szOldExePath, L"VMP.old.exe");

                DeleteFileW(szOldExePath);

                bool replaced = false;
                if (MoveFileExW(szExePath, szOldExePath, MOVEFILE_REPLACE_EXISTING)) {
                    if (MoveFileExW(szNewExePath, szExePath, MOVEFILE_REPLACE_EXISTING)) {
                        replaced = true;
                    } else {
                        MoveFileW(szOldExePath, szExePath);
                    }
                }

                if (replaced) {
                    STARTUPINFOW si = { sizeof(si) };
                    PROCESS_INFORMATION pi = { 0 };
                    if (CreateProcessW(szExePath, NULL, NULL, NULL, FALSE, 0, NULL, szDirPath, &si, &pi)) {
                        CloseHandle(pi.hProcess);
                        CloseHandle(pi.hThread);
                        ExitProcess(0);
                    }
                }

                {
                    std::lock_guard<std::mutex> lk(ctx->mtx);
                    ctx->releaseInfo.errorMessage = L"Failed to replace and restart VMP.exe.";
                }
                ctx->state = UpdateState::Error;
                LayoutControls(ctx);
                InvalidateRect(hWnd, nullptr, FALSE);
            } else {
                {
                    std::lock_guard<std::mutex> lk(ctx->mtx);
                    if (!ctx->downloadError.empty()) {
                        ctx->releaseInfo.errorMessage = ctx->downloadError;
                        ctx->downloadError.clear();
                    }
                }
                ctx->state = UpdateState::Error;
                LayoutControls(ctx);
                InvalidateRect(hWnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hWnd, &ps);
            if (!ctx) {
                EndPaint(hWnd, &ps);
                return 0;
            }

            RECT rcClient;
            GetClientRect(hWnd, &rcClient);
            int width = rcClient.right;
            int height = rcClient.bottom;

            HDC memDC = CreateCompatibleDC(hdc);
            HBITMAP memBmp = CreateCompatibleBitmap(hdc, width, height);
            HBITMAP oldBmp = (HBITMAP)SelectObject(memDC, memBmp);

            FillRect(memDC, &rcClient, ctx->hBrushBg);

            UINT dpi = GetDlgDpi(hWnd);
            int margin = ScaleDpi(20, dpi);
            int iconSize = ScaleDpi(36, dpi);

            HICON hIcon = (HICON)LoadImageW(GetModuleHandle(nullptr), MAKEINTRESOURCEW(IDI_VMP_APP_ICON), IMAGE_ICON,
                                            iconSize, iconSize, LR_DEFAULTCOLOR);
            if (hIcon) {
                DrawIconEx(memDC, margin, margin, hIcon, iconSize, iconSize, 0, nullptr, DI_NORMAL);
                DestroyIcon(hIcon);
            }

            SetBkMode(memDC, TRANSPARENT);

            std::wstring titleText;
            switch (ctx->state) {
            case UpdateState::Checking:        titleText = L"Checking for Updates..."; break;
            case UpdateState::UpToDate:        titleText = L"You're Up to Date!"; break;
            case UpdateState::UpdateAvailable: titleText = L"New Version Available!"; break;
            case UpdateState::Downloading:     titleText = L"Downloading Update..."; break;
            case UpdateState::Restarting:      titleText = ctx->isSetupInstall ? L"Launching Installer..." : L"Restarting VMP..."; break;
            case UpdateState::Error:           titleText = L"Update Check Failed"; break;
            }

            RECT rcTitle = { margin + iconSize + ScaleDpi(14, dpi), margin, width - margin, margin + ScaleDpi(24, dpi) };
            HFONT hOldFont = (HFONT)SelectObject(memDC, ctx->hFontTitle);
            SetTextColor(memDC, RGB(255, 255, 255));
            DrawTextW(memDC, titleText.c_str(), -1, &rcTitle, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

            RECT rcSub = { rcTitle.left, rcTitle.bottom + ScaleDpi(2, dpi), width - margin, rcTitle.bottom + ScaleDpi(20, dpi) };
            SelectObject(memDC, ctx->hFontSmall);
            SetTextColor(memDC, CLR_TEXT_MUTED);
            DrawTextW(memDC, L"hamzabellouch/vmp on GitHub", -1, &rcSub, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

            int cardTop = margin + iconSize + ScaleDpi(16, dpi);
            int cardBottom = height - margin - ScaleDpi(48, dpi);
            RECT rcCard = { margin, cardTop, width - margin, cardBottom };

            Gdiplus::Graphics g(memDC);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

            float cx = (float)rcCard.left;
            float cy = (float)rcCard.top;
            float cw = (float)(rcCard.right - rcCard.left);
            float ch = (float)(rcCard.bottom - rcCard.top);
            float cr = (float)ScaleDpi(8, dpi);

            Gdiplus::GraphicsPath cardPath;
            cardPath.AddArc(cx, cy, cr, cr, 180, 90);
            cardPath.AddArc(cx + cw - cr, cy, cr, cr, 270, 90);
            cardPath.AddArc(cx + cw - cr, cy + ch - cr, cr, cr, 0, 90);
            cardPath.AddArc(cx, cy + ch - cr, cr, cr, 90, 90);
            cardPath.CloseFigure();

            Gdiplus::SolidBrush cardBgBr(Gdiplus::Color(255, GetRValue(CLR_CARD_BG), GetGValue(CLR_CARD_BG), GetBValue(CLR_CARD_BG)));
            g.FillPath(&cardBgBr, &cardPath);

            Gdiplus::Pen cardPen(Gdiplus::Color(255, GetRValue(CLR_BORDER), GetGValue(CLR_BORDER), GetBValue(CLR_BORDER)), 1.0f);
            g.DrawPath(&cardPen, &cardPath);

            int padX = ScaleDpi(16, dpi);
            int padY = ScaleDpi(16, dpi);
            RECT rcCardText = { rcCard.left + padX, rcCard.top + padY, rcCard.right - padX, rcCard.bottom - padY };
            std::wstring curVer = GetCurrentVersionW();

            ReleaseInfo relSnap;
            {
                std::lock_guard<std::mutex> lk(ctx->mtx);
                relSnap = ctx->releaseInfo;
            }
            switch (ctx->state) {
            case UpdateState::Checking: {
                SelectObject(memDC, ctx->hFontBody);
                SetTextColor(memDC, CLR_TEXT_NORMAL);
                const wchar_t* msg = L"Connecting to GitHub Releases API to verify latest version...\nPlease wait a moment.";
                DrawTextW(memDC, msg, -1, &rcCardText, DT_LEFT | DT_TOP | DT_WORDBREAK);
                break;
            }
            case UpdateState::UpToDate: {
                std::wstring msg = L"VMP " + curVer + L" is currently the latest version.\n\n" +
                                   L"No new updates were found on GitHub. Your video player is up to date!";
                SelectObject(memDC, ctx->hFontBody);
                SetTextColor(memDC, CLR_TEXT_NORMAL);
                DrawTextW(memDC, msg.c_str(), -1, &rcCardText, DT_LEFT | DT_TOP | DT_WORDBREAK);
                break;
            }
            case UpdateState::UpdateAvailable: {
                std::wstring line1 = L"A new version (" + relSnap.tagName + L") is available!";
                RECT rcLine1 = { rcCardText.left, rcCardText.top, rcCardText.right, rcCardText.top + ScaleDpi(22, dpi) };
                SelectObject(memDC, ctx->hFontBold);
                SetTextColor(memDC, CLR_ACCENT);
                DrawTextW(memDC, line1.c_str(), -1, &rcLine1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

                std::wstring line2 = L"Installed Version: " + curVer +
                                     L"\nLatest Version: " + relSnap.tagName;
                if (!relSnap.assetName.empty()) {
                    line2 += L"\nPackage: " + relSnap.assetName;
                }
                RECT rcLine2 = { rcCardText.left, rcLine1.bottom + ScaleDpi(6, dpi), rcCardText.right, rcCardText.bottom };
                SelectObject(memDC, ctx->hFontBody);
                SetTextColor(memDC, CLR_TEXT_NORMAL);
                DrawTextW(memDC, line2.c_str(), -1, &rcLine2, DT_LEFT | DT_TOP | DT_WORDBREAK);
                break;
            }
            case UpdateState::Downloading: {
                RECT rcStatus = { rcCardText.left, rcCardText.top, rcCardText.right, rcCardText.top + ScaleDpi(20, dpi) };
                SelectObject(memDC, ctx->hFontBody);
                SetTextColor(memDC, CLR_TEXT_NORMAL);
                DrawTextW(memDC, L"Downloading update package from GitHub...", -1, &rcStatus, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

                int barY = rcStatus.bottom + ScaleDpi(12, dpi);
                int barH = ScaleDpi(14, dpi);
                RECT rcBar = { rcCardText.left, barY, rcCardText.right, barY + barH };

                Gdiplus::GraphicsPath barBgPath;
                float bx = (float)rcBar.left;
                float by = (float)rcBar.top;
                float bw = (float)(rcBar.right - rcBar.left);
                float bh = (float)(rcBar.bottom - rcBar.top);
                float brad = bh;
                barBgPath.AddArc(bx, by, brad, brad, 90, 180);
                barBgPath.AddArc(bx + bw - brad, by, brad, brad, 270, 180);
                barBgPath.CloseFigure();

                Gdiplus::SolidBrush barBgBr(Gdiplus::Color(255, GetRValue(CLR_BAR_BG), GetGValue(CLR_BAR_BG), GetBValue(CLR_BAR_BG)));
                g.FillPath(&barBgBr, &barBgPath);

                Gdiplus::Pen barPen(Gdiplus::Color(255, GetRValue(CLR_BORDER), GetGValue(CLR_BORDER), GetBValue(CLR_BORDER)), 1.0f);
                g.DrawPath(&barPen, &barBgPath);

                int pct = ctx->downloadPercent.load();
                if (pct > 0) {
                    float fillW = (bw * (float)pct) / 100.0f;
                    if (fillW < brad) fillW = brad;
                    if (fillW > bw) fillW = bw;

                    Gdiplus::GraphicsPath fillPath;
                    fillPath.AddArc(bx, by, brad, brad, 90, 180);
                    fillPath.AddArc(bx + fillW - brad, by, brad, brad, 270, 180);
                    fillPath.CloseFigure();

                    Gdiplus::SolidBrush fillBr(Gdiplus::Color(255, GetRValue(CLR_ACCENT), GetGValue(CLR_ACCENT), GetBValue(CLR_ACCENT)));
                    g.FillPath(&fillBr, &fillPath);
                }

                std::wstringstream ss;
                size_t totalB = ctx->totalBytes.load();
                size_t dlB = ctx->downloadedBytes.load();
                if (totalB > 0) {
                    double dlMB = (double)dlB / (1024.0 * 1024.0);
                    double totMB = (double)totalB / (1024.0 * 1024.0);
                    ss.precision(1);
                    ss << std::fixed << dlMB << L" MB / " << totMB << L" MB (" << pct << L"%)";
                } else {
                    ss << pct << L"%";
                }
                std::wstring pctStr = ss.str();
                RECT rcPct = { rcCardText.left, barY + barH + ScaleDpi(10, dpi), rcCardText.right, barY + barH + ScaleDpi(28, dpi) };
                SelectObject(memDC, ctx->hFontSmall);
                SetTextColor(memDC, CLR_TEXT_MUTED);
                DrawTextW(memDC, pctStr.c_str(), -1, &rcPct, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
                break;
            }
            case UpdateState::Restarting: {
                std::wstring msg = ctx->isSetupInstall
                    ? L"Update downloaded successfully!\n\nLaunching VMP Setup Installer..."
                    : L"Update downloaded successfully!\n\nVMP is replacing the executable and restarting automatically...";
                SelectObject(memDC, ctx->hFontBody);
                SetTextColor(memDC, CLR_TEXT_NORMAL);
                DrawTextW(memDC, msg.c_str(), -1, &rcCardText, DT_LEFT | DT_TOP | DT_WORDBREAK);
                break;
            }
            case UpdateState::Error: {
                std::wstring msg = L"Could not complete update check:\n\n" + relSnap.errorMessage +
                                   L"\n\nPlease visit the GitHub releases page directly to download the latest version.";
                SelectObject(memDC, ctx->hFontBody);
                SetTextColor(memDC, RGB(255, 120, 120));
                DrawTextW(memDC, msg.c_str(), -1, &rcCardText, DT_LEFT | DT_TOP | DT_WORDBREAK);
                break;
            }
            }

            SelectObject(memDC, hOldFont);
            BitBlt(hdc, 0, 0, width, height, memDC, 0, 0, SRCCOPY);

            SelectObject(memDC, oldBmp);
            DeleteObject(memBmp);
            DeleteDC(memDC);

            EndPaint(hWnd, &ps);
            return 0;
        }

        case WM_CLOSE: {
            if (ctx) {
                ctx->cancelToken.store(true);
                ctx->isDialogActive = false;
            }
            DestroyWindow(hWnd);
            return 0;
        }

        case WM_DESTROY: {
            if (ctx) {
                if (ctx->hBrushBg) DeleteObject(ctx->hBrushBg);
                if (ctx->hFontTitle) DeleteObject(ctx->hFontTitle);
                if (ctx->hFontSubtitle) DeleteObject(ctx->hFontSubtitle);
                if (ctx->hFontBody) DeleteObject(ctx->hFontBody);
                if (ctx->hFontBold) DeleteObject(ctx->hFontBold);
                if (ctx->hFontSmall) DeleteObject(ctx->hFontSmall);
            }
            return 0;
        }
        }
        return DefWindowProcW(hWnd, msg, wParam, lParam);
    }
} // namespace

void Updater::CheckForUpdates(HWND hWndParent) {
    struct GdiplusGuard {
        ULONG_PTR token = 0;
        bool ok = false;
        GdiplusGuard() {
            Gdiplus::GdiplusStartupInput input;
            ok = (Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok);
        }
        ~GdiplusGuard() {
            if (ok) Gdiplus::GdiplusShutdown(token);
        }
    } gdiplusGuard;

    const wchar_t* CLASS_NAME = L"VMPUpdateDlgClass";

    HBRUSH hBgBrush = CreateSolidBrush(CLR_BG);
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = UpdateWndProc;
    wc.hInstance = GetModuleHandle(nullptr);
    wc.lpszClassName = CLASS_NAME;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = hBgBrush;
    RegisterClassExW(&wc);

    UpdateContext ctx;
    ctx.isDialogActive = true;
    ctx.isSetupInstall = IsInstalledSetupMode();

    UINT screenDpi = GetDlgDpi(hWndParent);
    int dlgWidth = ScaleDpi(520, screenDpi);
    int dlgHeight = ScaleDpi(325, screenDpi);

    int posX = 100, posY = 100;
    if (hWndParent) {
        RECT rcParent;
        GetWindowRect(hWndParent, &rcParent);
        posX = rcParent.left + (rcParent.right - rcParent.left - dlgWidth) / 2;
        posY = rcParent.top + (rcParent.bottom - rcParent.top - dlgHeight) / 2;
        if (posX < 0) posX = 100;
        if (posY < 0) posY = 100;
        EnableWindow(hWndParent, FALSE);
    }

    HWND hWndDlg = CreateWindowExW(
        0,
        CLASS_NAME,
        L"VMP - Check for Updates",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        posX, posY, dlgWidth, dlgHeight,
        hWndParent, nullptr, GetModuleHandle(nullptr), &ctx
    );

    if (hWndDlg) {
        MSG msg;
        while (ctx.isDialogActive && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (!IsDialogMessage(hWndDlg, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (!IsWindow(hWndDlg)) {
                break;
            }
        }
    }

    ctx.cancelToken.store(true);
    if (ctx.checkThread.joinable()) ctx.checkThread.join();
    if (ctx.downloadThread.joinable()) ctx.downloadThread.join();

    if (hWndParent) {
        EnableWindow(hWndParent, TRUE);
        SetActiveWindow(hWndParent);
    }
    UnregisterClassW(CLASS_NAME, GetModuleHandle(nullptr));
    if (hBgBrush) DeleteObject(hBgBrush);
}

void Updater::CleanupOldExecutable() {
    wchar_t szExePath[MAX_PATH] = { 0 };
    if (!GetModuleFileNameW(NULL, szExePath, MAX_PATH)) return;

    PathRemoveFileSpecW(szExePath);
    PathAppendW(szExePath, L"VMP.old.exe");

    if (GetFileAttributesW(szExePath) == INVALID_FILE_ATTRIBUTES) return;

    for (int attempt = 0; attempt < 10; ++attempt) {
        if (DeleteFileW(szExePath)) break;
        Sleep(100);
    }
}

void Updater::OpenReleasesPage() {
    ShellExecuteW(nullptr, L"open", GITHUB_RELEASES_URL, nullptr, nullptr, SW_SHOWNORMAL);
}

#else

#include <atomic>
#include <climits>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

#ifndef VMP_VERSION_STRING
#define VMP_VERSION_STRING "v0.1.2-beta"
#endif

namespace {

    std::atomic<bool> g_posix_update_running{false};

    bool has_command(const std::string& cmd) {
        return vmp_update::run_exec({ "which", cmd }) == 0;
    }

    std::string get_self_exe_path() {
#ifdef __APPLE__
        uint32_t size = 0;
        _NSGetExecutablePath(nullptr, &size);
        if (size == 0) return "";
        std::string buf(size, '\0');
        if (_NSGetExecutablePath(&buf[0], &size) != 0) return "";
        std::error_code ec;
        auto canon = std::filesystem::canonical(buf.c_str(), ec);
        return ec ? std::string(buf.c_str()) : canon.string();
#else
        char buf[PATH_MAX];
        ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
        if (n <= 0 || n >= static_cast<ssize_t>(sizeof(buf) - 1)) return "";
        buf[n] = '\0';
        return std::string(buf);
#endif
    }

#ifdef __APPLE__
    std::string escape_applescript_str(const std::string& s) {
        std::string out;
        out.reserve(s.size());
        for (char c : s) {
            if (c == '\\' || c == '"') out.push_back('\\');
            out.push_back(c);
        }
        return out;
    }
#endif

    void show_info_dialog(const std::string& title, const std::string& message) {
        std::cout << "[VMP Updater] " << title << ": " << message << std::endl;
#ifdef __APPLE__
        std::string script = "display dialog \"" + escape_applescript_str(message) +
                             "\" with title \"" + escape_applescript_str(title) +
                             "\" buttons {\"OK\"} default button \"OK\"";
        (void)vmp_update::run_exec({ "osascript", "-e", script });
#else
        if (has_command("zenity")) {
            (void)vmp_update::run_exec({ "zenity", "--info", "--title=" + title, "--text=" + message, "--no-markup" });
        } else if (has_command("kdialog")) {
            (void)vmp_update::run_exec({ "kdialog", "--title", title, "--msgbox", message });
        }
#endif
    }

    // Returns: 1 = Update now, 2 = Open GitHub Releases, 0 = Cancel/Later
    int show_update_prompt(const std::string& title, const std::string& message, const std::string& primary_label) {
        std::cout << "[VMP Updater] " << title << ": " << message << std::endl;
#ifdef __APPLE__
        std::string out;
        std::string script = "button returned of (display dialog \"" + escape_applescript_str(message) +
                             "\" with title \"" + escape_applescript_str(title) +
                             "\" buttons {\"Later\", \"Go to GitHub\", \"" + escape_applescript_str(primary_label) +
                             "\"} default button \"" + escape_applescript_str(primary_label) + "\")";
        int rc = vmp_update::run_exec({ "osascript", "-e", script }, &out);
        if (rc != 0) return 0;
        if (out.find(primary_label) != std::string::npos) return 1;
        if (out.find("Go to GitHub") != std::string::npos) return 2;
        return 0;
#else
        if (has_command("zenity")) {
            std::string out;
            int rc = vmp_update::run_exec({
                "zenity", "--question",
                "--title=" + title,
                "--text=" + message,
                "--no-markup",
                "--ok-label=" + primary_label,
                "--cancel-label=Later",
                "--extra-button=Go to GitHub"
            }, &out);
            if (rc == 0) return 1;
            if (out.find("Go to GitHub") != std::string::npos) return 2;
            return 0;
        }
        if (has_command("kdialog")) {
            int rc = vmp_update::run_exec({
                "kdialog", "--title", title,
                "--yesnocancel", message,
                "--yes-label", primary_label,
                "--no-label", "Go to GitHub",
                "--cancel-label", "Later"
            });
            if (rc == 0) return 1;
            if (rc == 1) return 2;
            return 0;
        }
        // Headless fallback: open Releases page
        return 2;
#endif
    }

    bool fetch_url_to_string(const std::string& url, std::string& out) {
        if (!vmp_update::is_trusted_github_url(url)) return false;
        int rc = vmp_update::run_exec({
            "curl", "-fsSL", "--proto", "=https", "--proto-redir", "=https", "--max-time", "12",
            "-H", "Accept: application/vnd.github+json",
            "-H", "User-Agent: VMP-Updater/1.0",
            url
        }, &out);
        return rc == 0 && !out.empty();
    }

    bool download_url_to_file(const std::string& url, const std::string& dest_path) {
        if (!vmp_update::is_trusted_github_url(url)) return false;
        int rc = vmp_update::run_exec({
            "curl", "-fsSL", "--proto", "=https", "--proto-redir", "=https", "--max-time", "180",
            "-H", "User-Agent: VMP-Updater/1.0",
            "-o", dest_path,
            url
        });
        return rc == 0;
    }

    bool verify_deb_magic(const std::string& path) {
        std::ifstream ifs(path, std::ios::binary | std::ios::ate);
        if (!ifs.is_open()) return false;
        if (ifs.tellg() < 1024) return false;
        ifs.seekg(0, std::ios::beg);
        char hdr[8] = { 0 };
        ifs.read(hdr, 8);
        return ifs.gcount() == 8 && std::string(hdr, 8) == "!<arch>\n";
    }

    std::string find_file_recursive(const std::filesystem::path& root, const std::string& filename) {
        std::error_code ec;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root, ec)) {
            if (ec) break;
            if (entry.is_regular_file(ec) && entry.path().filename() == filename) {
                return entry.path().string();
            }
        }
        return "";
    }

#ifdef __APPLE__
    std::string get_macos_app_bundle_path(const std::string& exe_path) {
        // Expect .../VMP.app/Contents/MacOS/VMP
        std::filesystem::path p(exe_path);
        std::filesystem::path macos_dir = p.parent_path();
        std::filesystem::path contents_dir = macos_dir.parent_path();
        std::filesystem::path app_dir = contents_dir.parent_path();
        if (macos_dir.filename() == "MacOS" && contents_dir.filename() == "Contents" && app_dir.extension() == ".app") {
            return app_dir.string();
        }
        return "";
    }

    bool verify_macos_package(const std::string& path, bool is_pkg) {
        std::ifstream ifs(path, std::ios::binary | std::ios::ate);
        if (!ifs.is_open()) return false;
        std::streamsize sz = ifs.tellg();
        if (sz < 1024) return false;
        if (is_pkg) {
            ifs.seekg(0, std::ios::beg);
            char hdr[4] = { 0 };
            ifs.read(hdr, 4);
            return ifs.gcount() == 4 && hdr[0] == 'x' && hdr[1] == 'a' && hdr[2] == 'r' && hdr[3] == '!';
        }
        // UDZO/standard macOS .dmg ends with a 512-byte koly trailer
        ifs.seekg(sz - 512, std::ios::beg);
        char sig[4] = { 0 };
        ifs.read(sig, 4);
        return ifs.gcount() == 4 && sig[0] == 'k' && sig[1] == 'o' && sig[2] == 'l' && sig[3] == 'y';
    }

    std::string find_app_bundle_recursive(const std::filesystem::path& root, const std::string& app_name) {
        std::error_code ec;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root, ec)) {
            if (ec) break;
            if (entry.is_directory(ec) && entry.path().filename() == app_name) {
                return entry.path().string();
            }
        }
        return "";
    }
#endif

    void run_posix_update_flow() {
        struct Guard {
            ~Guard() { g_posix_update_running.store(false); }
        } guard;

        if (!has_command("curl")) {
            show_info_dialog("VMP - Check for Updates",
                             "curl is required to check for updates automatically.\nOpening GitHub Releases instead.");
            Updater::OpenReleasesPage();
            return;
        }

        std::string json;
        if (!fetch_url_to_string(vmp_update::GITHUB_RELEASES_API, json)) {
            show_info_dialog("VMP - Update Check Failed",
                             "Unable to reach GitHub Releases API.\nPlease check your internet connection.");
            return;
        }

        vmp_update::UpdateRelease latest;
        if (!vmp_update::pick_latest_release(json, latest)) {
            show_info_dialog("VMP - Check for Updates", "You are up to date!");
            return;
        }

        vmp_update::SemVer remote_ver = vmp_update::parse_semver(latest.tag_name);
        vmp_update::SemVer local_ver = vmp_update::parse_semver(VMP_VERSION_STRING);
        if (!vmp_update::is_remote_newer(remote_ver, local_ver)) {
            show_info_dialog("VMP - Up to Date",
                             std::string("VMP ") + VMP_VERSION_STRING + " is currently the latest version.");
            return;
        }

        std::string releases_url = latest.html_url.empty() ? vmp_update::GITHUB_RELEASES_URL : latest.html_url;
        std::string exe_path = get_self_exe_path();
        std::error_code ec;

#ifdef __APPLE__
        std::string app_bundle = get_macos_app_bundle_path(exe_path);
        bool is_portable = !app_bundle.empty() &&
                           std::filesystem::exists(std::filesystem::path(app_bundle) / "Contents" / "MacOS" / "config.ini", ec);

        std::string asset_name, asset_url;
        for (const auto& a : latest.assets) {
            if (!vmp_update::is_trusted_github_url(a.download_url)) continue;
            if (is_portable && vmp_update::contains_ci(a.name, "macos") &&
                vmp_update::contains_ci(a.name, "portable") && vmp_update::ends_with_ci(a.name, ".dmg")) {
                asset_name = a.name;
                asset_url = a.download_url;
                break;
            }
            if (!is_portable && vmp_update::contains_ci(a.name, "macos") &&
                vmp_update::contains_ci(a.name, "setup") && vmp_update::ends_with_ci(a.name, ".pkg")) {
                asset_name = a.name;
                asset_url = a.download_url;
                break;
            }
        }
        // Fallback for older release naming (macOS-Portable.zip / macOS-<arch>.dmg)
        if (asset_url.empty()) {
            for (const auto& a : latest.assets) {
                if (!vmp_update::is_trusted_github_url(a.download_url)) continue;
                if (is_portable && vmp_update::contains_ci(a.name, "macos") &&
                    vmp_update::contains_ci(a.name, "portable") && vmp_update::ends_with_ci(a.name, ".zip")) {
                    asset_name = a.name;
                    asset_url = a.download_url;
                    break;
                }
                if (!is_portable && vmp_update::contains_ci(a.name, "macos") &&
                    vmp_update::ends_with_ci(a.name, ".dmg") && !vmp_update::contains_ci(a.name, "portable")) {
                    asset_name = a.name;
                    asset_url = a.download_url;
                    break;
                }
            }
        }

        if (asset_url.empty()) {
            int choice = show_update_prompt("VMP - Update Available",
                                            "New version " + latest.tag_name + " is available (installed: " + VMP_VERSION_STRING + ").",
                                            "Open Releases");
            if (choice != 0) Updater::OpenReleasesPage();
            return;
        }

        bool is_zip = vmp_update::ends_with_ci(asset_name, ".zip");
        bool is_pkg = vmp_update::ends_with_ci(asset_name, ".pkg");
        std::string action_label = is_zip ? "Update In-Place" : (is_pkg ? "Download Installer" : "Download DMG");
        std::string prompt = "New version " + latest.tag_name + " is available!\n"
                             "Installed: " + std::string(VMP_VERSION_STRING) + "\n"
                             "Package: " + asset_name;
        int choice = show_update_prompt("VMP - Update Available", prompt, action_label);
        if (choice == 2) {
            vmp_update::spawn_detached({ "open", releases_url });
            return;
        }
        if (choice != 1) return;

        if (is_portable && is_zip) {
            std::string tmp_dir = vmp_update::make_temp_dir();
            if (tmp_dir.empty()) {
                show_info_dialog("VMP - Update Failed", "Failed to create temporary directory.");
                return;
            }
            std::string zip_path = tmp_dir + "/" + asset_name;
            bool ok = download_url_to_file(asset_url, zip_path) &&
                      vmp_update::verify_archive_magic(zip_path, true) &&
                      vmp_update::run_exec({ "unzip", "-q", zip_path, "-d", tmp_dir + "/extract" }) == 0;
            std::string new_app = ok ? find_app_bundle_recursive(tmp_dir + "/extract", "VMP.app") : "";
            std::string new_bin = new_app.empty() ? "" : (new_app + "/Contents/MacOS/VMP");
            if (new_bin.empty() || !vmp_update::verify_executable_magic(new_bin)) {
                std::filesystem::remove_all(tmp_dir, ec);
                show_info_dialog("VMP - Update Failed", "Downloaded macOS portable package failed verification.");
                return;
            }

            std::string old_app = app_bundle + ".old";
            std::filesystem::remove_all(old_app, ec);
            ec.clear();
            std::filesystem::rename(app_bundle, old_app, ec);
            if (ec) {
                std::filesystem::remove_all(tmp_dir, ec);
                show_info_dialog("VMP - Update Failed", "Could not replace VMP.app (check folder permissions).");
                return;
            }
            std::filesystem::rename(new_app, app_bundle, ec);
            if (ec) {
                // Fallback copy across filesystems (e.g. /tmp -> /Volumes or user folder)
                ec.clear();
                std::filesystem::copy(new_app, app_bundle,
                                      std::filesystem::copy_options::recursive | std::filesystem::copy_options::copy_symlinks, ec);
            }
            if (ec) {
                std::error_code rec;
                std::filesystem::rename(old_app, app_bundle, rec);
                std::filesystem::remove_all(tmp_dir, rec);
                show_info_dialog("VMP - Update Failed", "Failed to install the new VMP.app bundle.");
                return;
            }
            chmod((app_bundle + "/Contents/MacOS/VMP").c_str(), 0755);
            std::filesystem::remove_all(tmp_dir, ec);
            vmp_update::spawn_detached({ "open", "-n", app_bundle });
            std::fflush(nullptr);
            _exit(0);
        } else {
            const char* home = std::getenv("HOME");
            std::string dl_dir = (home && *home) ? (std::string(home) + "/Downloads") : "/tmp";
            std::filesystem::create_directories(dl_dir, ec);
            std::string dl_path = dl_dir + "/" + asset_name;
            if (!download_url_to_file(asset_url, dl_path) || !verify_macos_package(dl_path, is_pkg)) {
                std::filesystem::remove(dl_path, ec);
                show_info_dialog("VMP - Update Failed", "Downloaded " + asset_name + " failed verification.");
                return;
            }
            vmp_update::spawn_detached({ "open", dl_path });
            std::string msg = is_pkg
                ? ("Opened " + asset_name + ".\nFollow the installer steps to update VMP in /Applications.")
                : ("Opened " + asset_name + ".\nDrag VMP.app to replace the current version.");
            show_info_dialog("VMP - Update Downloaded", msg);
        }
#else
        // Linux: detect AppImage, .deb install, or .tar.gz / user binary install
        const char* appimage_env = std::getenv("APPIMAGE");
        bool is_appimage = (appimage_env && *appimage_env);
        std::string dpkg_status;
        bool is_deb = !is_appimage && exe_path.rfind("/usr/bin/", 0) == 0 &&
                      vmp_update::run_exec({ "dpkg-query", "-W", "-f=${Status}", "vmp" }, &dpkg_status) == 0 &&
                      dpkg_status.find("install ok installed") != std::string::npos;

        std::string asset_name, asset_url;
        for (const auto& a : latest.assets) {
            if (!vmp_update::is_trusted_github_url(a.download_url)) continue;
            if (is_appimage && vmp_update::contains_ci(a.name, "linux") && vmp_update::ends_with_ci(a.name, ".appimage")) {
                asset_name = a.name; asset_url = a.download_url; break;
            }
            if (is_deb && vmp_update::contains_ci(a.name, "linux") && vmp_update::ends_with_ci(a.name, ".deb")) {
                asset_name = a.name; asset_url = a.download_url; break;
            }
            if (!is_appimage && !is_deb && vmp_update::contains_ci(a.name, "linux") && vmp_update::ends_with_ci(a.name, ".tar.gz")) {
                asset_name = a.name; asset_url = a.download_url; break;
            }
        }

        if (asset_url.empty()) {
            int choice = show_update_prompt("VMP - Update Available",
                                            "New version " + latest.tag_name + " is available (installed: " + VMP_VERSION_STRING + ").",
                                            "Open Releases");
            if (choice != 0) Updater::OpenReleasesPage();
            return;
        }

        std::string action_label = is_deb ? "Install Update" : "Update In-Place";
        std::string prompt = "New version " + latest.tag_name + " is available!\n"
                             "Installed: " + std::string(VMP_VERSION_STRING) + "\n"
                             "Package: " + asset_name;
        int choice = show_update_prompt("VMP - Update Available", prompt, action_label);
        if (choice == 2) {
            vmp_update::spawn_detached({ "xdg-open", releases_url });
            return;
        }
        if (choice != 1) return;

        if (is_appimage) {
            std::string appimage_path = appimage_env;
            std::string tmp_path = appimage_path + ".download.tmp";
            if (!download_url_to_file(asset_url, tmp_path) || !vmp_update::verify_executable_magic(tmp_path)) {
                std::filesystem::remove(tmp_path, ec);
                show_info_dialog("VMP - Update Failed", "Downloaded AppImage failed verification.");
                return;
            }
            chmod(tmp_path.c_str(), 0755);
            std::filesystem::rename(tmp_path, appimage_path, ec);
            if (ec) {
                std::filesystem::remove(tmp_path, ec);
                show_info_dialog("VMP - Update Failed", "Could not replace AppImage (check folder write permissions).");
                return;
            }
            vmp_update::spawn_detached({ appimage_path }, true);
            std::fflush(nullptr);
            _exit(0);
        } else if (is_deb) {
            std::string tmp_dir = vmp_update::make_temp_dir();
            if (tmp_dir.empty()) {
                show_info_dialog("VMP - Update Failed", "Failed to create temporary directory.");
                return;
            }
            std::string deb_path = tmp_dir + "/" + asset_name;
            if (!download_url_to_file(asset_url, deb_path) || !verify_deb_magic(deb_path)) {
                std::filesystem::remove_all(tmp_dir, ec);
                show_info_dialog("VMP - Update Failed", "Downloaded .deb package failed verification.");
                return;
            }
            if (has_command("pkexec") && has_command("apt")) {
                int rc = vmp_update::run_exec({ "pkexec", "apt", "install", "-y", deb_path });
                std::filesystem::remove_all(tmp_dir, ec);
                if (rc == 0) {
                    show_info_dialog("VMP - Update Complete",
                                     "VMP has been updated to " + latest.tag_name + ".\nPlease restart VMP.");
                } else {
                    show_info_dialog("VMP - Update Cancelled",
                                     "Package installation did not complete. You can also download the update from GitHub Releases.");
                }
            } else {
                show_info_dialog("VMP - Update Downloaded",
                                 "Install with:\nsudo apt install -y " + deb_path);
            }
        } else {
            // Portable / ~/.local/bin/VMP install via .tar.gz
            std::string tmp_dir = vmp_update::make_temp_dir();
            if (tmp_dir.empty()) {
                show_info_dialog("VMP - Update Failed", "Failed to create temporary directory.");
                return;
            }
            std::string tar_path = tmp_dir + "/" + asset_name;
            bool ok = download_url_to_file(asset_url, tar_path) &&
                      vmp_update::verify_archive_magic(tar_path, false) &&
                      vmp_update::run_exec({ "tar", "-xzf", tar_path, "-C", tmp_dir }) == 0;
            std::string new_bin = ok ? find_file_recursive(tmp_dir, "VMP") : "";
            if (new_bin.empty() || !vmp_update::verify_executable_magic(new_bin)) {
                std::filesystem::remove_all(tmp_dir, ec);
                show_info_dialog("VMP - Update Failed", "Downloaded Linux archive failed verification.");
                return;
            }
            std::filesystem::path target_bin(exe_path);
            std::filesystem::path staged_bin = target_bin.parent_path() / "VMP.new";
            std::filesystem::copy_file(new_bin, staged_bin, std::filesystem::copy_options::overwrite_existing, ec);
            if (ec) {
                std::filesystem::remove_all(tmp_dir, ec);
                show_info_dialog("VMP - Update Failed",
                                 "Target directory is not writable. Download from GitHub Releases or run install.sh.");
                return;
            }
            chmod(staged_bin.c_str(), 0755);
            std::filesystem::rename(staged_bin, target_bin, ec);
            if (ec) {
                std::filesystem::remove(staged_bin, ec);
                std::filesystem::remove_all(tmp_dir, ec);
                show_info_dialog("VMP - Update Failed", "Failed to replace VMP executable.");
                return;
            }
            // Refresh helper script if bundled in the release archive
            std::string new_yt = find_file_recursive(tmp_dir, "vmp_yt_resolve.py");
            if (!new_yt.empty()) {
                const char* home = std::getenv("HOME");
                if (home && *home) {
                    std::filesystem::path share_dir = std::filesystem::path(home) / ".local" / "share" / "vmp";
                    if (std::filesystem::exists(share_dir, ec) && !ec) {
                        std::filesystem::path dst = share_dir / "vmp_yt_resolve.py";
                        std::filesystem::copy_file(new_yt, dst, std::filesystem::copy_options::overwrite_existing, ec);
                        chmod(dst.c_str(), 0755);
                    }
                    ec.clear();
                    std::filesystem::path bin_yt = std::filesystem::path(home) / ".local" / "bin" / "vmp_yt_resolve.py";
                    if (std::filesystem::exists(bin_yt, ec) && !ec) {
                        std::filesystem::copy_file(new_yt, bin_yt, std::filesystem::copy_options::overwrite_existing, ec);
                        chmod(bin_yt.c_str(), 0755);
                    }
                }
            }
            std::filesystem::remove_all(tmp_dir, ec);
            vmp_update::spawn_detached({ exe_path });
            std::fflush(nullptr);
            _exit(0);
        }
#endif
    }

} // namespace

void Updater::CheckForUpdates() {
    bool expected = false;
    if (!g_posix_update_running.compare_exchange_strong(expected, true)) {
        return;
    }
    std::thread(run_posix_update_flow).detach();
}

void Updater::CleanupOldExecutable() {
#ifdef __APPLE__
    std::string exe_path = get_self_exe_path();
    std::string app_bundle = get_macos_app_bundle_path(exe_path);
    if (!app_bundle.empty()) {
        std::error_code ec;
        std::filesystem::remove_all(app_bundle + ".old", ec);
    }
#endif
}

void Updater::OpenReleasesPage() {
#ifdef __APPLE__
    vmp_update::spawn_detached({ "open", vmp_update::GITHUB_RELEASES_URL });
#else
    vmp_update::spawn_detached({ "xdg-open", vmp_update::GITHUB_RELEASES_URL });
#endif
}

#endif

const char* Updater::GetRepoUrl() {
    return "https://github.com/hamzabellouch/vmp";
}

const char* Updater::GetReleasesUrl() {
    return "https://github.com/hamzabellouch/vmp/releases";
}
