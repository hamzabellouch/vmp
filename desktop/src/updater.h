#pragma once

#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

class Updater {
public:
#ifdef _WIN32
    // Check for updates asynchronously and display the Midnight Navy dark update dialog
    static void CheckForUpdates(HWND hWndParent);
#else
    // Check for updates asynchronously using curl and native OS dialogs (Linux/macOS)
    static void CheckForUpdates();
#endif

    // Remove leftover old executable/bundle from a previous in-place portable update
    static void CleanupOldExecutable();

    // Open the GitHub Releases page in the user's default browser
    static void OpenReleasesPage();

    static const char* GetRepoUrl();
    static const char* GetReleasesUrl();
};
