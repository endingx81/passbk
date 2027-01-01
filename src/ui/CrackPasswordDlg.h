#pragma once

#include <windows.h>
#include <string>
#include <functional>
#include <atomic>
#include <thread>
#include "JohnCracker.h"
#include "HashcatRunner.h"

namespace PassBk
{
    // Modeless password-cracking window (John the Ripper driver).
    // Opened from the Tools menu while an archive is open.
    // Shows the current attack level (wordlist name / brute-force length
    // + charset), attempts, speed, elapsed time and ETA.
    class CrackPasswordDlg
    {
    public:
        using FoundCallback = std::function<void(const std::string& password)>;

        CrackPasswordDlg(HWND hParent, const std::wstring& archivePath,
            const FoundCallback& onFound);
        ~CrackPasswordDlg();

        void Show();
        void Close();
        bool IsOpen() const { return m_hDlg != NULL; }
        void BringToFront();
        HWND GetHwnd() const { return m_hDlg; }
        const std::wstring& GetArchivePath() const { return m_archivePath; }

    private:
        static INT_PTR CALLBACK DlgProc(HWND hDlg, UINT msg, WPARAM wParam, LPARAM lParam);
        void OnInit();
        void OnCommand(WPARAM wParam);
        void OnTimer();
        // v1.4.3 clearMax v1.46 standard (design only, no behavior change)
        void InitStyle();
        void PaintBackground(HDC hdc);
        void DrawButtonItem(DRAWITEMSTRUCT* dis);
        HBRUSH OnCtlColor(HDC hdc, HWND hCtrl, UINT msg);
        void OnDownloadMessage(WPARAM wParam, LPARAM lParam);
        void OnCrackUpdate();

        void RefreshWordlistCombo();
        void UpdateModeControls();
        void UpdateUnprotectButton(); // enabled only for .xlsx files
        void UpdateResultButtons(); // extract vs unlock (Office / EasyCrypt)
        bool IsOfficeFile() const; // doc/xls/ppt/docx/xlsx/pptx (+macro) by extension
        bool IsOdfFile() const;    // .odt/.ods/.odp by extension
        bool IsEzcFile() const; // .ezc (EasyCrypt) by extension
        void UpdateStatusUI();
        void SetStatusText(const std::wstring& text);
        void StartDownload(int which); // 0 = Cyclone, 1 = RockYou, 2 = JtR update
        void DownloadThreadMain(int which);
        void SetupThreadMain();
        void UpdateJtrVersionLabel();
        void CheckForJtrUpdate();
        void CheckThreadMain();
        void OnCheckDone();
        void StartJtrUpdate();
        std::wstring BuildCharset();

        HFONT m_fontTitle = NULL;
        HFONT m_fontCardTitle = NULL;
        HFONT m_fontSemibold = NULL;
        HBRUSH m_brushWhite = NULL;
        HBRUSH m_brushField = NULL;
        HBRUSH m_brushCombo = NULL;
        ULONG_PTR m_gdiplusToken = 0;
        HWND m_hParent = NULL;
        HWND m_hDlg = NULL;
        std::wstring m_archivePath;
        FoundCallback m_onFound;

        JohnCracker m_cracker;
        // GPU engine (hashcat) for $pkzip$ / Office / EasyCrypt hashes;
        // m_useHashcat selects it.
        HashcatRunner m_hashcat;
        std::atomic<bool> m_useHashcat{ false };
        JohnCracker::CrackStatus ActiveStatus()
        {
            return m_useHashcat.load() ? m_hashcat.GetStatus() : m_cracker.GetStatus();
        }
        void ActiveStop()
        {
            if (m_useHashcat.load()) m_hashcat.Stop(); else m_cracker.Stop();
        }
        uint64_t ActiveTotalGuesses()
        {
            return m_useHashcat.load() ? m_hashcat.GetTotalGuesses() : m_cracker.GetTotalGuesses();
        }
        std::wstring m_hashFile;
        std::vector<std::wstring> m_wordlistPaths;
        bool m_hashReady = false;
        bool m_cracking = false;
        bool m_found = false; // a password was found for the current file

        std::thread m_downloadThread;
        std::thread m_setupThread;
        std::thread m_checkThread;
        std::atomic<bool> m_downloadCancel{ false };
        std::atomic<bool> m_downloading{ false };
        int m_downloadWhich = 0;
        // JtR update check results (set by the check thread).
        std::string m_latestTag;
        std::wstring m_updateUrl;
        std::wstring m_checkError;
        bool m_updateAvailable = false;
        // One "업데이트 확인" button checks JtR first, then PassBk itself.
        bool m_unifiedUpdateCheck = false;
        JohnCracker::Mode m_startMode = JohnCracker::Mode::Wordlist;
        // Parameters captured on the UI thread before the setup thread starts.
        std::wstring m_setupWordlist;
        std::string m_setupCharset;
        int m_setupMinLen = 1;
        int m_setupMaxLen = 8;
        uint64_t m_dlDownloaded = 0;
        uint64_t m_dlTotal = 0;
        std::wstring m_dlLabel;
    };
}
