#pragma once

#include <windows.h>
#include <string>
#include <vector>

namespace PassBk
{
    // Minimal 7za.exe runner. 7za.exe is bundled next to PassBk.exe
    // (copied by the post-build event from tools\7za.exe).
    // Used to extract .7z archives (John the Ripper package, Cyclone
    // wordlist) and to extract a cracked archive with the found password.
    class SevenZipHelper
    {
    public:
        static std::wstring Get7zaPath();

        // Extracts archivePath into destDir. Returns false on failure.
        static bool ExtractAll(const std::wstring& archivePath,
            const std::wstring& destDir, std::wstring* outErrorMessage = nullptr);

        // Extracts archivePath into destDir using the given password.
        static bool ExtractWithPassword(const std::wstring& archivePath,
            const std::wstring& destDir, const std::string& password,
            std::wstring* outErrorMessage = nullptr);

        // Updates (replaces/adds) the given files inside the archive.
        // relPaths are relative to workDir, which becomes 7za's working
        // directory so the paths inside the archive stay relative.
        // Used to write modified XML files back into a .xlsx copy.
        static bool UpdateFiles(const std::wstring& archivePath,
            const std::wstring& workDir,
            const std::vector<std::wstring>& relPaths,
            std::wstring* outErrorMessage = nullptr);
    };
}
