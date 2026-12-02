#include "WordlistManager.h"

#include <shlobj.h>
#include <fstream>
#include "HttpDownload.h"
#include "SevenZipHelper.h"
#include "JohnCracker.h"

namespace PassBk
{
    const wchar_t* WordlistManager::kCycloneUrl =
        L"https://download.weakpass.com/wordlists/1928/cyclone_hk.txt.7z";
    const wchar_t* WordlistManager::kRockYouUrl =
        L"https://github.com/brannondorsey/naive-hashcat/releases/download/data/rockyou.txt";

    namespace
    {
        bool FileExists(const std::wstring& path)
        {
            DWORD attr = GetFileAttributesW(path.c_str());
            return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
        }

        bool EnsureDir(const std::wstring& dir)
        {
            if (GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
            // Create parents one level at a time (%LOCALAPPDATA%\PassBk\Wordlists).
            size_t pos = dir.find(L'\\', 3);
            while (pos != std::wstring::npos)
            {
                CreateDirectoryW(dir.substr(0, pos).c_str(), NULL);
                pos = dir.find(L'\\', pos + 1);
            }
            return CreateDirectoryW(dir.c_str(), NULL) ||
                GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES;
        }
    }

    std::wstring WordlistManager::GetWordlistDir()
    {
        wchar_t appData[MAX_PATH] = {};
        SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, appData);
        std::wstring dir = appData;
        dir += L"\\PassBk\\Wordlists";
        EnsureDir(dir);
        return dir;
    }

    std::wstring WordlistManager::GetCyclonePath()
    {
        return GetWordlistDir() + L"\\cyclone_hk.txt";
    }

    std::wstring WordlistManager::GetRockYouPath()
    {
        return GetWordlistDir() + L"\\rockyou.txt";
    }

    bool WordlistManager::IsCycloneDownloaded()
    {
        return FileExists(GetCyclonePath());
    }

    bool WordlistManager::IsRockYouDownloaded()
    {
        return FileExists(GetRockYouPath());
    }

    bool WordlistManager::DownloadCyclone(const ProgressCallback& onProgress,
        std::wstring& outError, const std::atomic<bool>* cancel)
    {
        std::wstring dir = GetWordlistDir();
        std::wstring tmpArc = dir + L"\\cyclone_hk.txt.7z";
        if (!HttpDownload::Download(kCycloneUrl, tmpArc, onProgress, outError, cancel))
            return false;

        // Extract the .7z (contains cyclone_hk.txt, ~2.3GB).
        std::wstring err;
        bool ok = SevenZipHelper::ExtractAll(tmpArc, dir, &err);
        DeleteFileW(tmpArc.c_str());
        if (!ok)
        {
            outError = L"사전 압축 해제에 실패했습니다: " + err;
            return false;
        }
        if (!IsCycloneDownloaded())
        {
            outError = L"사전 파일을 찾을 수 없습니다 (cyclone_hk.txt).";
            return false;
        }
        return true;
    }

    bool WordlistManager::DownloadRockYou(const ProgressCallback& onProgress,
        std::wstring& outError, const std::atomic<bool>* cancel)
    {
        return HttpDownload::Download(kRockYouUrl, GetRockYouPath(),
            onProgress, outError, cancel);
    }

    std::vector<std::wstring> WordlistManager::ListWordlists()
    {
        std::vector<std::wstring> out;
        std::wstring dir = GetWordlistDir();
        std::wstring pattern = dir + L"\\*.txt";
        WIN32_FIND_DATAW fd = {};
        HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE)
        {
            do
            {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                    out.push_back(dir + L"\\" + fd.cFileName);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        // JtR built-in default wordlist works without any download.
        std::wstring jtrList = JohnCracker::GetJohnRunDir() + L"\\password.lst";
        if (FileExists(jtrList))
            out.push_back(jtrList);
        return out;
    }
}
