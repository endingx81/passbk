#pragma once

#include <windows.h>
#include <string>
#include <functional>
#include <atomic>
#include <thread>
#include <mutex>
#include "JohnCracker.h"

namespace PassBk
{
    // hashcat (8.1.0) GPU driver for PKZIP (ZipCrypto) archives,
    // Office ($office$/$oldoffice$) files and EasyCrypt (.ezc) files. hashcat is downloaded once on
    // first use (GitHub hashcat/hashcat), never bundled in the Setup. Only
    // used for $pkzip$ / $office$ hashes; other formats stay on John the
    // Ripper. hashcat prints REAL live status
    // (Progress / Speed) to its output, unlike john which prints nothing
    // to a pipe, so the current-length display uses the real tried count.
    class HashcatRunner
    {
    public:
        using ProgressCallback = JohnCracker::ProgressCallback;
        using StatusCallback = JohnCracker::StatusCallback;
        using Mode = JohnCracker::Mode;
        using CrackStatus = JohnCracker::CrackStatus;

        static const wchar_t* kHashcatUrl; // 8.1.0 7z asset URL

        static std::wstring GetHashcatDir(); // %LOCALAPPDATA%\\PassBk\\Hashcat
        static std::wstring GetHashcatExe(); // HashcatDir\\hashcat-8.1.0\\hashcat.exe
        static bool IsHashcatInstalled();
        static bool EnsureHashcatInstalled(const ProgressCallback& onProgress,
            std::wstring& outError, const std::atomic<bool>* cancel = nullptr);
        static std::string GetInstalledVersion();

        // Is this a $pkzip$ (ZipCrypto) hash file? (first line prefix)
        static bool IsPkzipHash(const std::wstring& hashFile);
        // Is this an Office hash file ($office$ / $oldoffice$)?
        // $oldoffice$5 (56-bit) has no hashcat mode and returns false
        // so it stays on John the Ripper.
        static bool IsOfficeHash(const std::wstring& hashFile);
        // Is this an OpenDocument hash file ($odf$...)?
        static bool IsOdfHash(const std::wstring& hashFile);
        // Is this an EasyCrypt hash file ("$ezc$<sha512hex>:<salthex>",
        // written by JohnCracker::ExtractHash for .ezc files)?
        static bool IsEzcHash(const std::wstring& hashFile);
        // Extract the clean hash line (no filename prefix or trailing JtR
        // fields) into outCleanFile. PKZIP: "$pkzip$...$/pkzip$". Office:
        // the "$office$..." / "$oldoffice$..." line as-is. EasyCrypt: the
        // "$ezc$" marker stripped, leaving "<sha512hex>:<salthex>" for
        // hashcat mode 1710 (sha512($pass.$salt), --hex-salt).
        // False on failure.
        static bool CleanHashForHashcat(const std::wstring& hashFile,
            const std::wstring& outCleanFile, std::wstring& outError);
        // Run "hashcat --identify" and return the first matching mode:
        // PKZIP 17200/17210/17220/17225, Office 9400/9500/9600/9700/9800,
        // ODF 18400/18600,
        // EasyCrypt 1710. Returns 0 when none matches. (EasyCrypt hashes
        // skip this: WorkerMain fixes mode 1710 directly, since --identify
        // also lists other salted-SHA512 modes for the same hash shape.)
        static int DetectMode(const std::wstring& cleanHashFile);

        HashcatRunner();
        ~HashcatRunner();

        // Starts cracking in a worker thread. Same parameters as
        // JohnCracker::Start. onStatus is invoked (from the worker thread)
        // whenever the status struct is updated.
        bool Start(const std::wstring& hashFile, Mode mode,
            const std::wstring& wordlistPath, const std::string& charset,
            int minLen, int maxLen, const StatusCallback& onStatus);
        void Stop(); // terminates hashcat
        bool IsRunning() const { return m_status.running; }

        CrackStatus GetStatus();
        std::string GetLevelText();
        uint64_t GetTotalGuesses();

    private:
        void WorkerMain();
        std::string BuildLevelText(uint64_t guesses);
        static bool RunCapture(const std::wstring& cmd, std::string& outStdout,
            DWORD& outExitCode, const std::atomic<bool>* cancel = nullptr);
        // Parse one hashcat output line. Returns true when it updated status.
        bool ParseStatusLine(const std::string& line);
        static double ParseSpeedText(const std::string& text);
        static std::wstring QuoteArg(const std::wstring& arg);

        std::wstring m_hashFile;
        std::wstring m_cleanHashFile;
        int m_hashcatMode = 0; // PKZIP 17200-17225 / Office 9500-9800 / Ezc 1710
        bool m_isEzc = false;  // EasyCrypt hash: mode 1710 + --hex-salt
        std::wstring m_tempWordlist; // UTF-8 Korean wordlist converted to
                                     // CP949 for .ezc (deleted after run)
        Mode m_mode = Mode::Wordlist;
        std::wstring m_wordlistPath;
        std::string m_charset;
        int m_minLen = 1;
        int m_maxLen = 8;
        StatusCallback m_onStatus;
        std::thread m_worker;
        std::atomic<bool> m_stop{ false };
        HANDLE m_hashcatProcess = NULL;
        CrackStatus m_status;
        std::mutex m_statusMutex;
        std::wstring m_sessionDir; // HashcatDir\\session
    };
}
