#pragma once

#include <windows.h>
#include <string>
#include <vector>
#include <functional>
#include <atomic>
#include <thread>
#include <mutex>

namespace PassBk
{
    // John the Ripper (1.9.1-ce) driver, following ZipRipper's approach:
    // JtR is downloaded once on first use (GitHub openwall/john-packages),
    // never bundled in the Setup. Hash extraction uses the compiled
    // zip2john.exe / rar2john.exe (no Perl); 7z/PDF use 7z2john.pl /
    // pdf2john.pl via Strawberry Perl portable (downloaded on demand).
    class JohnCracker
    {
    public:
        using ProgressCallback = std::function<void(uint64_t downloaded, uint64_t total)>;
        using StatusCallback = std::function<void()>; // called when status changed

        enum class Mode { Wordlist, BruteForce };

        struct CrackStatus
        {
            bool running = false;
            bool finished = false;
            bool found = false;
            uint64_t guesses = 0;       // total candidates tried
            double speedCps = 0.0;      // candidates per second
            double rateCps = 0.0;       // calibrated rate (benchmark), candidates/sec
            uint64_t elapsedSec = 0;
            std::string currentTry;     // candidate john is currently trying
            std::string foundPassword;
            std::wstring error;
            std::string levelText;      // e.g. "무차별 대입 4자리 (숫자+소문자)"
            std::string statusText;     // status label text (e.g. GPU loading)
        };

        static const wchar_t* kJtrUrl;
        static const wchar_t* kPerlUrl;

        static std::wstring GetJohnDir();     // %LOCALAPPDATA%\PassBk\John
        static std::wstring GetJohnRunDir();  // JohnDir\JtR\run
        static std::wstring GetJohnExe();
        static std::wstring GetPerlDir();     // JohnDir\perl
        static bool IsJohnInstalled();
        static bool EnsureJohnInstalled(const ProgressCallback& onProgress,
            std::wstring& outError, const std::atomic<bool>* cancel = nullptr);
        static bool EnsurePerlInstalled(const ProgressCallback& onProgress,
            std::wstring& outError, const std::atomic<bool>* cancel = nullptr);

        // Installed JtR version tag (e.g. "v1.9.1-ce") from version.txt.
        // Returns "" when JtR is not installed.
        static std::string GetInstalledVersion();

        // Checks GitHub for the latest john-packages release.
        // On success outLatestTag/outDownloadUrl are set; outDownloadUrl is
        // the winX64_1_JtR.7z asset URL. (Unauthenticated API: 60 req/hour.)
        static bool CheckForUpdate(std::string& outLatestTag,
            std::wstring& outDownloadUrl, std::wstring& outError);

        // Downloads + installs the given release (tag + asset URL).
        // Preserves john.pot and session files. Must NOT run while cracking.
        static bool UpdateJohn(const std::string& tag,
            const std::wstring& downloadUrl, const ProgressCallback& onProgress,
            std::wstring& outError, const std::atomic<bool>* cancel = nullptr);

        // Extracts a john hash file from an archive. Returns false if the
        // archive is not encrypted or the hash could not be extracted.
        static bool ExtractHash(const std::wstring& archivePath,
            const std::wstring& hashFile, std::wstring& outError,
            const ProgressCallback& onProgress = nullptr,
            const std::atomic<bool>* cancel = nullptr);

        // Removes sheet/workbook protection from an .xlsx file WITHOUT a
        // password (the unzip trick): the .xlsx is a ZIP; delete the
        // <sheetProtection> / <workbookProtection> elements from the sheet
        // and workbook XML and write the result to a new file
        // "<stem>_보호해제.xlsx" next to the original. This only removes
        // EDIT protection, NOT the file-open (encryption) password -- an
        // encrypted file cannot even be unzipped. Returns false when the
        // file is not a .xlsx, has no protection, or the rewrite fails.
        // outRemovedCount is the number of protection elements removed.
        static bool RemoveXlsxProtection(const std::wstring& xlsxPath,
            std::wstring& outNewPath, std::wstring& outError,
            int& outRemovedCount);

