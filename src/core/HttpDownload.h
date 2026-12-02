#pragma once

#include <windows.h>
#include <string>
#include <functional>
#include <atomic>

namespace PassBk
{
    // Simple WinHTTP file downloader with progress reporting.
    // Follows HTTP->HTTPS redirects (GitHub release URLs redirect to
    // release-assets.githubusercontent.com).
    class HttpDownload
    {
    public:
        using ProgressCallback = std::function<void(uint64_t downloaded, uint64_t total)>;

        // Downloads url to destPath. Returns false on failure (outError set).
        // total is 0 when the server does not send Content-Length.
        static bool Download(
            const std::wstring& url,
            const std::wstring& destPath,
            const ProgressCallback& onProgress,
            std::wstring& outError,
            const std::atomic<bool>* cancel = nullptr);

        // Downloads url into memory (for small API responses, e.g. GitHub).
        static bool DownloadToString(
            const std::wstring& url,
            std::string& outBody,
            std::wstring& outError);
    };
}
