#pragma once

#include <windows.h>
#include <string>
#include <vector>
#include <functional>
#include <atomic>

namespace PassBk
{
    // Manages password wordlists. Wordlists are NEVER bundled in the Setup;
    // they are downloaded on demand from public servers:
    //   Cyclone  - https://download.weakpass.com (ZipRipper default, ~667MB)
    //   RockYou  - https://github.com/brannondorsey/naive-hashcat (~133MB)
    class WordlistManager
    {
    public:
        using ProgressCallback = std::function<void(uint64_t downloaded, uint64_t total)>;

        static const wchar_t* kCycloneUrl;
        static const wchar_t* kRockYouUrl;

        static std::wstring GetWordlistDir();
        static std::wstring GetCyclonePath();   // Wordlists\cyclone_hk.txt
        static std::wstring GetRockYouPath();   // Wordlists\rockyou.txt
        static bool IsCycloneDownloaded();
        static bool IsRockYouDownloaded();

        static bool DownloadCyclone(const ProgressCallback& onProgress,
            std::wstring& outError, const std::atomic<bool>* cancel = nullptr);
        static bool DownloadRockYou(const ProgressCallback& onProgress,
            std::wstring& outError, const std::atomic<bool>* cancel = nullptr);

        // All usable .txt wordlists: Wordlists\*.txt + JtR built-in password.lst
        static std::vector<std::wstring> ListWordlists();
    };
}
