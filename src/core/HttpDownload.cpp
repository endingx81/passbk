#include "HttpDownload.h"

#include <winhttp.h>
#include <fstream>

#pragma comment(lib, "winhttp.lib")

namespace PassBk
{
    namespace
    {
        std::wstring LastErrorString(DWORD err)
        {
            wchar_t buf[512] = {};
            FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                NULL, err, 0, buf, (DWORD)(sizeof(buf) / sizeof(wchar_t)), NULL);
            std::wstring s = buf;
            while (!s.empty() && (s.back() == L'\r' || s.back() == L'\n' || s.back() == L' '))
                s.pop_back();
            return s;
        }
    }

    bool HttpDownload::Download(
        const std::wstring& url,
        const std::wstring& destPath,
        const ProgressCallback& onProgress,
        std::wstring& outError,
        const std::atomic<bool>* cancel)
    {
        outError.clear();

        URL_COMPONENTSW parts = { sizeof(parts) };
        wchar_t host[256] = {};
        wchar_t urlPath[2048] = {};
        parts.lpszHostName = host;
        parts.dwHostNameLength = (DWORD)(sizeof(host) / sizeof(wchar_t));
        parts.lpszUrlPath = urlPath;
        parts.dwUrlPathLength = (DWORD)(sizeof(urlPath) / sizeof(wchar_t));
        if (!WinHttpCrackUrl(url.c_str(), (DWORD)url.size(), 0, &parts))
        {
            outError = L"URL을 해석할 수 없습니다: " + url;
            return false;
        }

        HINTERNET hSession = WinHttpOpen(L"PassBk/1.0 (WinHTTP)",
            WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS, 0);
        if (!hSession)
        {
            outError = L"WinHTTP 세션을 열 수 없습니다: " + LastErrorString(GetLastError());
            return false;
        }

        bool ok = false;
        HINTERNET hConnect = NULL;
        HINTERNET hRequest = NULL;
        std::ofstream out;

        auto cleanup = [&]()
        {
            if (out.is_open()) out.close();
            if (hRequest) WinHttpCloseHandle(hRequest);
            if (hConnect) WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
        };

        hConnect = WinHttpConnect(hSession, host, parts.nPort, 0);
        if (!hConnect)
        {
            outError = L"서버에 연결할 수 없습니다: " + LastErrorString(GetLastError());
            cleanup();
            return false;
        }

        DWORD flags = (parts.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
        hRequest = WinHttpOpenRequest(hConnect, L"GET", urlPath, NULL,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (!hRequest)
        {
            outError = L"요청을 만들 수 없습니다: " + LastErrorString(GetLastError());
            cleanup();
            return false;
        }

        // Follow redirects (GitHub release asset URLs redirect).
        DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY,
            &redirectPolicy, sizeof(redirectPolicy));

        if (!WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0))
        {
            outError = L"요청을 보낼 수 없습니다: " + LastErrorString(GetLastError());
            cleanup();
            return false;
        }
        if (!WinHttpReceiveResponse(hRequest, NULL))
        {
            outError = L"응답을 받을 수 없습니다: " + LastErrorString(GetLastError());
            cleanup();
            return false;
        }

        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        WinHttpQueryHeaders(hRequest,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize,
            WINHTTP_NO_HEADER_INDEX);
        if (statusCode < 200 || statusCode >= 300)
        {
            outError = L"서버 응답 오류: HTTP " + std::to_wstring(statusCode);
            cleanup();
            return false;
        }

        uint64_t total = 0;
        wchar_t lenBuf[64] = {};
        DWORD lenSize = sizeof(lenBuf);
        if (WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_LENGTH,
            WINHTTP_HEADER_NAME_BY_INDEX, lenBuf, &lenSize, WINHTTP_NO_HEADER_INDEX))
            total = _wtoi64(lenBuf);

        out.open(destPath, std::ios::binary | std::ios::trunc);
        if (!out.is_open())
        {
            outError = L"파일을 만들 수 없습니다: " + destPath;
            cleanup();
            return false;
        }

        uint64_t downloaded = 0;
        char buf[65536];
        while (true)
        {
            if (cancel && cancel->load())
            {
                outError = L"다운로드가 취소되었습니다.";
                cleanup();
                DeleteFileW(destPath.c_str());
                return false;
            }

            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(hRequest, &avail))
            {
                outError = L"데이터를 읽을 수 없습니다: " + LastErrorString(GetLastError());
                cleanup();
                DeleteFileW(destPath.c_str());
                return false;
            }
            if (avail == 0) break;

            DWORD toRead = avail < sizeof(buf) ? avail : (DWORD)sizeof(buf);
            DWORD read = 0;
            if (!WinHttpReadData(hRequest, buf, toRead, &read) || read == 0) break;
            out.write(buf, read);
            downloaded += read;
            if (onProgress) onProgress(downloaded, total);
        }

        ok = out.good();
        if (!ok) outError = L"파일 쓰기에 실패했습니다: " + destPath;
        cleanup();
        return ok;
    }

    bool HttpDownload::DownloadToString(
        const std::wstring& url,
        std::string& outBody,
        std::wstring& outError)
    {
        outBody.clear();
        outError.clear();

        URL_COMPONENTSW parts = { sizeof(parts) };
        wchar_t host[256] = {};
        wchar_t urlPath[2048] = {};
        parts.lpszHostName = host;
        parts.dwHostNameLength = (DWORD)(sizeof(host) / sizeof(wchar_t));
        parts.lpszUrlPath = urlPath;
        parts.dwUrlPathLength = (DWORD)(sizeof(urlPath) / sizeof(wchar_t));
        if (!WinHttpCrackUrl(url.c_str(), (DWORD)url.size(), 0, &parts))
        {
            outError = L"URL을 해석할 수 없습니다: " + url;
            return false;
        }

        HINTERNET hSession = WinHttpOpen(L"PassBk/1.0 (WinHTTP)",
            WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS, 0);
        if (!hSession)
        {
            outError = L"WinHTTP 세션을 열 수 없습니다: " + LastErrorString(GetLastError());
            return false;
        }

        bool ok = false;
        HINTERNET hConnect = NULL;
        HINTERNET hRequest = NULL;
        auto cleanup = [&]()
        {
            if (hRequest) WinHttpCloseHandle(hRequest);
            if (hConnect) WinHttpCloseHandle(hConnect);
            WinHttpCloseHandle(hSession);
        };

        hConnect = WinHttpConnect(hSession, host, parts.nPort, 0);
        if (!hConnect)
        {
            outError = L"서버에 연결할 수 없습니다: " + LastErrorString(GetLastError());
            cleanup();
            return false;
        }

        DWORD flags = (parts.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
        hRequest = WinHttpOpenRequest(hConnect, L"GET", urlPath, NULL,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
        if (!hRequest)
        {
            outError = L"요청을 만들 수 없습니다: " + LastErrorString(GetLastError());
            cleanup();
            return false;
        }

        DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY,
            &redirectPolicy, sizeof(redirectPolicy));

        // GitHub API requires a User-Agent header.
        WinHttpAddRequestHeaders(hRequest, L"User-Agent: PassBk/1.0",
            (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);

        if (!WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
            WINHTTP_NO_REQUEST_DATA, 0, 0, 0))
        {
            outError = L"요청을 보낼 수 없습니다: " + LastErrorString(GetLastError());
            cleanup();
            return false;
        }
        if (!WinHttpReceiveResponse(hRequest, NULL))
        {
            outError = L"응답을 받을 수 없습니다: " + LastErrorString(GetLastError());
            cleanup();
            return false;
        }

        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        WinHttpQueryHeaders(hRequest,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize,
            WINHTTP_NO_HEADER_INDEX);
        if (statusCode < 200 || statusCode >= 300)
        {
            outError = L"서버 응답 오류: HTTP " + std::to_wstring(statusCode);
            cleanup();
            return false;
        }

        char buf[16384];
        while (true)
        {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(hRequest, &avail))
            {
                outError = L"데이터를 읽을 수 없습니다: " + LastErrorString(GetLastError());
                cleanup();
                return false;
            }
            if (avail == 0) break;
            DWORD toRead = avail < sizeof(buf) ? avail : (DWORD)sizeof(buf);
            DWORD read = 0;
            if (!WinHttpReadData(hRequest, buf, toRead, &read) || read == 0) break;
            outBody.append(buf, read);
        }
        ok = true;
        cleanup();
        return ok;
    }
}
