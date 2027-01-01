#include "HashcatRunner.h"

#include <shlobj.h>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <vector>
#include "HttpDownload.h"
#include "SevenZipHelper.h"

namespace PassBk
{
    const wchar_t* HashcatRunner::kHashcatUrl =
        L"https://github.com/hashcat/hashcat/releases/download/v8.1.0/hashcat-8.1.0.7z";

    namespace
    {
        bool FileExistsHc(const std::wstring& path)
        {
            DWORD attr = GetFileAttributesW(path.c_str());
            return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
        }

        bool EnsureDirHc(const std::wstring& dir)
        {
            if (GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
            size_t pos = dir.find(L'\\', 3);
            while (pos != std::wstring::npos)
            {
                CreateDirectoryW(dir.substr(0, pos).c_str(), NULL);
                pos = dir.find(L'\\', pos + 1);
            }
            return CreateDirectoryW(dir.c_str(), NULL) ||
                GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES;
        }

        std::string WstrToUtf8Hc(const std::wstring& s)
        {
            if (s.empty()) return {};
            int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, NULL, 0, NULL, NULL);
            std::string out((size_t)n - 1, '\0');
            WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, out.data(), n, NULL, NULL);
            return out;
        }

        std::wstring LastErrorStringHc(DWORD err)
        {
            wchar_t buf[512] = {};
            DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM |
                FORMAT_MESSAGE_IGNORE_INSERTS, NULL, err,
                MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), buf,
                (DWORD)(sizeof(buf) / sizeof(wchar_t)), NULL);
            if (n == 0) return L"오류 " + std::to_wstring(err);
            while (n > 0 && (buf[n - 1] == L'\r' || buf[n - 1] == L'\n' ||
                buf[n - 1] == L' ')) buf[--n] = 0;
            return buf;
        }

        bool WriteTextFileHc(const std::wstring& path, const std::string& text)
        {
            std::ofstream f(path, std::ios::binary | std::ios::trunc);
            if (!f) return false;
            f << text;
            return f.good();
        }

        std::string ReadTextFileHc(const std::wstring& path)
        {
            std::ifstream f(path, std::ios::binary);
            if (!f) return {};
            std::ostringstream ss;
            ss << f.rdbuf();
            return ss.str();
        }

        std::string TrimStrHc(const std::string& s)
        {
            size_t a = s.find_first_not_of(" \t\r\n");
            if (a == std::string::npos) return {};
            size_t b = s.find_last_not_of(" \t\r\n");
            return s.substr(a, b - a + 1);
        }

        // EasyCrypt cracked line: "<sha512hex>:<salthex>:<password>"
        // (128 + 1 + 32 + 1 = 162 chars before the password). The
        // password itself may contain ':', so parse by fixed offset,
        // never by searching for a separator. Returns false when the
        // line is not an EasyCrypt cracked line.
        bool TryParseEzcCrackedLine(const std::string& line,
            std::string& outPassword)
        {
            if (line.size() <= 162) return false;
            if (line[128] != ':' || line[161] != ':') return false;
            for (size_t i = 0; i < 161; ++i)
            {
                if (i == 128) continue;
                char c = line[i];
                bool hex = (c >= '0' && c <= '9') ||
                    (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
                if (!hex) return false;
            }
            outPassword = line.substr(162);
            // hashcat prints passwords containing the ':' separator (or
            // non-printable bytes) as "$HEX[<hex>]" instead of raw text
            // (verified: "p@ss:word" came out as
            // "$HEX[704073733a776f7264]"). Decode it back to raw bytes.
            if (outPassword.rfind("$HEX[", 0) == 0 &&
                outPassword.size() > 6 && outPassword.back() == ']')
            {
                std::string hex = outPassword.substr(5,
                    outPassword.size() - 6);
                if (hex.size() % 2 == 0)
                {
                    std::string decoded;
                    bool hexOk = true;
                    for (size_t i = 0; i + 1 < hex.size(); i += 2)
                    {
                        auto nib = [](char c) -> int {
                            if (c >= '0' && c <= '9') return c - '0';
                            if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                            if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                            return -1;
                        };
                        int hi = nib(hex[i]), lo = nib(hex[i + 1]);
                        if (hi < 0 || lo < 0) { hexOk = false; break; }
                        decoded.push_back(
                            static_cast<char>((hi << 4) | lo));
                    }
                    if (hexOk && !decoded.empty())
                        outPassword = decoded;
                }
            }
            return !outPassword.empty();
        }

        // Is this sample valid UTF-8 containing Hangul? UTF-8 and CP949
        // encode Hangul with completely different byte patterns, so they
        // are told apart by strict UTF-8 validation: CP949 Hangul bytes
        // are (almost) never valid UTF-8, and UTF-8 Hangul decodes to
        // Hangul code points. Pure ASCII is valid in both and needs no
        // conversion. `truncated` allows a sample cut mid-sequence.
        bool IsUtf8KoreanSample(const std::string& sample, bool truncated)
        {
            size_t i = 0;
            // Skip a UTF-8 BOM.
            if (sample.size() >= 3 &&
                (unsigned char)sample[0] == 0xEF &&
                (unsigned char)sample[1] == 0xBB &&
                (unsigned char)sample[2] == 0xBF)
                i = 3;
            int hangul = 0;
            while (i < sample.size())
            {
                unsigned char c = (unsigned char)sample[i];
                if (c < 0x80) { ++i; continue; }
                int len = 0;
                uint32_t cp = 0;
                if ((c & 0xE0) == 0xC0) { len = 2; cp = c & 0x1F; }
                else if ((c & 0xF0) == 0xE0) { len = 3; cp = c & 0x0F; }
                else if ((c & 0xF8) == 0xF0) { len = 4; cp = c & 0x07; }
                else return false; // invalid lead byte: not UTF-8
                if (i + (size_t)len > sample.size())
                    return truncated && hangul > 0;
                for (int k = 1; k < len; ++k)
                {
                    unsigned char cc = (unsigned char)sample[i + k];
                    if ((cc & 0xC0) != 0x80) return false;
                    cp = (cp << 6) | (cc & 0x3F);
                }
                // Reject overlong forms, surrogates and out-of-range.
                if ((len == 2 && cp < 0x80) ||
                    (len == 3 && cp < 0x800) ||
                    (len == 4 && cp < 0x10000) ||
                    cp > 0x10FFFF ||
                    (cp >= 0xD800 && cp <= 0xDFFF))
                    return false;
                if ((cp >= 0xAC00 && cp <= 0xD7A3) || // Hangul syllables
                    (cp >= 0x1100 && cp <= 0x11FF) || // Hangul jamo
                    (cp >= 0x3130 && cp <= 0x318F))   // compat jamo
                    ++hangul;
                i += (size_t)len;
            }
            return hangul > 0;
        }

        // One UTF-8 wordlist line -> CP949 (CP_ACP) bytes, the encoding
        // EasyCrypt hashed. Returns false when the line is not valid
        // UTF-8 or has characters CP949 cannot represent; the caller
        // then keeps the original line.
        bool Utf8LineToAcp(const std::string& line, std::string& out)
        {
            bool ascii = true;
            for (unsigned char c : line)
                if (c >= 0x80) { ascii = false; break; }
            if (ascii) { out = line; return true; }
            int wn = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                line.c_str(), (int)line.size(), NULL, 0);
            if (wn <= 0) return false;
            std::wstring wide((size_t)wn, L'\0');
            if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                    line.c_str(), (int)line.size(), wide.data(), wn) != wn)
                return false;
            BOOL usedDefault = FALSE;
            int an = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS,
                wide.c_str(), wn, NULL, 0, NULL, &usedDefault);
            if (an <= 0 || usedDefault) return false;
            out.assign((size_t)an, '\0');
            if (WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS,
                    wide.c_str(), wn, out.data(), an, NULL,
                    &usedDefault) != an || usedDefault)
                return false;
            return true;
        }

        // EasyCrypt wordlist preparation (v1.3.8): if the wordlist is a
        // UTF-8 Korean text file (the Notepad default), hashcat would
        // try UTF-8 bytes and never match a Korean password, which
        // EasyCrypt hashed as CP949. Detect that from a sample and
        // convert the whole file to a CP949 temp copy. CP949/ASCII
        // wordlists are used as-is. On success outEffective is the path
        // to hand to hashcat and outConverted says whether a temp copy
        // was made (caller deletes it after the run).
        bool PrepareEzcWordlist(const std::wstring& src,
            const std::wstring& tempPath, std::wstring& outEffective,
            bool& outConverted, std::wstring& outError)
        {
            outEffective = src;
            outConverted = false;
            std::ifstream in(src, std::ios::binary);
            if (!in)
            {
                outError = L"사전 파일을 열 수 없습니다.";
                return false;
            }
            const size_t kSampleSize = 1024 * 1024;
            std::string sample(kSampleSize, '\0');
            in.read(sample.data(), (std::streamsize)kSampleSize);
            sample.resize((size_t)in.gcount());
            bool truncated = in.gcount() == (std::streamsize)kSampleSize &&
                in.peek() != EOF;
            bool hasBom = sample.size() >= 3 &&
                (unsigned char)sample[0] == 0xEF &&
                (unsigned char)sample[1] == 0xBB &&
                (unsigned char)sample[2] == 0xBF;
            if (!hasBom && !IsUtf8KoreanSample(sample, truncated))
                return true; // CP949 or ASCII: use as-is

            in.clear();
            in.seekg(0);
            std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
            if (!out)
            {
                outError = L"변환한 사전 파일을 만들 수 없습니다.";
                return false;
            }
            std::string line;
            bool first = true;
            while (std::getline(in, line))
            {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (first && line.size() >= 3 &&
                    (unsigned char)line[0] == 0xEF &&
                    (unsigned char)line[1] == 0xBB &&
                    (unsigned char)line[2] == 0xBF)
                    line.erase(0, 3);
                first = false;
                std::string converted;
                if (Utf8LineToAcp(line, converted))
                    out << converted << '\n';
                else
                    out << line << '\n'; // keep unconvertible lines raw
            }
            out.close();
            if (!out.good())
            {
                outError = L"변환한 사전 파일을 쓰는 데 실패했습니다.";
                return false;
            }
            outEffective = tempPath;
            outConverted = true;
            return true;
        }

        std::wstring GetPassBkDataDirHc()
        {
            wchar_t localApp[MAX_PATH] = {};
            if (SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, localApp) != S_OK)
                return L"";
            return std::wstring(localApp) + L"\\PassBk";
        }
    }

    std::wstring HashcatRunner::GetHashcatDir()
    {
        return GetPassBkDataDirHc() + L"\\Hashcat";
    }

    std::wstring HashcatRunner::GetHashcatExe()
    {
        return GetHashcatDir() + L"\\hashcat-8.1.0\\hashcat.exe";
    }

    bool HashcatRunner::IsHashcatInstalled()
    {
        return FileExistsHc(GetHashcatExe());
    }

    bool HashcatRunner::EnsureHashcatInstalled(const ProgressCallback& onProgress,
        std::wstring& outError, const std::atomic<bool>* cancel)
    {
        if (IsHashcatInstalled()) return true;
        std::wstring dir = GetHashcatDir();
        EnsureDirHc(dir);
        std::wstring tmpArc = dir + L"\\hashcat-8.1.0.7z";
        if (!HttpDownload::Download(kHashcatUrl, tmpArc, onProgress, outError, cancel))
            return false;
        std::wstring err;
        bool ok = SevenZipHelper::ExtractAll(tmpArc, dir, &err);
        DeleteFileW(tmpArc.c_str());
        if (!ok)
        {
            outError = L"hashcat 압축 풀기에 실패했습니다: " + err;
            return false;
        }
        if (!IsHashcatInstalled())
        {
            outError = L"hashcat을 찾을 수 없습니다 (hashcat.exe).";
            return false;
        }
        WriteTextFileHc(GetHashcatDir() + L"\\version.txt", "v8.1.0");
        return true;
    }

    std::string HashcatRunner::GetInstalledVersion()
    {
        if (!IsHashcatInstalled()) return {};
        std::wstring vf = GetHashcatDir() + L"\\version.txt";
        std::string v = TrimStrHc(ReadTextFileHc(vf));
        if (v.empty())
        {
            v = "v8.1.0";
            WriteTextFileHc(vf, v);
        }
        return v;
    }

    bool HashcatRunner::RunCapture(const std::wstring& cmd, std::string& outStdout,
        DWORD& outExitCode, const std::atomic<bool>* cancel)
    {
        outStdout.clear();
        outExitCode = 0;
        SECURITY_ATTRIBUTES sa = {};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;
        HANDLE hRead = NULL, hWrite = NULL;
        if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return false;
        SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW si = {};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = hWrite;
        si.hStdError = hWrite;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        PROCESS_INFORMATION pi = {};
        std::wstring cmdBuf = cmd;
        BOOL ok = CreateProcessW(NULL, cmdBuf.data(), NULL, NULL, TRUE,
            CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
        CloseHandle(hWrite);
        if (!ok)
        {
            CloseHandle(hRead);
            return false;
        }
        std::string out;
        char buf[4096];
        DWORD n = 0;
        while (true)
        {
            if (cancel && cancel->load())
            {
                TerminateProcess(pi.hProcess, 1);
                break;
            }
            BOOL r = ReadFile(hRead, buf, sizeof(buf), &n, NULL);
            if (!r || n == 0)
            {
                if (WaitForSingleObject(pi.hProcess, 50) == WAIT_OBJECT_0) break;
                if (!r) break;
                continue;
            }
            out.append(buf, n);
        }
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &outExitCode);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        CloseHandle(hRead);
        outStdout = out;
        return true;
    }

    bool HashcatRunner::IsPkzipHash(const std::wstring& hashFile)
    {
        // NOTE (2026-12-02, v1.2.0): zip2john prefixes the filename, so the
        // hash file starts with "<file>:$pkzip$...", NOT "$pkzip$". Check
        // whether the first line CONTAINS "$pkzip$" instead of requiring it
        // at offset 0 (the offset-0 check always returned false and the
        // GPU path was never taken).
        std::string first = ReadTextFileHc(hashFile);
        size_t nl = first.find('\n');
        if (nl != std::string::npos) first = first.substr(0, nl);
        return first.find("$pkzip$") != std::string::npos;
    }

    bool HashcatRunner::IsOfficeHash(const std::wstring& hashFile)
    {
        // Office hashes are written clean by ExtractHash (no filename
        // prefix): first line is "$office$*..." (agile, 2007+) or
        // "$oldoffice$*..." (legacy .xls). Either may also appear with a
        // filename prefix, so use CONTAINS like IsPkzipHash.
        std::string first = ReadTextFileHc(hashFile);
        size_t nl = first.find('\n');
        if (nl != std::string::npos) first = first.substr(0, nl);
        if (first.find("$office$") != std::string::npos) return true;
        size_t p = first.find("$oldoffice$");
        if (p == std::string::npos) return false;
        // $oldoffice$5 (56-bit RC4) has no hashcat mode; John handles it.
        return first.compare(p, 12, "$oldoffice$5") != 0;
    }

    bool HashcatRunner::IsOdfHash(const std::wstring& hashFile)
    {
        std::string first = ReadTextFileHc(hashFile);
        size_t nl = first.find('\n');
        if (nl != std::string::npos) first = first.substr(0, nl);
        return first.find("$odf$") != std::string::npos;
    }

    bool HashcatRunner::IsEzcHash(const std::wstring& hashFile)
    {
        // EasyCrypt hashes are written clean by ExtractHash with an
        // "$ezc$" marker: first line is "$ezc$<sha512hex>:<salthex>".
        std::string first = ReadTextFileHc(hashFile);
        size_t nl = first.find('\n');
        if (nl != std::string::npos) first = first.substr(0, nl);
        return TrimStrHc(first).rfind("$ezc$", 0) == 0;
    }

    bool HashcatRunner::CleanHashForHashcat(const std::wstring& hashFile,
        const std::wstring& outCleanFile, std::wstring& outError)
    {
        // EasyCrypt: strip the "$ezc$" marker, leaving
        // "<sha512hex>:<salthex>" for hashcat mode 1710
        // (sha512($pass.$salt)) with --hex-salt. The salt is random
        // binary, so it must travel as hex; without --hex-salt hashcat
        // would hash the hex TEXT as the salt and never match.
        std::string rawEzc = ReadTextFileHc(hashFile);
        size_t ezcPos = rawEzc.find("$ezc$");
        if (ezcPos != std::string::npos)
        {
            size_t ezcEnd = rawEzc.find_first_of("\r\n", ezcPos);
            std::string clean = TrimStrHc(rawEzc.substr(ezcPos + 5,
                ezcEnd == std::string::npos
                    ? std::string::npos : ezcEnd - ezcPos - 5));
            // Expect exactly 128 hex + ':' + 32 hex.
            bool shapeOk = clean.size() == 161 && clean[128] == ':';
            if (shapeOk)
            {
                for (size_t i = 0; i < clean.size(); ++i)
                {
                    if (i == 128) continue;
                    char c = clean[i];
                    if (!((c >= '0' && c <= '9') ||
                          (c >= 'a' && c <= 'f') ||
                          (c >= 'A' && c <= 'F')))
                    {
                        shapeOk = false;
                        break;
                    }
                }
            }
            if (!shapeOk)
            {
                outError = L"EasyCrypt 해시 형식이 올바르지 않습니다.";
                return false;
            }
            if (!WriteTextFileHc(outCleanFile, clean + "\n"))
            {
                outError = L"hashcat용 해시 파일을 쓸 수 없습니다.";
                return false;
            }
            return true;
        }
        // Office hashes are already clean ("$office$..." / "$oldoffice$..."
        // on the first line, written by ExtractHash). Copy that line as-is.
        std::string raw = ReadTextFileHc(hashFile);
        size_t ob = raw.find("$office$");
        if (ob == std::string::npos) ob = raw.find("$oldoffice$");
        if (ob == std::string::npos) ob = raw.find("$odf$");
        if (ob != std::string::npos)
        {
            size_t oe = raw.find_first_of("\r\n", ob);
            std::string clean = TrimStrHc(raw.substr(ob,
                oe == std::string::npos ? std::string::npos : oe - ob));
            if (clean.empty())
            {
                outError = L"Office 해시를 정리할 수 없습니다.";
                return false;
            }
            if (!WriteTextFileHc(outCleanFile, clean + "\n"))
            {
                outError = L"hashcat용 해시 파일을 쓸 수 없습니다.";
                return false;
            }
            return true;
        }
        // zip2john prints "<file>:$pkzip$...$/pkzip$:<inner>:<archive>::<path>".
        // hashcat wants only the "$pkzip$...$/pkzip$" part.
        size_t b = raw.find("$pkzip$");
        if (b == std::string::npos)
        {
            outError = L"PKZIP 해시를 찾을 수 없습니다.";
            return false;
        }
        size_t e = raw.find("$/pkzip$", b);
        if (e == std::string::npos)
        {
            outError = L"PKZIP 해시 형식이 올바르지 않습니다.";
            return false;
        }
        e += strlen("$/pkzip$");
        std::string clean = TrimStrHc(raw.substr(b, e - b));
        if (clean.empty() || clean.find("$pkzip$") != 0)
        {
            outError = L"PKZIP 해시를 정리할 수 없습니다.";
            return false;
        }
        if (!WriteTextFileHc(outCleanFile, clean + "\n"))
        {
            outError = L"hashcat용 해시 파일을 쓸 수 없습니다.";
            return false;
        }
        return true;
    }

    int HashcatRunner::DetectMode(const std::wstring& cleanHashFile)
    {
        // "hashcat --identify <hash>" prints the matching modes; take the
        // first PKZIP one (17200/17210/17220/17225). A single hash can match
        // more than one (e.g. 17210 and 17225 both crack the same file).
        std::wstring cmd = L"\"" + GetHashcatExe() + L"\" --identify \"" +
            cleanHashFile + L"\"";
        std::string out;
        DWORD exitCode = 0;
        if (!RunCapture(cmd, out, exitCode)) return 0;
        // Lines look like: "  17210 | PKZIP (Uncompressed)  | Archive"
        // or "   9600 | MS Office 2013  | Document". A single hash can match
        // more than one mode; take the first known one.
        std::istringstream ss(out);
        std::string line;
        while (std::getline(ss, line))
        {
            size_t p = line.find('|');
            if (p == std::string::npos) continue;
            std::string left = TrimStrHc(line.substr(0, p));
            if (left.empty()) continue;
            bool allDigits = true;
            for (char c : left) if (!isdigit((unsigned char)c)) { allDigits = false; break; }
            if (!allDigits) continue;
            int mode = atoi(left.c_str());
            if (mode == 17200 || mode == 17210 || mode == 17220 || mode == 17225 ||
                mode == 9400 || mode == 9500 || mode == 9600 ||
                mode == 9700 || mode == 9800 ||
                mode == 18400 || mode == 18600 || mode == 1710)
                return mode;
        }
        return 0;
    }

    double HashcatRunner::ParseSpeedText(const std::string& text)
    {
        // "238.7 MH/s" / "11.58 GH/s" / "3531.8 MH/s" / "22.4 KH/s"
        size_t p = text.find("H/s");
        if (p == std::string::npos || p == 0) return 0;
        size_t end = p;
        while (end > 0 && (text[end - 1] == ' ' || text[end - 1] == '\t')) --end;
        double mult = 1.0;
        if (end > 0)
        {
            char suf = text[end - 1];
            if (suf == 'k' || suf == 'K') { mult = 1e3; --end; }
            else if (suf == 'M') { mult = 1e6; --end; }
            else if (suf == 'G') { mult = 1e9; --end; }
            else if (suf == 'T') { mult = 1e12; --end; }
        }
        // NOTE (2026-12-02, v1.2.0): "238.7 MH/s" has a SPACE between the
        // number and the unit, so after removing the suffix the char before
        // it is ' '. Skip it or the digit walk stops immediately and the
        // speed parses as 0.
        while (end > 0 && (text[end - 1] == ' ' || text[end - 1] == '\t')) --end;
        size_t st = end;
        while (st > 0 && (isdigit((unsigned char)text[st - 1]) || text[st - 1] == '.' ||
            text[st - 1] == ',')) --st;
        if (st >= end) return 0;
        std::string num = text.substr(st, end - st);
        num.erase(std::remove(num.begin(), num.end(), ','), num.end());
        return strtod(num.c_str(), NULL) * mult;
    }

    std::wstring HashcatRunner::QuoteArg(const std::wstring& arg)
    {
        // Wrap in double quotes; escape embedded " and trailing backslashes.
        std::wstring out = L"\"";
        size_t bs = 0;
        for (size_t i = 0; i < arg.size(); ++i)
        {
            if (arg[i] == L'\\') { ++bs; continue; }
            if (arg[i] == L'"')
            {
                out.append(bs * 2 + 1, L'\\');
                out.push_back(L'"');
                bs = 0;
            }
            else
            {
                out.append(bs, L'\\');
                out.push_back(arg[i]);
                bs = 0;
            }
        }
        out.append(bs * 2, L'\\');
        out.push_back(L'"');
        return out;
    }

    HashcatRunner::HashcatRunner() {}
    HashcatRunner::~HashcatRunner()
    {
        Stop();
        if (m_worker.joinable()) m_worker.join();
    }

    bool HashcatRunner::Start(const std::wstring& hashFile, Mode mode,
        const std::wstring& wordlistPath, const std::string& charset,
        int minLen, int maxLen, const StatusCallback& onStatus)
    {
        if (IsRunning()) return false;
        if (m_worker.joinable()) m_worker.join();
        m_hashFile = hashFile;
        m_mode = mode;
        m_wordlistPath = wordlistPath;
        m_charset = charset;
        m_minLen = minLen;
        m_maxLen = maxLen;
        m_onStatus = onStatus;
        m_isEzc = false; // set for real in WorkerMain from the hash file
        m_stop = false;
        {
            std::lock_guard<std::mutex> lk(m_statusMutex);
            m_status = CrackStatus{};
            m_status.running = true;
            // hashcat takes ~10-15s to init (device detect + kernel
            // compile) before the first Progress line. Show the GPU
            // loading state so it does not look stuck at 0 tries.
            m_status.levelText = "그래픽카드 데이터 로딩 중...";
            m_status.statusText = "그래픽카드 데이터 로딩 중...";
        }
        m_worker = std::thread(&HashcatRunner::WorkerMain, this);
        return true;
    }

    void HashcatRunner::Stop()
    {
        m_stop = true;
        if (m_hashcatProcess)
        {
            TerminateProcess(m_hashcatProcess, 1);
            CloseHandle(m_hashcatProcess);
            m_hashcatProcess = NULL;
        }
        if (m_worker.joinable()) m_worker.join();
        {
            std::lock_guard<std::mutex> lk(m_statusMutex);
            m_status.running = false;
        }
    }

    HashcatRunner::CrackStatus HashcatRunner::GetStatus()
    {
        std::lock_guard<std::mutex> lk(m_statusMutex);
        return m_status;
    }

    std::string HashcatRunner::GetLevelText()
    {
        std::lock_guard<std::mutex> lk(m_statusMutex);
        return m_status.levelText;
    }

    uint64_t HashcatRunner::GetTotalGuesses()
    {
        if (m_mode == Mode::Wordlist) return 0;
        uint64_t c = m_charset.size();
        if (c == 0) return 0;
        uint64_t total = 0;
        uint64_t pow = 1;
        for (int len = 1; len <= m_maxLen; ++len)
        {
            if (pow > UINT64_MAX / c) break;
            pow *= c;
            total += pow;
            if (total > (uint64_t)4e18) break;
        }
        return total;
    }

    std::string HashcatRunner::BuildLevelText(uint64_t guesses)
    {
        if (m_mode == Mode::Wordlist) return "사전 탐색 중 (GPU)";
        uint64_t c = m_charset.size();
        if (c == 0) c = 1;
        uint64_t cum = 0;
        uint64_t pow = 1;
        int level = m_minLen;
        for (int len = 1; len <= 16; ++len)
        {
            if (pow > UINT64_MAX / c) { level = len; break; }
            pow *= c;
            cum += pow;
            if (guesses <= cum) { level = len; break; }
            level = len + 1;
        }
        if (level < m_minLen) level = m_minLen;
        if (level > m_maxLen) level = m_maxLen;
        std::string label;
        bool hasDigit = m_charset.find_first_of("0123456789") != std::string::npos;
        bool hasLower = false, hasUpper = false, hasSymbol = false;
        for (char ch : m_charset)
        {
            if (ch >= 'a' && ch <= 'z') hasLower = true;
            else if (ch >= 'A' && ch <= 'Z') hasUpper = true;
            else if (!isdigit((unsigned char)ch)) hasSymbol = true;
        }
        if (hasDigit) label += "숫자";
        if (hasLower) { if (!label.empty()) label += "+"; label += "소문자"; }
        if (hasUpper) { if (!label.empty()) label += "+"; label += "대문자"; }
        if (hasSymbol) { if (!label.empty()) label += "+"; label += "기호"; }
        return "무차별 대입 " + std::to_string(level) + "자리 (" + label + ") (GPU)";
    }

    bool HashcatRunner::ParseStatusLine(const std::string& line)
    {
        // Cracked password line (EasyCrypt): "<sha512hex>:<salthex>:<pw>".
        if (m_isEzc)
        {
            std::string pw;
            if (TryParseEzcCrackedLine(line, pw))
            {
                std::lock_guard<std::mutex> lk(m_statusMutex);
                m_status.found = true;
                m_status.foundPassword = pw;
                m_status.finished = true;
                m_status.running = false;
                if (m_onStatus) m_onStatus();
                return true;
            }
        }
        // Cracked password line (Office): "$office$*...:password" or
        // "$oldoffice$*...:password". The hash itself has no ':' (it uses
        // '*' separators), so the password is after the last ':'.
        if (line.rfind("$office$", 0) == 0 ||
            line.rfind("$oldoffice$", 0) == 0 ||
            line.rfind("$odf$", 0) == 0)
        {
            size_t cp = line.rfind(':');
            if (cp != std::string::npos && cp + 1 < line.size())
            {
                std::string pw = TrimStrHc(line.substr(cp + 1));
                if (!pw.empty())
                {
                    std::lock_guard<std::mutex> lk(m_statusMutex);
                    m_status.found = true;
                    m_status.foundPassword = pw;
                    m_status.finished = true;
                    m_status.running = false;
                    if (m_onStatus) m_onStatus();
                    return true;
                }
            }
        }
        // Cracked password line: "$pkzip$...$/pkzip$:password"
        size_t cp = line.find("$/pkzip$:");
        if (cp != std::string::npos)
        {
            std::string pw = TrimStrHc(line.substr(cp + strlen("$/pkzip$:")));
            if (!pw.empty())
            {
                std::lock_guard<std::mutex> lk(m_statusMutex);
                m_status.found = true;
                m_status.foundPassword = pw;
                m_status.finished = true;
                m_status.running = false;
                if (m_onStatus) m_onStatus();
                return true;
            }
        }
        if (line.rfind("Progress", 0) == 0)
        {
            size_t colon = line.find(':');
            if (colon == std::string::npos) return false;
            size_t slash = line.find('/', colon);
            if (slash == std::string::npos) return false;
            std::string num = TrimStrHc(line.substr(colon + 1, slash - colon - 1));
            num.erase(std::remove(num.begin(), num.end(), ','), num.end());
            uint64_t tried = 0;
            try { tried = std::stoull(num); } catch (...) { return false; }
            std::lock_guard<std::mutex> lk(m_statusMutex);
            if (tried > m_status.guesses) m_status.guesses = tried;
            // First real progress: hashcat finished loading, now cracking.
            if (m_mode == Mode::BruteForce)
                m_status.levelText = BuildLevelText(m_status.guesses);
            else
                m_status.levelText = "사전 탐색 중 (GPU)";
            m_status.statusText = "암호 탐색 중 (GPU)";
            if (m_onStatus) m_onStatus();
            return true;
        }
        if (line.rfind("Speed", 0) == 0)
        {
            size_t colon = line.find(':');
            if (colon == std::string::npos) return false;
            double sp = ParseSpeedText(line.substr(colon + 1));
            if (sp <= 0) return false;
            std::lock_guard<std::mutex> lk(m_statusMutex);
            m_status.speedCps = sp;
            m_status.rateCps = sp;
            if (m_onStatus) m_onStatus();
            return true;
        }
        if (line.rfind("Status", 0) == 0)
        {
            size_t colon = line.find(':');
            if (colon == std::string::npos) return false;
            std::string v = TrimStrHc(line.substr(colon + 1));
            if (v.find("Exhausted") != std::string::npos)
            {
                std::lock_guard<std::mutex> lk(m_statusMutex);
                m_status.finished = true;
                m_status.running = false;
                if (m_onStatus) m_onStatus();
                return true;
            }
            if (v.find("Cracked") != std::string::npos)
            {
                std::lock_guard<std::mutex> lk(m_statusMutex);
                m_status.finished = true;
                m_status.running = false;
                if (m_onStatus) m_onStatus();
                return true;
            }
        }
        return false;
    }

    void HashcatRunner::WorkerMain()
    {
        auto startTime = std::chrono::steady_clock::now();
        // Delete the converted temp wordlist (if any) on every exit path.
        struct TempWordlistCleanup
        {
            std::wstring* path;
            ~TempWordlistCleanup()
            {
                if (path && !path->empty())
                {
                    DeleteFileW(path->c_str());
                    path->clear();
                }
            }
        } tempCleanup{ &m_tempWordlist };
        std::wstring err;
        // Clean hash -> %TEMP%\passbk_hashcat.hash (hashcat wants only the
        // "$pkzip$...$/pkzip$" line, no filename prefix or JtR fields).
        wchar_t tempPath[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, tempPath);
        m_cleanHashFile = std::wstring(tempPath) + L"passbk_hashcat.hash";
        if (!CleanHashForHashcat(m_hashFile, m_cleanHashFile, err))
        {
            std::lock_guard<std::mutex> lk(m_statusMutex);
            m_status.error = err;
            m_status.finished = true;
            m_status.running = false;
            if (m_onStatus) m_onStatus();
            return;
        }
        // EasyCrypt is always mode 1710 (sha512($pass.$salt)); do not
        // ask --identify, which also lists 1720/1730/... for the same
        // hash shape and could pick a wrong salt/password order.
        m_isEzc = IsEzcHash(m_hashFile);
        m_hashcatMode = m_isEzc ? 1710 : DetectMode(m_cleanHashFile);
        if (m_hashcatMode == 0)
        {
            std::lock_guard<std::mutex> lk(m_statusMutex);
            m_status.error = L"이 해시는 hashcat GPU 모드로 풀 수 없습니다. CPU(JtR)로 시도해 주세요.";
            m_status.finished = true;
            m_status.running = false;
            if (m_onStatus) m_onStatus();
            return;
        }
        // EasyCrypt + wordlist: auto-detect a UTF-8 Korean dictionary
        // and convert it to CP949, the bytes EasyCrypt hashed (v1.3.8).
        std::wstring effectiveWordlist = m_wordlistPath;
        if (m_isEzc && m_mode == Mode::Wordlist)
        {
            wchar_t tempPath[MAX_PATH] = {};
            GetTempPathW(MAX_PATH, tempPath);
            m_tempWordlist = std::wstring(tempPath) +
                L"passbk_ezc_wordlist.txt";
            bool converted = false;
            std::wstring wlErr;
            if (!PrepareEzcWordlist(m_wordlistPath, m_tempWordlist,
                    effectiveWordlist, converted, wlErr))
            {
                std::lock_guard<std::mutex> lk(m_statusMutex);
                m_status.error = wlErr;
                m_status.finished = true;
                m_status.running = false;
                if (m_onStatus) m_onStatus();
                return;
            }
            if (converted)
            {
                std::lock_guard<std::mutex> lk(m_statusMutex);
                m_status.levelText =
                    "UTF-8 한글 사전을 CP949로 변환했습니다";
                m_status.statusText =
                    "UTF-8 한글 사전을 CP949로 변환했습니다";
                if (m_onStatus) m_onStatus();
            }
            else
            {
                m_tempWordlist.clear(); // nothing to clean up
            }
        }
        // Session dir (restore/log files live here, keyed by --session).
        m_sessionDir = GetHashcatDir() + L"\\session";
        EnsureDirHc(m_sessionDir);
        DeleteFileW((m_sessionDir + L"\\passbk.restore").c_str());
        DeleteFileW((m_sessionDir + L"\\passbk.log").c_str());
        DeleteFileW((m_sessionDir + L"\\passbk.pot").c_str());
        // Build the command line.
        std::wstring cmd = L"\"" + GetHashcatExe() + L"\" -m " +
            std::to_wstring(m_hashcatMode);
        if (m_mode == Mode::Wordlist)
        {
            cmd += L" -a 0 " + QuoteArg(m_cleanHashFile) + L" " +
                QuoteArg(effectiveWordlist);
        }
        else
        {
            // Custom charset -1 = the literal charset; mask = ?1 x maxLen,
            // with --increment to walk lengths min..max.
            std::wstring csW;
            for (char ch : m_charset) csW.push_back((wchar_t)(unsigned char)ch);
            std::wstring mask;
            for (int i = 0; i < m_maxLen; ++i) mask += L"?1";
            cmd += L" -a 3 -i --increment-min " + std::to_wstring(m_minLen) +
                L" --increment-max " + std::to_wstring(m_maxLen) +
                L" -1 " + QuoteArg(csW) + L" " + QuoteArg(m_cleanHashFile) +
                L" " + QuoteArg(mask);
        }
        if (m_isEzc) cmd += L" --hex-salt";
        cmd += L" --potfile-disable --status --status-timer=2 --session=passbk --quiet";
        // Launch hashcat with a pipe (stdout+stderr merged).
        SECURITY_ATTRIBUTES sa = {};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;
        HANDLE hRead = NULL, hWrite = NULL;
        if (!CreatePipe(&hRead, &hWrite, &sa, 0))
        {
            std::lock_guard<std::mutex> lk(m_statusMutex);
            m_status.error = L"hashcat 실행 파이프를 만들 수 없습니다.";
            m_status.finished = true;
            m_status.running = false;
            if (m_onStatus) m_onStatus();
            return;
        }
        SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW si = {};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = hWrite;
        si.hStdError = hWrite;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        PROCESS_INFORMATION pi = {};
        std::wstring cmdBuf = cmd;
        BOOL ok = CreateProcessW(NULL, cmdBuf.data(), NULL, NULL, TRUE,
            CREATE_NO_WINDOW, NULL, m_sessionDir.c_str(), &si, &pi);
        CloseHandle(hWrite);
        if (!ok)
        {
            CloseHandle(hRead);
            std::lock_guard<std::mutex> lk(m_statusMutex);
            m_status.error = L"hashcat을 실행할 수 없습니다: " +
                LastErrorStringHc(GetLastError());
            m_status.finished = true;
            m_status.running = false;
            if (m_onStatus) m_onStatus();
            return;
        }
        m_hashcatProcess = pi.hProcess;
        std::string lineBuf;
        std::string allOut;
        char buf[4096];
        DWORD n = 0;
        uint64_t lastElapsed = 0;
        while (true)
        {
            if (m_stop.load())
            {
                TerminateProcess(pi.hProcess, 1);
                break;
            }
            DWORD avail = 0;
            while (PeekNamedPipe(hRead, NULL, 0, NULL, &avail, NULL) && avail > 0)
            {
                DWORD toRead = avail > sizeof(buf) ? sizeof(buf) : avail;
                if (!ReadFile(hRead, buf, toRead, &n, NULL) || n == 0) break;
                allOut.append(buf, n);
                lineBuf.append(buf, n);
                size_t pos = 0;
                while ((pos = lineBuf.find('\n')) != std::string::npos)
                {
                    std::string line = lineBuf.substr(0, pos);
                    lineBuf.erase(0, pos + 1);
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    ParseStatusLine(line);
                }
            }
            if (WaitForSingleObject(pi.hProcess, 50) == WAIT_OBJECT_0) break;
            // Elapsed display (1s throttle). hashcat's Progress gives the
            // real tried count, so the level comes from ParseStatusLine.
            auto now = std::chrono::steady_clock::now();
            uint64_t elapsed = (uint64_t)std::chrono::duration_cast<std::chrono::seconds>(now - startTime).count();
            if (elapsed != lastElapsed)
            {
                lastElapsed = elapsed;
                std::lock_guard<std::mutex> lk(m_statusMutex);
                m_status.elapsedSec = elapsed;
                if (m_onStatus) m_onStatus();
            }
        }
        // Drain remaining output.
        while (true)
        {
            DWORD avail = 0;
            if (!PeekNamedPipe(hRead, NULL, 0, NULL, &avail, NULL) || avail == 0) break;
            if (!ReadFile(hRead, buf, sizeof(buf) > avail ? avail : sizeof(buf), &n, NULL) || n == 0) break;
            allOut.append(buf, n);
            lineBuf.append(buf, n);
            size_t pos = 0;
            while ((pos = lineBuf.find('\n')) != std::string::npos)
            {
                std::string line = lineBuf.substr(0, pos);
                lineBuf.erase(0, pos + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                ParseStatusLine(line);
            }
        }
        if (!lineBuf.empty()) ParseStatusLine(lineBuf);
        CloseHandle(hRead);
        DWORD exitCode = 0;
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &exitCode);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        m_hashcatProcess = NULL;
        {
            std::lock_guard<std::mutex> lk(m_statusMutex);
            auto now = std::chrono::steady_clock::now();
            m_status.elapsedSec = (uint64_t)std::chrono::duration_cast<std::chrono::seconds>(now - startTime).count();
            // Final scan for the cracked password (hashcat prints
            // "$pkzip$...$/pkzip$:password" when it cracks; Office prints
            // "$office$*...:password" / "$oldoffice$*...:password").
            if (!m_status.found)
            {
                size_t cp = allOut.find("$/pkzip$:");
                if (cp != std::string::npos)
                {
                    size_t eol = allOut.find('\n', cp);
                    std::string pw = allOut.substr(cp + strlen("$/pkzip$:"),
                        eol == std::string::npos ? std::string::npos : eol - cp - strlen("$/pkzip$:"));
                    pw = TrimStrHc(pw);
                    if (!pw.empty())
                    {
                        m_status.found = true;
                        m_status.foundPassword = pw;
                    }
                }
                // EasyCrypt: "<sha512hex>:<salthex>:<password>" line.
                if (!m_status.found && m_isEzc)
                {
                    std::istringstream lines(allOut);
                    std::string oline;
                    while (std::getline(lines, oline))
                    {
                        if (!oline.empty() && oline.back() == '\r')
                            oline.pop_back();
                        std::string pw;
                        if (TryParseEzcCrackedLine(oline, pw))
                        {
                            m_status.found = true;
                            m_status.foundPassword = pw;
                            break;
                        }
                    }
                }
                // Office: "$office$*...:password" (hash has no ':', so the
                // password is after the last ':' on that line).
                if (!m_status.found)
                {
                    size_t ob = allOut.find("$office$");
                    if (ob == std::string::npos) ob = allOut.find("$oldoffice$");
                    if (ob == std::string::npos) ob = allOut.find("$odf$");
                    if (ob != std::string::npos)
                    {
                        size_t eol = allOut.find('\n', ob);
                        std::string oline = allOut.substr(ob,
                            eol == std::string::npos ? std::string::npos : eol - ob);
                        size_t ocp = oline.rfind(':');
                        if (ocp != std::string::npos && ocp + 1 < oline.size())
                        {
                            std::string pw = TrimStrHc(oline.substr(ocp + 1));
                            if (!pw.empty())
                            {
                                m_status.found = true;
                                m_status.foundPassword = pw;
                            }
                        }
                    }
                }
            }
            if (m_stop.load())
            {
                m_status.running = false;
            }
            else
            {
                m_status.finished = true;
                m_status.running = false;
                if (!m_status.found && m_status.error.empty() && exitCode != 0)
                {
                    // hashcat exits non-zero on "no password found" only when
                    // it truly exhausts; the status line already marks
                    // Exhausted. A non-zero exit with no found password and
                    // no status is treated as exhausted, not an error.
                }
            }
            if (m_onStatus) m_onStatus();
        }
    }
}
