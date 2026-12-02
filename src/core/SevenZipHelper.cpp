#include "SevenZipHelper.h"

#include <shlwapi.h>
#include <vector>

namespace PassBk
{
    namespace
    {
        bool FileExists(const std::wstring& path)
        {
            DWORD attr = GetFileAttributesW(path.c_str());
            return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
        }

        bool Run7za(const std::wstring& args, DWORD& outExitCode,
            const std::wstring& workDir = L"")
        {
            std::wstring exe = SevenZipHelper::Get7zaPath();
            if (exe.empty()) return false;
            std::wstring cmd = L"\"" + exe + L"\" " + args;
            STARTUPINFOW si = { sizeof(si) };
            si.dwFlags = STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            PROCESS_INFORMATION pi = { 0 };
            std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
            cmdBuf.push_back(L'\0');
            if (!CreateProcessW(NULL, cmdBuf.data(), NULL, NULL, FALSE,
                CREATE_NO_WINDOW, NULL,
                workDir.empty() ? NULL : workDir.c_str(), &si, &pi))
                return false;
            WaitForSingleObject(pi.hProcess, INFINITE);
            GetExitCodeProcess(pi.hProcess, &outExitCode);
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
            return true;
        }
    }

    std::wstring SevenZipHelper::Get7zaPath()
    {
        wchar_t exePath[MAX_PATH] = {};
        GetModuleFileNameW(NULL, exePath, MAX_PATH);
        std::wstring dir = exePath;
        size_t slash = dir.find_last_of(L"\\/");
        if (slash != std::wstring::npos) dir = dir.substr(0, slash);
        std::wstring candidate = dir + L"\\7za.exe";
        if (FileExists(candidate)) return candidate;
        // Dev fallback: tools\7za.exe next to the project.
        candidate = dir + L"\\..\\tools\\7za.exe";
        if (FileExists(candidate)) return candidate;
        return L"";
    }

    bool SevenZipHelper::ExtractAll(const std::wstring& archivePath,
        const std::wstring& destDir, std::wstring* outErrorMessage)
    {
        if (Get7zaPath().empty())
        {
            if (outErrorMessage) *outErrorMessage = L"7za.exe를 찾을 수 없습니다.";
            return false;
        }
        DWORD code = 0;
        std::wstring args = L"x -y -o\"" + destDir + L"\" \"" + archivePath + L"\"";
        if (!Run7za(args, code))
        {
            if (outErrorMessage) *outErrorMessage = L"7za.exe를 실행할 수 없습니다.";
            return false;
        }
        if (code != 0)
        {
            if (outErrorMessage)
                *outErrorMessage = L"7z 압축 해제 실패 (종료 코드 " + std::to_wstring(code) + L")";
            return false;
        }
        return true;
    }

    bool SevenZipHelper::ExtractWithPassword(const std::wstring& archivePath,
        const std::wstring& destDir, const std::string& password,
        std::wstring* outErrorMessage)
    {
        if (Get7zaPath().empty())
        {
            if (outErrorMessage) *outErrorMessage = L"7za.exe를 찾을 수 없습니다.";
            return false;
        }
        std::wstring passW(password.begin(), password.end());
        DWORD code = 0;
        std::wstring args = L"x -y -p\"" + passW + L"\" -o\"" + destDir +
            L"\" \"" + archivePath + L"\"";
        if (!Run7za(args, code))
        {
            if (outErrorMessage) *outErrorMessage = L"7za.exe를 실행할 수 없습니다.";
            return false;
        }
        if (code != 0)
        {
            if (outErrorMessage)
                *outErrorMessage = L"압축 해제 실패 (종료 코드 " + std::to_wstring(code) +
                    L") — 암호가 틀렸을 수 있습니다.";
            return false;
        }
        return true;
    }
    bool SevenZipHelper::UpdateFiles(const std::wstring& archivePath,
        const std::wstring& workDir,
        const std::vector<std::wstring>& relPaths,
        std::wstring* outErrorMessage)
    {
        if (Get7zaPath().empty())
        {
            if (outErrorMessage) *outErrorMessage = L"7za.exe를 찾을 수 없습니다.";
            return false;
        }
        if (relPaths.empty())
        {
            if (outErrorMessage) *outErrorMessage = L"업데이트할 파일이 없습니다.";
            return false;
        }
        std::wstring args = L"u -y \"" + archivePath + L"\"";
        for (const auto& rel : relPaths)
            args += L" \"" + rel + L"\"";
        DWORD code = 0;
        if (!Run7za(args, code, workDir))
        {
            if (outErrorMessage) *outErrorMessage = L"7za.exe를 실행할 수 없습니다.";
            return false;
        }
        if (code != 0)
        {
            if (outErrorMessage)
                *outErrorMessage = L"7z 아카이브 업데이트 실패 (종료 코드 " + std::to_wstring(code) + L")";
            return false;
        }
        return true;
    }

}
