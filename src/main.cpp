#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <string>
#include "CrackPasswordDlg.h"
#include "SevenZipHelper.h"

#pragma comment(lib, "comctl32.lib")

using namespace PassBk;

namespace
{
    std::wstring ArchiveStem(const std::wstring& archivePath)
    {
        size_t slash = archivePath.find_last_of(L"\\/");
        std::wstring name = (slash == std::wstring::npos)
            ? archivePath : archivePath.substr(slash + 1);
        size_t dot = name.find_last_of(L'.');
        if (dot != std::wstring::npos) name = name.substr(0, dot);
        return name;
    }

    std::wstring ArchiveDir(const std::wstring& archivePath)
    {
        size_t slash = archivePath.find_last_of(L"\\/");
        if (slash == std::wstring::npos) return L".";
        return archivePath.substr(0, slash);
    }
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR pCmdLine, int nCmdShow)
{
    InitCommonControls();

    // 설치 프로그램(easyinstall)이 opt-in 패키징일 때 설치 중
    // "--register", 제거 중 "--unregister"를 실행한다. PassBk는
    // opt-in이 아니지만(호출 자체가 없음), 방어선으로 둘 다 창 없이
    // 즉시 종료한다. (처리하지 않으면 설치/제거 중에 암호 해제
    // 창이 먼저 뜨는 사고가 된다.)
    if (pCmdLine && *pCmdLine)
    {
        std::wstring args = pCmdLine;
        size_t a = args.find_first_not_of(L" \t\"");
        if (a != std::wstring::npos) args = args.substr(a);
        if (args.rfind(L"--register", 0) == 0 ||
            args.rfind(L"--unregister", 0) == 0)
            return 0;
    }

    // 중복 실행 방지: 이미 떠 있으면 기존 창을 앞으로 가져온다.
    HANDLE hMutex = CreateMutexW(NULL, FALSE, L"PassBk_SingleInstance_2026");
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        HWND hExisting = FindWindowW(NULL, L"PassBk - 암호 해제");
        if (hExisting)
        {
            ShowWindow(hExisting, SW_RESTORE);
            SetForegroundWindow(hExisting);
            if (hMutex) CloseHandle(hMutex);
            return 0;
        }
        // v1.3.3: no window but the mutex is held = the previous instance
        // is a zombie (window closed but process never exited, pre-v1.3.3
        // bug). It may just be shutting down, so wait 1s and retry once.
        // If there is still no window, treat it as a zombie and launch
        // a new window anyway -- silently exiting here leaves the user
        // with no window at all. Keep the mutex handle open so this
        // instance still owns single-instance while it runs.
        Sleep(1000);
        hExisting = FindWindowW(NULL, L"PassBk - 암호 해제");
        if (hExisting)
        {
            ShowWindow(hExisting, SW_RESTORE);
            SetForegroundWindow(hExisting);
            if (hMutex) CloseHandle(hMutex);
            return 0;
        }
    }

    CrackPasswordDlg* pDlg = nullptr;
    auto onFound = [&](const std::string& password)
    {
        if (!pDlg) return;
        std::wstring archive = pDlg->GetArchivePath();
        if (archive.empty()) return;
        std::wstring destDir = ArchiveDir(archive) + L"\\" +
            ArchiveStem(archive) + L"_unpacked";
        CreateDirectoryW(destDir.c_str(), NULL);
        std::wstring err;
        if (SevenZipHelper::ExtractWithPassword(archive, destDir, password, &err))
        {
            std::wstring msg = L"압축을 풀었습니다:\n" + destDir +
                L"\n\n폴더를 열까요?";
            if (MessageBoxW(NULL, msg.c_str(), L"PassBk",
                MB_YESNO | MB_ICONINFORMATION) == IDYES)
            {
                ShellExecuteW(NULL, L"open", destDir.c_str(), NULL, NULL, SW_SHOW);
            }
        }
        else
        {
            MessageBoxW(NULL, (L"압축 풀기 실패:\n" + err).c_str(),
                L"PassBk", MB_OK | MB_ICONERROR);
        }
    };

    // Optional command-line argument: archive path to open.
    // Flags (e.g. --register) are never treated as a file path.
    std::wstring initialPath;
    if (pCmdLine && *pCmdLine)
    {
        std::wstring arg = pCmdLine;
        size_t a = arg.find_first_not_of(L" \t");
        if (a != std::wstring::npos) arg = arg.substr(a);
        // NOTE (v1.3.7): the old parse stripped the LEADING quote via
        // find_first_not_of but left the TRAILING quote on the path
        // ('report.txt.ezc"'), so extension checks (.xlsx/.ezc) failed
        // for quoted paths (drag-and-drop / "open with"). Parse a
        // quoted argument properly: take what is inside the quotes.
        if (!arg.empty() && arg[0] == L'"')
        {
            size_t close = arg.find(L'"', 1);
            initialPath = (close == std::wstring::npos)
                ? arg.substr(1) : arg.substr(1, close - 1);
        }
        else if (!arg.empty() && arg[0] != L'-')
        {
            size_t b = arg.find_last_not_of(L" \t");
            initialPath = (b == std::wstring::npos)
                ? arg : arg.substr(0, b + 1);
        }
        if (!initialPath.empty() && initialPath[0] == L'-')
            initialPath.clear();
    }

    CrackPasswordDlg dlg(NULL, initialPath, onFound);
    pDlg = &dlg;
    dlg.Show();
    if (!dlg.GetHwnd()) return 1;

    MSG msg = {};
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        HWND hDlg = dlg.GetHwnd();
        if (hDlg && IsDialogMessageW(hDlg, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        if (dlg.GetHwnd() == NULL) break;
    }
    return 0;
}