        // Decrypt an encrypted Office file with its (already found) open
        // password and write the unlocked copy to "<stem>_암호해제.<ext>"
        // next to the original. Supports .docx/.xlsx/.pptx (+macro
        // variants) Agile (Office
        // 2010+, MS-OFFCRYPTO Agile) and Office 2007 (CryptoAPI standard)
        // encryption, using
        // Windows BCrypt (SHA/AES) -- no Python, no Excel needed. Legacy .xls
        // (RC4) is NOT supported: decrypting it would require rewriting the
        // OLE compound file. Returns false with outError explaining why.
        static bool DecryptOfficeFile(const std::wstring& filePath,
            const std::string& password, std::wstring& outNewPath,
            std::wstring& outError);

        // Decrypt an encrypted OpenDocument file (.odt/.ods/.odp) with
        // its (already found) password and write the unlocked copy to
        // "<stem>_암호해제.<ext>". Supports the ODF 1.2 AES-256 profile
        // (SHA-256 start key + PBKDF2); the legacy Blowfish profile is
        // reported as unsupported for decryption (password finding
        // still works via hashcat 18600 / John odf).
        static bool DecryptOdfFile(const std::wstring& filePath,
            const std::string& password, std::wstring& outNewPath,
            std::wstring& outError);

        // Decrypt an EasyCrypt (.ezc) file with its (already found)
        // password and write the original file next to it (the .ezc
        // suffix stripped; if that name is taken, "_암호해제" is inserted
        // before the extension). The password is the raw candidate bytes
        // hashcat matched, which are exactly the CP_ACP bytes EasyCrypt
        // hashed, so no encoding conversion is applied. Integrity
        // (PKCS#7 padding, SHA-1 trailer, CRC check value) is verified
        // before the result replaces anything. Returns false with
        // outError explaining why.
        static bool DecryptEzcFile(const std::wstring& filePath,
            const std::string& password, std::wstring& outNewPath,
            std::wstring& outError);

        JohnCracker();
        ~JohnCracker();

        // Starts cracking in a worker thread. wordlistPath is used in
        // Wordlist mode; charset (e.g. "0123...abc...") + minLen/maxLen in
        // BruteForce mode. onStatus is invoked (from the worker thread)
        // whenever the status struct is updated.
        bool Start(const std::wstring& hashFile, Mode mode,
            const std::wstring& wordlistPath, const std::string& charset,
            int minLen, int maxLen, const StatusCallback& onStatus);
        void Stop();    // terminates john, keeps session for resume
        bool Resume(const StatusCallback& onStatus);
        bool IsRunning() const { return m_status.running; }

        CrackStatus GetStatus();
        std::string GetLevelText();
        // Brute-force total candidates up to maxLen (0 for wordlist mode).
        uint64_t GetTotalGuesses();

    private:
        void WorkerMain();
        void PollStatus();
        void RefreshFoundPassword();
        // NOTE (2026-12-02, v1.1.5): john prints NO live status to a pipe
        // when run non-interactively, so real-time progress (elapsed /
        // tried / current length) is derived from a calibrated rate x
        // elapsed time instead of parsing john's output.
        static std::string FormatForHashFile(const std::wstring& hashFile);
        static double GetFormatRate(const std::string& format);
        static double ParseRateText(const std::string& text);
        static bool RunCapture(const std::wstring& cmd, std::string& outStdout,
            DWORD& outExitCode, const std::atomic<bool>* cancel = nullptr);
        std::string BuildLevelText(uint64_t guesses);

        std::wstring m_hashFile;
        Mode m_mode = Mode::Wordlist;
        std::wstring m_wordlistPath;
        std::string m_charset;
        int m_minLen = 1;
        int m_maxLen = 8;
        StatusCallback m_onStatus;
        std::thread m_worker;
        std::atomic<bool> m_stop{ false };
        HANDLE m_johnProcess = NULL;
        HANDLE m_johnJob = NULL; // job object holding the john tree (launcher + real binary)
        CrackStatus m_status;
        std::mutex m_statusMutex;
        double m_rateCps = 0.0; // calibrated cracking rate for this hash format
        std::wstring m_sessionDir; // JohnDir\session
    };
}
