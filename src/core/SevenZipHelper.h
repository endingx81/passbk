#pragma once

#include <windows.h>
#include <string>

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
    };
}
