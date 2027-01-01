#include "JohnCracker.h"

#include <shlobj.h>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <vector>
#include "HttpDownload.h"
#include "SevenZipHelper.h"
#include <objbase.h>
#pragma comment(lib, "ole32.lib")
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")

namespace PassBk
{
    const wchar_t* JohnCracker::kJtrUrl =
        L"https://github.com/openwall/john-packages/releases/download/v1.9.1-ce/winX64_1_JtR.7z";
    const wchar_t* JohnCracker::kPerlUrl =
        L"https://strawberryperl.com/download/5.16.3.1/strawberry-perl-5.16.3.1-64bit-portable.zip";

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
            size_t pos = dir.find(L'\\', 3);
            while (pos != std::wstring::npos)
            {
                CreateDirectoryW(dir.substr(0, pos).c_str(), NULL);
                pos = dir.find(L'\\', pos + 1);
            }
            return CreateDirectoryW(dir.c_str(), NULL) ||
                GetFileAttributesW(dir.c_str()) != INVALID_FILE_ATTRIBUTES;
        }

        std::string WstrToUtf8(const std::wstring& s)
        {
            if (s.empty()) return {};
            int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, NULL, 0, NULL, NULL);
            std::string out((size_t)n - 1, '\0');
            WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, out.data(), n, NULL, NULL);
            return out;
        }

        std::wstring LowerExt(const std::wstring& path)
        {
            size_t dot = path.find_last_of(L'.');
            if (dot == std::wstring::npos) return L"";
            std::wstring ext = path.substr(dot);
            for (auto& c : ext) c = towlower(c);
            return ext;
        }

        std::wstring LastErrorString(DWORD err)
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

        bool WriteTextFile(const std::wstring& path, const std::string& text)
        {
            std::ofstream f(path, std::ios::binary | std::ios::trunc);
            if (!f) return false;
            f << text;
            return f.good();
        }

        std::string ReadTextFile(const std::wstring& path)
        {
            std::ifstream f(path, std::ios::binary);
            if (!f) return {};
            std::ostringstream ss;
            ss << f.rdbuf();
            return ss.str();
        }

        std::string TrimStr(const std::string& s)
        {
            size_t a = s.find_first_not_of(" \t\r\n");
            if (a == std::string::npos) return {};
            size_t b = s.find_last_not_of(" \t\r\n");
            return s.substr(a, b - a + 1);
        }

        bool DeleteDirectoryRecursive(const std::wstring& dir)
        {
            std::wstring pattern = dir + L"\\*";
            WIN32_FIND_DATAW fd = {};
            HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE)
                return RemoveDirectoryW(dir.c_str()) != 0;
            do
            {
                if (wcscmp(fd.cFileName, L".") == 0 ||
                    wcscmp(fd.cFileName, L"..") == 0) continue;
                std::wstring child = dir + L"\\" + fd.cFileName;
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                    DeleteDirectoryRecursive(child);
                else
                {
                    SetFileAttributesW(child.c_str(), FILE_ATTRIBUTE_NORMAL);
                    DeleteFileW(child.c_str());
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
            return RemoveDirectoryW(dir.c_str()) != 0;
        }
    }

    std::wstring JohnCracker::GetJohnDir()
    {
        wchar_t appData[MAX_PATH] = {};
        SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, appData);
        std::wstring base = appData;
        base += L"\\PassBk";
        // 이름 변경(PassBreak -> PassBk, v1.1.1) 1회 마이그레이션:
        // 새 위치에 JtR이 없고 옛 위치에 있으면 John/Wordlists를 옮긴다.
        // (새 폴더가 이미 비어 있게 만들어진 경우에도 동작해야 한다.)
        std::wstring oldBase = std::wstring(appData) + L"\\PassBreak";
        if (!FileExists(base + L"\\John\\JtR\\run\\john.exe") &&
            FileExists(oldBase + L"\\John\\JtR\\run\\john.exe"))
        {
            DeleteDirectoryRecursive(base + L"\\John");
            DeleteDirectoryRecursive(base + L"\\Wordlists");
            MoveFileW((oldBase + L"\\John").c_str(), (base + L"\\John").c_str());
            MoveFileW((oldBase + L"\\Wordlists").c_str(),
                (base + L"\\Wordlists").c_str());
            RemoveDirectoryW(oldBase.c_str());
        }
        std::wstring dir = base + L"\\John";
        EnsureDir(dir);
        return dir;
    }

    std::wstring JohnCracker::GetJohnRunDir()
    {
        return GetJohnDir() + L"\\JtR\\run";
    }

    std::wstring JohnCracker::GetJohnExe()
    {
        return GetJohnRunDir() + L"\\john.exe";
    }

    std::wstring JohnCracker::GetPerlDir()
    {
        return GetJohnDir() + L"\\perl";
    }

    bool JohnCracker::IsJohnInstalled()
    {
        return FileExists(GetJohnExe());
    }

    bool JohnCracker::EnsureJohnInstalled(const ProgressCallback& onProgress,
        std::wstring& outError, const std::atomic<bool>* cancel)
    {
        if (IsJohnInstalled()) return true;
        std::wstring dir = GetJohnDir();
        std::wstring tmpArc = dir + L"\\winX64_1_JtR.7z";
        if (!HttpDownload::Download(kJtrUrl, tmpArc, onProgress, outError, cancel))
            return false;
        std::wstring err;
        bool ok = SevenZipHelper::ExtractAll(tmpArc, dir, &err);
        DeleteFileW(tmpArc.c_str());
        if (!ok)
        {
            outError = L"John the Ripper 압축 해제에 실패했습니다: " + err;
            return false;
        }
        if (!IsJohnInstalled())
        {
            outError = L"John the Ripper를 찾을 수 없습니다 (john.exe).";
            return false;
        }
        WriteTextFile(GetJohnDir() + L"\\version.txt", "v1.9.1-ce");
        return true;
    }

    bool JohnCracker::EnsurePerlInstalled(const ProgressCallback& onProgress,
        std::wstring& outError, const std::atomic<bool>* cancel)
    {
        std::wstring shell = GetPerlDir() + L"\\portableshell.bat";
        if (FileExists(shell)) return true;
        std::wstring dir = GetJohnDir();
        std::wstring tmpZip = dir + L"\\perlportable.zip";
        if (!HttpDownload::Download(kPerlUrl, tmpZip, onProgress, outError, cancel))
            return false;
        std::wstring err;
        bool ok = SevenZipHelper::ExtractAll(tmpZip, GetPerlDir(), &err);
        DeleteFileW(tmpZip.c_str());
        if (!ok)
        {
            outError = L"Perl 압축 해제에 실패했습니다: " + err;
            return false;
        }
        if (!FileExists(shell))
        {
            outError = L"Perl을 찾을 수 없습니다 (portableshell.bat).";
            return false;
        }
        return true;
    }

    std::string JohnCracker::GetInstalledVersion()
    {
        if (!IsJohnInstalled()) return {};
        std::wstring vf = GetJohnDir() + L"\\version.txt";
        std::string v = TrimStr(ReadTextFile(vf));
        if (v.empty())
        {
            // version.txt가 없던 시절에 설치된 것은 v1.9.1-ce
            // (PassBk가 받아온 유일한 릴리즈).
            v = "v1.9.1-ce";
            WriteTextFile(vf, v);
        }
        return v;
    }

    bool JohnCracker::CheckForUpdate(std::string& outLatestTag,
        std::wstring& outDownloadUrl, std::wstring& outError)
    {
        outLatestTag.clear();
        outDownloadUrl.clear();
        std::string body;
        std::wstring err;
        if (!HttpDownload::DownloadToString(
            L"https://api.github.com/repos/openwall/john-packages/releases/latest",
            body, err))
        {
            outError = L"최신 버전 확인에 실패했습니다: " + err;
            return false;
        }
        // GitHub API는 공백 없는 compact JSON을 반환한다
        // ("tag_name":"v1.9.1-ce") — 콜론 뒤 공백을 가정하면 안 된다.
        auto readJsonString = [&](size_t keyPos, std::string& out) -> bool
        {
            size_t c = body.find(':', keyPos);
            if (c == std::string::npos) return false;
            ++c;
            while (c < body.size() && (body[c] == ' ' || body[c] == '\t')) ++c;
            if (c >= body.size() || body[c] != '"') return false;
            ++c;
            size_t e = body.find('"', c);
            if (e == std::string::npos) return false;
            out = body.substr(c, e - c);
            return true;
        };
        size_t tp = body.find("\"tag_name\"");
        if (tp == std::string::npos || !readJsonString(tp, outLatestTag))
        {
            outError = L"최신 버전 정보를 읽을 수 없습니다.";
            return false;
        }
        // winX64_1_JtR.7z 에셋을 찾고 그 browser_download_url을 읽는다.
        const std::string assetName = "\"winX64_1_JtR.7z\"";
        size_t ap = body.find(assetName);
        if (ap == std::string::npos)
        {
            outError = L"Windows용 설치 파일을 찾을 수 없습니다.";
            return false;
        }
        size_t up = body.find("\"browser_download_url\"", ap);
        std::string urlUtf8;
        if (up == std::string::npos || !readJsonString(up, urlUtf8))
        {
            outError = L"Windows용 설치 파일 주소를 찾을 수 없습니다.";
            return false;
        }
        int n = MultiByteToWideChar(CP_UTF8, 0, urlUtf8.c_str(), -1, NULL, 0);
        if (n <= 0)
        {
            outError = L"Windows용 설치 파일 주소를 읽을 수 없습니다.";
            return false;
        }
        outDownloadUrl.resize((size_t)n - 1);
        MultiByteToWideChar(CP_UTF8, 0, urlUtf8.c_str(), -1, outDownloadUrl.data(), n);
        return true;
    }

    bool JohnCracker::UpdateJohn(const std::string& tag,
        const std::wstring& downloadUrl, const ProgressCallback& onProgress,
        std::wstring& outError, const std::atomic<bool>* cancel)
    {
        std::wstring dir = GetJohnDir();
        std::wstring tmpArc = dir + L"\\update.7z";
        std::wstring tmpDir = dir + L"\\update_tmp";
        std::wstring jtrDir = dir + L"\\JtR";
        std::wstring oldDir = dir + L"\\JtR.old";

        if (!HttpDownload::Download(downloadUrl, tmpArc, onProgress, outError, cancel))
            return false;

        DeleteDirectoryRecursive(tmpDir);
        std::wstring err;
        bool ok = SevenZipHelper::ExtractAll(tmpArc, tmpDir, &err);
        DeleteFileW(tmpArc.c_str());
        if (!ok)
        {
            outError = L"업데이트 압축 해제에 실패했습니다: " + err;
            DeleteDirectoryRecursive(tmpDir);
            return false;
        }
        std::wstring newJtr = tmpDir + L"\\JtR";
        if (!FileExists(newJtr + L"\\run\\john.exe"))
        {
            outError = L"업데이트 파일에 john.exe가 없습니다.";
            DeleteDirectoryRecursive(tmpDir);
            return false;
        }

        // 찾은 암호 기록(john.pot) + 세션 파일(.rec/.log)은 보존한다.
        std::wstring runDir = jtrDir + L"\\run";
        std::vector<std::wstring> keep = { L"john.pot" };
        {
            std::wstring pat = runDir + L"\\*";
            WIN32_FIND_DATAW fd = {};
            HANDLE h = FindFirstFileW(pat.c_str(), &fd);
            if (h != INVALID_HANDLE_VALUE)
            {
                do
                {
                    std::wstring name = fd.cFileName;
                    if (name.size() > 4)
                    {
                        std::wstring ext = name.substr(name.size() - 4);
                        for (auto& c : ext) c = towlower(c);
                        if (ext == L".rec" || ext == L".log") keep.push_back(name);
                    }
                } while (FindNextFileW(h, &fd));
                FindClose(h);
            }
        }

        // 교체: JtR -> JtR.old, 새 JtR -> JtR.
        DeleteDirectoryRecursive(oldDir);
        if (GetFileAttributesW(jtrDir.c_str()) != INVALID_FILE_ATTRIBUTES)
        {
            if (!MoveFileW(jtrDir.c_str(), oldDir.c_str()))
            {
                outError = L"기존 John the Ripper를 이동할 수 없습니다 "
                    L"(실행 중인지 확인하세요): " + LastErrorString(GetLastError());
                DeleteDirectoryRecursive(tmpDir);
                return false;
            }
        }
        if (!MoveFileW(newJtr.c_str(), jtrDir.c_str()))
        {
            outError = L"새 John the Ripper를 설치할 수 없습니다: " +
                LastErrorString(GetLastError());
            MoveFileW(oldDir.c_str(), jtrDir.c_str());  // 롤백
            DeleteDirectoryRecursive(tmpDir);
            return false;
        }
        std::wstring newRun = jtrDir + L"\\run";
        for (const auto& name : keep)
            CopyFileW((oldDir + L"\\run\\" + name).c_str(),
                (newRun + L"\\" + name).c_str(), FALSE);
        DeleteDirectoryRecursive(oldDir);
        DeleteDirectoryRecursive(tmpDir);
        WriteTextFile(dir + L"\\version.txt", tag);
        return true;
    }

    bool JohnCracker::RunCapture(const std::wstring& cmd, std::string& outStdout,
        DWORD& outExitCode, const std::atomic<bool>* cancel)
    {
        outStdout.clear();
        outExitCode = 0;
        SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
        HANDLE hRead = NULL, hWrite = NULL;
        if (!CreatePipe(&hRead, &hWrite, &sa, 0)) return false;
        SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

        // NOTE (2026-12-02, v1.1.3): stderr must NOT share the stdout pipe.
        // zip2john writes diagnostics to stderr ("ver 2.0 efh ... PKZIP Encr:
        // ...", "If that is not the case, the hash may be uncrackable..."),
        // and the merged stream was written verbatim into the hash file.
        // The garbage lines split the real hash, so JtR never tried the real
        // password (0 guesses) and --show reported a phantom "NO PASSWORD"
        // entry instead. stderr goes to NUL; only stdout is captured.
        HANDLE hNull = CreateFileW(L"NUL", GENERIC_WRITE, 0, &sa, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL, NULL);
        STARTUPINFOW si = { sizeof(si) };
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        si.hStdOutput = hWrite;
        si.hStdError = (hNull != INVALID_HANDLE_VALUE) ? hNull : hWrite;
        PROCESS_INFORMATION pi = { 0 };
        std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
        cmdBuf.push_back(L'\0');
        BOOL ok = CreateProcessW(NULL, cmdBuf.data(), NULL, NULL, TRUE,
            CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
        CloseHandle(hWrite);
        if (hNull != INVALID_HANDLE_VALUE) CloseHandle(hNull);
        if (!ok) { CloseHandle(hRead); return false; }

        char buf[4096];
        DWORD read = 0;
        while (true)
        {
            if (cancel && cancel->load()) { TerminateProcess(pi.hProcess, 1); break; }
            DWORD avail = 0;
            while (PeekNamedPipe(hRead, NULL, 0, NULL, &avail, NULL) && avail > 0)
            {
                if (ReadFile(hRead, buf, sizeof(buf) - 1, &read, NULL) && read > 0)
                    outStdout.append(buf, read);
                else break;
            }
            if (WaitForSingleObject(pi.hProcess, 30) == WAIT_OBJECT_0)
            {
                while (PeekNamedPipe(hRead, NULL, 0, NULL, &avail, NULL) && avail > 0)
                {
                    if (ReadFile(hRead, buf, sizeof(buf) - 1, &read, NULL) && read > 0)
                        outStdout.append(buf, read);
                    else break;
                }
                break;
            }
        }
        GetExitCodeProcess(pi.hProcess, &outExitCode);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        CloseHandle(hRead);
        return true;
    }

    namespace
    {
        // ---- Native Office hash extraction (no Python) ----
        // An encrypted Office file (.xlsx/.xls with a password) is an OLE
        // compound document holding an "EncryptionInfo" stream. Windows'
        // built-in StgOpenStorage reads that stream, so no Python and no
        // custom CFB parser are needed. This mirrors JtR office2john.py
        // (process_new_office + xml_metadata_parser) but in C++.
        //
        // Agile (Office 2010/2013, major 4 minor 4, flags 0x40): the
        // EncryptionInfo payload (after the 8-byte version/flags header) is
        // XML; the <p:encryptedKey> element carries spinCount, keyBits,
        // saltSize, hashAlgorithm (SHA1 -> 2010, SHA512 -> 2013) and the
        // base64 saltValue / encryptedVerifierHashInput /
        // encryptedVerifierHashValue. Hash:
        //   $office$*<ver>*<spin>*<keyBits>*<saltSize>*<saltHex>
        //            *<verifierInputHex>*<verifierHashHex[0:64]>
        // Office 2007 (CryptoAPI binary header): the payload is a binary
        // header (headerLength + fields + CSPName) followed by the verifier.
        // Hash:
        //   $office$*2007*<verifierHashSize>*<keySize>*<saltSize>*<saltHex>
        //            *<verifierHex>*<verifierHashHex[0:64]>
        // Legacy .xls (RC4, no EncryptionInfo stream) is handled by
        // ExtractOfficeHashRc4 below (Workbook FILEPASS record).

        int B64Val(char c)
        {
            if (c >= 'A' && c <= 'Z') return c - 'A';
            if (c >= 'a' && c <= 'z') return c - 'a' + 26;
            if (c >= '0' && c <= '9') return c - '0' + 52;
            if (c == '+') return 62;
            if (c == '/') return 63;
            return -1;
        }

        std::vector<unsigned char> Base64Decode(const std::string& in)
        {
            std::vector<unsigned char> out;
            int acc = 0, nbits = 0;
            for (char c : in)
            {
                if (c == '=' || c == '\r' || c == '\n' || c == ' ' || c == '\t') continue;
                int v = B64Val(c);
                if (v < 0) continue;
                acc = (acc << 6) | v;
                nbits += 6;
                if (nbits >= 8)
                {
                    nbits -= 8;
                    out.push_back((unsigned char)((acc >> nbits) & 0xFF));
                }
            }
            return out;
        }

        std::string HexEncode(const unsigned char* data, size_t len)
        {
            static const char* hexd = "0123456789abcdef";
            std::string out;
            out.reserve(len * 2);
            for (size_t i = 0; i < len; ++i)
            {
                out.push_back(hexd[data[i] >> 4]);
                out.push_back(hexd[data[i] & 0xF]);
            }
            return out;
        }

        // Read attr="value" from an XML element tag. Searches for
        // attr="..." starting at (and after) tagPos. Returns false when
        // the attribute is absent.
        bool XmlAttr(const std::string& xml, size_t tagPos,
            const char* attr, std::string& outVal)
        {
            std::string pat = std::string(attr) + "=\"";
            size_t p = xml.find(pat, tagPos);
            if (p == std::string::npos) return false;
            size_t v0 = p + pat.size();
            size_t v1 = xml.find('"', v0);
            if (v1 == std::string::npos) return false;
            outVal = xml.substr(v0, v1 - v0);
            return true;
        }

        uint16_t ReadU16(const unsigned char* p)
        {
            return (uint16_t)(p[0] | (p[1] << 8));
        }

        uint32_t ReadU32(const unsigned char* p)
        {
            return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
        }

        // Build the $office$ hash from an Agile EncryptionInfo payload.
        // payload points just past the 8-byte version/flags header.
        bool BuildAgileHash(const std::string& xml, std::string& outHash)
        {
            // The <p:encryptedKey ... /> element holds the parameters.
            // (There is also a <keyData> saltValue; the encryptedKey one
            // is the one that matters, so anchor the search on the
            // encryptedKey element, not on the first saltValue.)
            size_t ek = xml.find("encryptedKey");
            if (ek == std::string::npos) return false;
            // Skip the "<keyEncryptor" wrapper: find the element tag that
            // actually carries spinCount.
            size_t sc = xml.find("spinCount", ek);
            if (sc == std::string::npos) return false;
            std::string spin, saltSizeS, keyBitsS, hashAlg, saltB64,
                verInB64, verHashB64;
            if (!XmlAttr(xml, ek, "spinCount", spin)) return false;
            if (!XmlAttr(xml, ek, "saltSize", saltSizeS)) return false;
            if (!XmlAttr(xml, ek, "keyBits", keyBitsS)) return false;
            if (!XmlAttr(xml, ek, "hashAlgorithm", hashAlg)) return false;
            if (!XmlAttr(xml, ek, "saltValue", saltB64)) return false;
            if (!XmlAttr(xml, ek, "encryptedVerifierHashInput", verInB64)) return false;
            if (!XmlAttr(xml, ek, "encryptedVerifierHashValue", verHashB64)) return false;
            int version = 0;
            if (hashAlg == "SHA1") version = 2010;
            else if (hashAlg == "SHA512") version = 2013;
            else return false;
            std::vector<unsigned char> salt = Base64Decode(saltB64);
            std::vector<unsigned char> verIn = Base64Decode(verInB64);
            std::vector<unsigned char> verHash = Base64Decode(verHashB64);
            if (salt.empty() || verIn.empty() || verHash.empty()) return false;
            std::string verHashHex = HexEncode(verHash.data(), verHash.size());
            if (verHashHex.size() > 64) verHashHex = verHashHex.substr(0, 64);
            outHash = "$office$*" + std::to_string(version) + "*" + spin +
                "*" + keyBitsS + "*" + saltSizeS + "*" +
                HexEncode(salt.data(), salt.size()) + "*" +
                HexEncode(verIn.data(), verIn.size()) + "*" + verHashHex;
            return true;
        }

        // Build the $office$ hash from an Office 2007 CryptoAPI binary
        // EncryptionInfo payload (payload = bytes after the 8-byte header).
        bool Build2007Hash(const unsigned char* p, size_t len, std::string& outHash)
        {
            if (len < 4) return false;
            uint32_t headerLength = ReadU32(p);
            size_t pos = 4;
            // 8 x 4-byte fields follow (skipFlags, sizeExtra, algId,
            // algHashId, keySize, providerType, unused, unused); the
            // remaining headerLength bytes are the CSPName.
            if (len < pos + 32) return false;
            // keySize is the 5th field (offset 4 + 4*4 = 20 from payload).
            uint32_t keySize = ReadU32(p + 20);
            if (headerLength < 32) return false;
            size_t cspLen = (size_t)headerLength - 32;
            pos += 32;
            if (len < pos + cspLen + 4 + 16 + 16 + 4) return false;
            pos += cspLen;
            uint32_t saltSize = ReadU32(p + pos); pos += 4;
            if (saltSize != 16) return false;
            if (len < pos + saltSize + 16 + 4) return false;
            const unsigned char* salt = p + pos; pos += saltSize;
            const unsigned char* verifier = p + pos; pos += 16;
            uint32_t verifierHashSize = ReadU32(p + pos); pos += 4;
            if (len < pos + verifierHashSize) return false;
            const unsigned char* verifierHash = p + pos;
            std::string vhHex = HexEncode(verifierHash, verifierHashSize);
            if (vhHex.size() > 64) vhHex = vhHex.substr(0, 64);
            outHash = "$office$*2007*" + std::to_string(verifierHashSize) +
                "*" + std::to_string(keySize) + "*" +
                std::to_string(saltSize) + "*" +
                HexEncode(salt, saltSize) + "*" +
                HexEncode(verifier, 16) + "*" + vhHex;
            return true;
        }
    }

    namespace
    {
        // Read an OLE stream by name via Windows structured storage.
        // Returns false when the storage/stream cannot be opened.
        bool ReadOleStream(IStorage* st, const wchar_t* name,
            std::vector<unsigned char>& out,
            size_t maxBytes = (size_t)16 * 1024 * 1024)
        {
            IStream* s = NULL;
            HRESULT hr = st->OpenStream(name, NULL,
                STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &s);
            if (FAILED(hr) || !s) return false;
            STATSTG stg = {};
            if (FAILED(s->Stat(&stg, STATFLAG_NONAME)) ||
                stg.cbSize.QuadPart == 0 || stg.cbSize.QuadPart > (ULONGLONG)maxBytes)
            {
                s->Release();
                return false;
            }
            out.resize((size_t)stg.cbSize.QuadPart);
            ULONG got = 0;
            hr = s->Read(out.data(), (ULONG)out.size(), &got);
            s->Release();
            if (FAILED(hr) || got != out.size()) return false;
            return true;
        }

        // ---- Legacy Office (doc/xls/ppt, RC4) hash extraction ----
        // Mirrors office2john.py (find_rc4_passinfo_xls/doc/ppt):
        //  - simple RC4 + MD5 (40-bit): $oldoffice$0 (Excel) / $1 (Word)
        //  - RC4 CryptoAPI + SHA-1: $oldoffice$3 (40-bit) / $4 (128-bit)
        //    / $5 (56-bit, John only -- hashcat has no mode for it)
        // XOR obfuscation has no crackable hash and is reported as such.

        std::string OldOfficeHash(int typ, const unsigned char* salt,
            const unsigned char* verifier, const unsigned char* verifierHash,
            size_t verifierHashLen,
            const unsigned char* secondBlock = NULL)
        {
            std::string h = "$oldoffice$" + std::to_string(typ) + "*" +
                HexEncode(salt, 16) + "*" + HexEncode(verifier, 16) + "*" +
                HexEncode(verifierHash, verifierHashLen);
            if (typ == 3 && secondBlock)
                h += "*" + HexEncode(secondBlock, 32);
            return h;
        }

        // Parse an RC4 CryptoAPI encryption header (MS-OFFCRYPTO 2.3.5).
        // p points at vMajor. On success typ/salt/verifier/verifierHash
        // point into p and endOffset is the offset just past the
        // verifier hash. secondBlockSource/secondBlockOffset locate the
        // 32 ciphertext bytes appended for type 3 (40-bit) hashes.
        bool ParseCryptoApiHeader(const unsigned char* p, size_t len,
            int& typ, const unsigned char*& salt,
            const unsigned char*& verifier,
            const unsigned char*& verifierHash, size_t& endOffset,
            std::wstring& outError)
        {
            if (len < 44) return false;
            uint16_t vMajor = ReadU16(p);
            uint16_t vMinor = ReadU16(p + 2);
            if (vMajor < 2 || vMajor > 4 || vMinor != 2) return false;
            uint32_t headerLength = ReadU32(p + 8);
            if (headerLength < 32) return false;
            uint32_t algId = ReadU32(p + 20);
            uint32_t algHashId = ReadU32(p + 24);
            uint32_t keySize = ReadU32(p + 28);
            if (algId != 0x6801 || algHashId != 0x8004)
            {
                outError = L"지원하지 않는 구형 Office 암호화 알고리즘입니다.";
                return false;
            }
            if (keySize == 0 || keySize == 40) typ = 3;
            else if (keySize == 56) typ = 5;
            else if (keySize == 128) typ = 4;
            else
            {
                outError = L"지원하지 않는 구형 Office 키 크기입니다 (" +
                    std::to_wstring(keySize) + L"비트).";
                return false;
            }
            size_t pos = 12 + (size_t)headerLength;
            if (len < pos + 4 + 16 + 16 + 4) return false;
            uint32_t saltSize = ReadU32(p + pos); pos += 4;
            if (saltSize != 16) return false;
            if (len < pos + saltSize + 16 + 4) return false;
            salt = p + pos; pos += saltSize;
            verifier = p + pos; pos += 16;
            uint32_t verifierHashSize = ReadU32(p + pos); pos += 4;
            if (verifierHashSize != 20) return false;
            if (len < pos + verifierHashSize) return false;
            verifierHash = p + pos; pos += verifierHashSize;
            endOffset = pos;
            return true;
        }

        // Legacy .xls: scan the Workbook / Book stream for the FILEPASS
        // record (BIFF type 0x2f). Handles simple RC4 and the CryptoAPI
        // variant (the latter was rejected before v1.4.0).
        bool ExtractXlsLegacyHash(const std::vector<unsigned char>& wb,
            std::string& outHash, std::wstring& outError)
        {
            size_t pos = 0;
            while (pos + 4 <= wb.size())
            {
                uint16_t type = ReadU16(wb.data() + pos);
                uint16_t len = ReadU16(wb.data() + pos + 2);
                pos += 4;
                if (pos + len > wb.size()) break;
                if (type == 0x2f) // FILEPASS
                {
                    const unsigned char* d = wb.data() + pos;
                    if (len == 4 || (len >= 6 && d[0] == 0 && d[1] == 0))
                    {
                        outError = L"XOR 난독화 방식의 구형 엑셀 파일입니다. 암호 찾기로 풀 수 있는 형식이 아닙니다.";
                        return false;
                    }
                    if (len >= 54 && d[0] == 1 && d[1] == 0 && d[2] == 1 &&
                        d[3] == 0 && d[4] == 1 && d[5] == 0)
                    {
                        // Simple RC4 header: salt(16) verifier(16) hash(16)
                        outHash = OldOfficeHash(0, d + 6, d + 22, d + 38, 16);
                        return true;
                    }
                    if (len >= 6 && d[0] == 1 && d[1] == 0)
                    {
                        int typ = 0;
                        const unsigned char *salt, *verifier, *vhash;
                        size_t endOffset = 0;
                        if (ParseCryptoApiHeader(d + 2, len - 2, typ,
                                salt, verifier, vhash, endOffset, outError))
                        {
                            const unsigned char* second =
                                (typ == 3 && wb.size() >= 1056)
                                    ? wb.data() + 1024 : NULL;
                            outHash = OldOfficeHash(typ, salt, verifier,
                                vhash, 20, second);
                            return true;
                        }
                        if (outError.empty())
                            outError = L"구형 엑셀(RC4 CryptoAPI) 해시를 읽을 수 없습니다.";
                        return false;
                    }
                    outError = L"구형 엑셀 암호화 형식을 읽을 수 없습니다.";
                    return false;
                }
                pos += len;
            }
            outError = L"암호가 걸려 있지 않은 엑셀 파일입니다.";
            return false;
        }

        // Legacy .doc: FIB in the WordDocument stream says whether the
        // document is encrypted and which table stream (0Table/1Table)
        // starts with the encryption header.
        bool ExtractDocLegacyHash(IStorage* st,
            const std::vector<unsigned char>& wordDoc,
            std::string& outHash, std::wstring& outError)
        {
            if (wordDoc.size() < 32 || ReadU16(wordDoc.data()) != 0xA5EC)
            {
                outError = L"워드 문서 형식을 읽을 수 없습니다.";
                return false;
            }
            unsigned char flags = wordDoc[11];
            bool fEncrypted = (flags & 1) != 0;
            bool fWhichTblStm = (flags & 2) != 0;
            bool fObfuscated = (flags & 128) != 0;
            if (!fEncrypted)
            {
                outError = L"암호가 걸려 있지 않은 워드 파일입니다.";
                return false;
            }
            if (fObfuscated)
            {
                outError = L"XOR 난독화 방식의 구형 워드 파일입니다. 암호 찾기로 풀 수 있는 형식이 아닙니다.";
                return false;
            }
            std::vector<unsigned char> table;
            if (!ReadOleStream(st, fWhichTblStm ? L"1Table" : L"0Table",
                    table, (size_t)256 * 1024 * 1024))
            {
                outError = L"워드 테이블 스트림을 읽을 수 없습니다.";
                return false;
            }
            if (table.size() < 52)
            {
                outError = L"구형 워드 암호화 정보를 읽을 수 없습니다.";
                return false;
            }
            uint16_t vMajor = ReadU16(table.data());
            uint16_t vMinor = ReadU16(table.data() + 2);
            if (vMajor == 1 && vMinor == 1)
            {
                // Simple RC4: salt(16) verifier(16) hash(16) at offset 4.
                outHash = OldOfficeHash(1, table.data() + 4,
                    table.data() + 20, table.data() + 36, 16);
                return true;
            }
            int typ = 0;
            const unsigned char *salt, *verifier, *vhash;
            size_t endOffset = 0;
            if (ParseCryptoApiHeader(table.data(), table.size(), typ,
                    salt, verifier, vhash, endOffset, outError))
            {
                const unsigned char* second =
                    (typ == 3 && table.size() >= 544)
                        ? table.data() + 512 : NULL;
                outHash = OldOfficeHash(typ, salt, verifier, vhash, 20,
                    second);
                return true;
            }
            if (outError.empty())
                outError = L"구형 워드(RC4) 해시를 읽을 수 없습니다.";
            return false;
        }

        // Legacy .ppt: only RC4 CryptoAPI exists. The encryption header
        // is the CryptSession10Container record reached via
        // Current User -> UserEditAtom -> PersistDirectoryAtom.
        bool ExtractPptLegacyHash(const std::vector<unsigned char>& curUser,
            const std::vector<unsigned char>& ppt,
            std::string& outHash, std::wstring& outError)
        {
            auto tryHeader = [&](const unsigned char* p, size_t len) -> bool
            {
                int typ = 0;
                const unsigned char *salt, *verifier, *vhash;
                size_t endOffset = 0;
                std::wstring err;
                if (!ParseCryptoApiHeader(p, len, typ, salt, verifier,
                        vhash, endOffset, err))
                    return false;
                const unsigned char* second =
                    (typ == 3 && ppt.size() >= 32) ? ppt.data() : NULL;
                outHash = OldOfficeHash(typ, salt, verifier, vhash, 20,
                    second);
                return true;
            };
            bool chainOk = false;
            if (curUser.size() >= 20)
            {
                uint32_t offsetToCurrentEdit = ReadU32(curUser.data() + 16);
                size_t ue = offsetToCurrentEdit;
                if (ue + 40 <= ppt.size() &&
                    ReadU16(ppt.data() + ue + 2) == 0x0FF5 &&
                    ReadU32(ppt.data() + ue + 4) == 32)
                {
                    uint32_t offsetPersistDirectory =
                        ReadU32(ppt.data() + ue + 20);
                    uint32_t encryptRef = ReadU32(ppt.data() + ue + 36);
                    size_t pd = offsetPersistDirectory;
                    if (pd + 8 <= ppt.size() &&
                        ReadU16(ppt.data() + pd + 2) == 0x1772)
                    {
                        uint32_t recLen = ReadU32(ppt.data() + pd + 4);
                        size_t pos = pd + 8;
                        size_t end = pos + recLen;
                        if (end > ppt.size()) end = ppt.size();
                        uint32_t persistOffset = 0;
                        bool found = false;
                        while (pos + 4 <= end && !found)
                        {
                            uint32_t packed = ReadU32(ppt.data() + pos);
                            pos += 4;
                            uint32_t persistId = packed & 0xFFFFF;
                            uint32_t cPersist = packed >> 20;
                            for (uint32_t i = 0; i < cPersist; ++i)
                            {
                                if (pos + 4 > end) break;
                                uint32_t off = ReadU32(ppt.data() + pos);
                                pos += 4;
                                if (persistId + i == encryptRef)
                                {
                                    persistOffset = off;
                                    found = true;
                                }
                            }
                        }
                        if (found && persistOffset + 8 <= ppt.size() &&
                            ReadU16(ppt.data() + persistOffset + 2) == 0x2F14)
                        {
                            size_t payload = persistOffset + 8;
                            chainOk = tryHeader(ppt.data() + payload,
                                ppt.size() - payload);
                        }
                    }
                }
            }
            if (chainOk) return true;
            // Fallback (office2john.py find_rc4_passinfo_ppt_bf): scan
            // for a CryptoAPI header signature anywhere in the stream.
            for (size_t i = 0; i + 128 <= ppt.size(); ++i)
            {
                const unsigned char* p = ppt.data() + i;
                uint16_t vMajor = ReadU16(p);
                if (vMajor < 2 || vMajor > 4 || ReadU16(p + 2) != 2)
                    continue;
                if (ReadU32(p + 16) != 0 || ReadU32(p + 20) != 0x6801 ||
                    ReadU32(p + 24) != 0x8004)
                    continue;
                if (tryHeader(p, ppt.size() - i)) return true;
            }
            outError = L"암호가 걸려 있지 않거나 구형 파워포인트 암호화 정보를 읽을 수 없습니다.";
            return false;
        }

        // Native Office hash extraction (no Python, no office2john.py).
        // Opens the OLE compound document with Windows structured storage
        // and dispatches by stream name like office2john.py:
        // EncryptionInfo (OOXML docx/xlsx/pptx + macro variants),
        // Workbook/Book (.xls), WordDocument (.doc),
        // PowerPoint Document (.ppt). Writes the clean hash to hashFile.
        bool ExtractOfficeHashNative(const std::wstring& filePath,
            const std::wstring& hashFile, std::wstring& outError)
        {
            HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
            bool coInit = SUCCEEDED(hr);
            IStorage* st = NULL;
            hr = StgOpenStorage(filePath.c_str(), NULL,
                STGM_READ | STGM_SHARE_DENY_WRITE, NULL, 0, &st);
            if (FAILED(hr) || !st)
            {
                if (coInit) CoUninitialize();
                outError = L"Office 파일을 열 수 없습니다. 암호가 걸려 있지 않거나 OLE 형식이 아닙니다.";
                return false;
            }
            std::string hash;
            bool ok = false;
            std::vector<unsigned char> enc;
            if (ReadOleStream(st, L"EncryptionInfo", enc) && enc.size() >= 8)
            {
                uint16_t major = ReadU16(enc.data());
                uint16_t minor = ReadU16(enc.data() + 2);
                uint32_t flags = ReadU32(enc.data() + 4);
                if (flags == 16)
                {
                    outError = L"외부 암호화 공급자를 사용하는 Office 파일은 지원하지 않습니다.";
                }
                else if (major == 4 && minor == 4)
                {
                    // Agile: XML payload after the 8-byte header.
                    std::string xml((const char*)enc.data() + 8,
                        enc.size() - 8);
                    if (flags != 0x40)
                        outError = L"Office 암호화 플래그가 Agile 형식과 일치하지 않습니다.";
                    else if (BuildAgileHash(xml, hash))
                        ok = true;
                    else
                        outError = L"Office Agile 해시를 읽을 수 없습니다 (지원하지 않는 해시/암호 알고리즘).";
                }
                else
                {
                    // Office 2007 CryptoAPI binary header.
                    if (Build2007Hash(enc.data() + 8, enc.size() - 8, hash))
                        ok = true;
                    else
                        outError = L"Office 2007 해시를 읽을 수 없습니다.";
                }
            }
            if (!ok && outError.empty())
            {
                // Legacy binary formats, dispatched by stream name.
                std::vector<unsigned char> stream;
                if (ReadOleStream(st, L"Workbook", stream,
                        (size_t)256 * 1024 * 1024) ||
                    ReadOleStream(st, L"Book", stream,
                        (size_t)256 * 1024 * 1024))
                {
                    ok = ExtractXlsLegacyHash(stream, hash, outError);
                }
                else if (ReadOleStream(st, L"WordDocument", stream,
                             (size_t)256 * 1024 * 1024))
                {
                    ok = ExtractDocLegacyHash(st, stream, hash, outError);
                }
                else
                {
                    std::vector<unsigned char> curUser, ppt;
                    if (ReadOleStream(st, L"Current User", curUser) &&
                        ReadOleStream(st, L"PowerPoint Document", ppt,
                            (size_t)512 * 1024 * 1024))
                    {
                        ok = ExtractPptLegacyHash(curUser, ppt, hash,
                            outError);
                    }
                    else
                    {
                        outError = L"Office 해시를 추출할 수 없습니다. 암호가 걸려 있지 않거나 형식을 읽을 수 없습니다.";
                    }
                }
            }
            st->Release();
            if (coInit) CoUninitialize();
            if (!ok) return false;
            std::ofstream f(hashFile, std::ios::binary | std::ios::trunc);
            if (!f.is_open())
            {
                outError = L"해시 파일을 만들 수 없습니다: " + hashFile;
                return false;
            }
            f.write(hash.data(), (std::streamsize)hash.size());
            f << "\n";
            f.close();
            return true;
        }
    }

    namespace
    {
        // Remove every "<tag .../>" (self-closing) or "<tag ...>...</tag>"
        // element from an XML document. Returns the number removed.
        int RemoveXmlElement(std::string& xml, const char* tag)
        {
            int removed = 0;
            std::string open = std::string("<") + tag;
            std::string closeTag = std::string("</") + tag + ">";
            while (true)
            {
                size_t p = xml.find(open);
                if (p == std::string::npos) break;
                // Make sure it is really "<tag" and not "<tagXxx".
                size_t after = p + open.size();
                if (after < xml.size() && xml[after] != ' ' && xml[after] != '\t' &&
                    xml[after] != '\r' && xml[after] != '\n' && xml[after] != '/' &&
                    xml[after] != '>')
                    break; // a longer tag name; stop (should not happen)
                size_t gt = xml.find('>', p);
                if (gt == std::string::npos) break;
                if (gt > p && xml[gt - 1] == '/')
                {
                    // Self-closing "<tag .../>".
                    xml.erase(p, gt - p + 1);
                }
                else
                {
                    size_t ce = xml.find(closeTag, gt);
                    if (ce == std::string::npos) break;
                    xml.erase(p, ce + closeTag.size() - p);
                }
                ++removed;
            }
            return removed;
        }

    }

    // ---- Office decryption (v1.3.5) ----
    // Decrypt an encrypted .xlsx with its (found) open password, using
    // Windows BCrypt (SHA/AES). Algorithms ported from msoffcrypto
    // (MS-OFFCRYPTO Agile + ECMA-376 Standard). No Python, no Excel.

    namespace
    {
    uint32_t RotR32(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    uint32_t RotL32(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }
    uint64_t RotR64(uint64_t x, int n) { return (x >> n) | (x << (64 - n)); }

    std::vector<unsigned char> Sha1(const unsigned char* data, size_t len)
    {
        uint32_t h0 = 0x67452301, h1 = 0xEFCDAB89, h2 = 0x98BADCFE,
                 h3 = 0x10325476, h4 = 0xC3D2E1F0;
        // Pad: append 0x80, zeros, then 64-bit BE bit length.
        std::vector<unsigned char> msg(data, data + len);
        uint64_t bits = (uint64_t)len * 8;
        msg.push_back(0x80);
        while (msg.size() % 64 != 56) msg.push_back(0);
        for (int i = 7; i >= 0; --i) msg.push_back((unsigned char)((bits >> (8 * i)) & 0xFF));
        for (size_t off = 0; off < msg.size(); off += 64)
        {
            uint32_t w[80];
            for (int i = 0; i < 16; ++i)
                w[i] = ((uint32_t)msg[off + 4 * i] << 24) | ((uint32_t)msg[off + 4 * i + 1] << 16) |
                       ((uint32_t)msg[off + 4 * i + 2] << 8) | (uint32_t)msg[off + 4 * i + 3];
            for (int i = 16; i < 80; ++i)
                w[i] = RotL32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
            uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
            for (int i = 0; i < 80; ++i)
            {
                uint32_t f, k;
                if (i < 20) { f = (b & c) | ((~b) & d); k = 0x5A827999; }
                else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
                else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
                else { f = b ^ c ^ d; k = 0xCA62C1D6; }
                uint32_t tmp = RotL32(a, 5) + f + e + k + w[i];
                e = d; d = c; c = RotL32(b, 30); b = a; a = tmp;
            }
            h0 += a; h1 += b; h2 += c; h3 += d; h4 += e;
        }
        std::vector<unsigned char> out(20);
        uint32_t hs[5] = { h0, h1, h2, h3, h4 };
        for (int i = 0; i < 5; ++i)
            for (int j = 0; j < 4; ++j)
                out[4 * i + j] = (unsigned char)((hs[i] >> (24 - 8 * j)) & 0xFF);
        return out;
    }

    std::vector<unsigned char> Sha256Impl(const unsigned char* data, size_t len,
        const uint32_t* hInit)
    {
        static const uint32_t K[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };
        uint32_t h[8];
        memcpy(h, hInit, sizeof(h));
        std::vector<unsigned char> msg(data, data + len);
        uint64_t bits = (uint64_t)len * 8;
        msg.push_back(0x80);
        while (msg.size() % 64 != 56) msg.push_back(0);
        for (int i = 7; i >= 0; --i) msg.push_back((unsigned char)((bits >> (8 * i)) & 0xFF));
        for (size_t off = 0; off < msg.size(); off += 64)
        {
            uint32_t w[64];
            for (int i = 0; i < 16; ++i)
                w[i] = ((uint32_t)msg[off + 4 * i] << 24) | ((uint32_t)msg[off + 4 * i + 1] << 16) |
                       ((uint32_t)msg[off + 4 * i + 2] << 8) | (uint32_t)msg[off + 4 * i + 3];
            for (int i = 16; i < 64; ++i)
            {
                uint32_t s0 = RotR32(w[i - 15], 7) ^ RotR32(w[i - 15], 18) ^ (w[i - 15] >> 3);
                uint32_t s1 = RotR32(w[i - 2], 17) ^ RotR32(w[i - 2], 19) ^ (w[i - 2] >> 10);
                w[i] = w[i - 16] + s0 + w[i - 7] + s1;
            }
            uint32_t a = h[0], b = h[1], c = h[2], d = h[3],
                     e = h[4], f = h[5], g = h[6], hh = h[7];
            for (int i = 0; i < 64; ++i)
            {
                uint32_t S1 = RotR32(e, 6) ^ RotR32(e, 11) ^ RotR32(e, 25);
                uint32_t ch = (e & f) ^ ((~e) & g);
                uint32_t t1 = hh + S1 + ch + K[i] + w[i];
                uint32_t S0 = RotR32(a, 2) ^ RotR32(a, 13) ^ RotR32(a, 22);
                uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
                uint32_t t2 = S0 + maj;
                hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
            }
            h[0] += a; h[1] += b; h[2] += c; h[3] += d;
            h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
        }
        std::vector<unsigned char> out(32);
        for (int i = 0; i < 8; ++i)
            for (int j = 0; j < 4; ++j)
                out[4 * i + j] = (unsigned char)((h[i] >> (24 - 8 * j)) & 0xFF);
        return out;
    }

    std::vector<unsigned char> Sha256(const unsigned char* data, size_t len)
    {
        static const uint32_t H[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
            0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
        return Sha256Impl(data, len, H);
    }

    std::vector<unsigned char> Sha512Impl(const unsigned char* data, size_t len,
        const uint64_t* hInit, size_t outLen)
    {
        static const uint64_t K[80] = {
            0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
            0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
            0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
            0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
            0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
            0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
            0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
            0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
            0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
            0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
            0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
            0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
            0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
            0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
            0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
            0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
            0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
            0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
            0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
            0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL };
        uint64_t h[8];
        memcpy(h, hInit, sizeof(h));
        std::vector<unsigned char> msg(data, data + len);
        uint64_t bits = (uint64_t)len * 8;
        msg.push_back(0x80);
        while (msg.size() % 128 != 112) msg.push_back(0);
        // 128-bit big-endian bit length. The length is a 64-bit value, so
        // the high 64 bits are always zero. (NOTE: shifting a uint64_t by
        // >= 64 is undefined behavior -- the original code wrote the length
        // with a single 16-byte loop and corrupted it for any non-empty
        // input; SHA512("") only passed by accident because bits == 0.)
        for (int i = 0; i < 8; ++i) msg.push_back(0);
        for (int i = 7; i >= 0; --i) msg.push_back((unsigned char)((bits >> (8 * i)) & 0xFF));
        for (size_t off = 0; off < msg.size(); off += 128)
        {
            uint64_t w[80];
            for (int i = 0; i < 16; ++i)
            {
                uint64_t v = 0;
                for (int j = 0; j < 8; ++j) v = (v << 8) | msg[off + 8 * i + j];
                w[i] = v;
            }
            for (int i = 16; i < 80; ++i)
            {
                uint64_t s0 = RotR64(w[i - 15], 1) ^ RotR64(w[i - 15], 8) ^ (w[i - 15] >> 7);
                uint64_t s1 = RotR64(w[i - 2], 19) ^ RotR64(w[i - 2], 61) ^ (w[i - 2] >> 6);
                w[i] = w[i - 16] + s0 + w[i - 7] + s1;
            }
            uint64_t a = h[0], b = h[1], c = h[2], d = h[3],
                     e = h[4], f = h[5], g = h[6], hh = h[7];
            for (int i = 0; i < 80; ++i)
            {
                uint64_t S1 = RotR64(e, 14) ^ RotR64(e, 18) ^ RotR64(e, 41);
                uint64_t ch = (e & f) ^ ((~e) & g);
                uint64_t t1 = hh + S1 + ch + K[i] + w[i];
                uint64_t S0 = RotR64(a, 28) ^ RotR64(a, 34) ^ RotR64(a, 39);
                uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
                uint64_t t2 = S0 + maj;
                hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
            }
            h[0] += a; h[1] += b; h[2] += c; h[3] += d;
            h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
        }
        std::vector<unsigned char> out(outLen);
        for (size_t i = 0; i < outLen / 8; ++i)
            for (int j = 0; j < 8; ++j)
                out[8 * i + j] = (unsigned char)((h[i] >> (56 - 8 * j)) & 0xFF);
        return out;
    }

    std::vector<unsigned char> Sha512(const unsigned char* data, size_t len)
    {
        static const uint64_t H[8] = { 0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL,
            0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL, 0x510e527fade682d1ULL,
            0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL };
        return Sha512Impl(data, len, H, 64);
    }

    std::vector<unsigned char> Sha384(const unsigned char* data, size_t len)
    {
        static const uint64_t H[8] = { 0xcbbb9d5dc1059ed8ULL, 0x629a292a367cd507ULL,
            0x9159015a3070dd17ULL, 0x152fecd8f70e5939ULL, 0x67332667ffc00b31ULL,
            0x8eb44a8768581511ULL, 0xdb0c2e0d64f98fa7ULL, 0x47b5481dbefa4fa4ULL };
        return Sha512Impl(data, len, H, 48);
    }

        // Pure SHA dispatch. Returns false for an unknown algorithm name.
        // (v1.3.5 fix: BCrypt creates/destroys a hash object per call, and
        // 100000 spin iterations through BCrypt took ~300s. These run the
        // same iterations in ~0.1s. Verified against FIPS 180-4 vectors.)
        bool HashWithAlg(const std::string& hashAlg,
            const unsigned char* data, size_t len,
            std::vector<unsigned char>& out)
        {
            if (hashAlg == "SHA1") { out = Sha1(data, len); return true; }
            if (hashAlg == "SHA256") { out = Sha256(data, len); return true; }
            if (hashAlg == "SHA384") { out = Sha384(data, len); return true; }
            if (hashAlg == "SHA512") { out = Sha512(data, len); return true; }
            return false;
        }

        size_t HashDigestSize(const std::string& hashAlg)
        {
            if (hashAlg == "SHA1") return 20;
            if (hashAlg == "SHA256") return 32;
            if (hashAlg == "SHA384") return 48;
            if (hashAlg == "SHA512") return 64;
            return 0;
        }

        // AES decrypt with BCrypt. mode is BCRYPT_CHAIN_MODE_CBC or
        // BCRYPT_CHAIN_MODE_ECB. Data must be a multiple of the 16-byte
        // block size; no padding is applied (Office data is block-aligned).
        bool AesDecrypt(const wchar_t* mode,
            const unsigned char* key, size_t keyLen,
            const unsigned char* iv, const unsigned char* data, size_t len,
            std::vector<unsigned char>& out)
        {
            if (len == 0 || len % 16 != 0) return false;
            BCRYPT_ALG_HANDLE hAlg = NULL;
            BCRYPT_KEY_HANDLE hKey = NULL;
            if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_AES_ALGORITHM,
                    NULL, 0) != 0)
                return false;
            bool ok = false;
            ULONG modeLen = (ULONG)(wcslen(mode) + 1) * sizeof(wchar_t);
            if (BCryptSetProperty(hAlg, BCRYPT_CHAINING_MODE, (PUCHAR)mode,
                    modeLen, 0) == 0 &&
                BCryptGenerateSymmetricKey(hAlg, &hKey, NULL, 0,
                    (PUCHAR)key, (ULONG)keyLen, 0) == 0)
            {
                out.resize(len);
                ULONG done = 0;
                // BCryptDecrypt updates the IV buffer, so pass a copy.
                unsigned char ivCopy[16] = {};
                if (iv) memcpy(ivCopy, iv, 16);
                ok = BCryptDecrypt(hKey, (PUCHAR)data, (ULONG)len, NULL,
                    iv ? ivCopy : NULL, iv ? 16 : 0,
                    out.data(), (ULONG)out.size(), &done, 0) == 0 &&
                    done == len;
            }
            if (hKey) BCryptDestroyKey(hKey);
            BCryptCloseAlgorithmProvider(hAlg, 0);
            return ok;
        }

        bool AesCbcDecrypt(const unsigned char* key, size_t keyLen,
            const unsigned char* iv, const unsigned char* data, size_t len,
            std::vector<unsigned char>& out)
        {
            return AesDecrypt(BCRYPT_CHAIN_MODE_CBC, key, keyLen, iv,
                data, len, out);
        }

        bool AesEcbDecrypt(const unsigned char* key, size_t keyLen,
            const unsigned char* data, size_t len,
            std::vector<unsigned char>& out)
        {
            return AesDecrypt(BCRYPT_CHAIN_MODE_ECB, key, keyLen, NULL,
                data, len, out);
        }

        // UTF-8 std::string -> UTF-16LE bytes (no trailing NUL). Falls back
        // to the system ANSI page (CP949) for bytes that are not valid
        // UTF-8, mirroring the dialog's Utf8ToWide.
        std::vector<unsigned char> Utf8ToUtf16LE(const std::string& s)
        {
            if (s.empty()) return {};
            int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, NULL, 0);
            std::wstring w;
            if (n > 0)
            {
                w.resize((size_t)n - 1);
                MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
            }
            else
            {
                n = MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, NULL, 0);
                if (n <= 0) return {};
                w.resize((size_t)n - 1);
                MultiByteToWideChar(CP_ACP, 0, s.c_str(), -1, w.data(), n);
            }
            std::vector<unsigned char> out(w.size() * 2);
            memcpy(out.data(), w.data(), out.size());
            return out;
        }

        void AppendU32LE(std::vector<unsigned char>& v, uint32_t x)
        {
            v.push_back((unsigned char)(x & 0xFF));
            v.push_back((unsigned char)((x >> 8) & 0xFF));
            v.push_back((unsigned char)((x >> 16) & 0xFF));
            v.push_back((unsigned char)((x >> 24) & 0xFF));
        }

        // Agile password hash: h = H(salt + password); then spinCount times
        // h = H(LE32(i) + h).
        bool AgileIteratedHash(const std::string& hashAlg,
            const std::vector<unsigned char>& salt,
            const std::vector<unsigned char>& pwUtf16, uint32_t spin,
            std::vector<unsigned char>& out)
        {
            std::vector<unsigned char> buf;
            buf.reserve(salt.size() + pwUtf16.size());
            buf.insert(buf.end(), salt.begin(), salt.end());
            buf.insert(buf.end(), pwUtf16.begin(), pwUtf16.end());
            bool ok = HashWithAlg(hashAlg, buf.data(), buf.size(), out);
            std::vector<unsigned char> iter;
            for (uint32_t i = 0; i < spin && ok; ++i)
            {
                iter.clear();
                AppendU32LE(iter, i);
                iter.insert(iter.end(), out.begin(), out.end());
                ok = HashWithAlg(hashAlg, iter.data(), iter.size(), out);
            }
            return ok;
        }

        // Finish the password-based key derivation: H(h + blockKey),
        // truncated to keyBits/8 bytes.
        std::vector<unsigned char> DeriveEncKey(const std::string& hashAlg,
            const std::vector<unsigned char>& h,
            const unsigned char* blkKey, int keyBits)
        {
            std::vector<unsigned char> in = h;
            in.insert(in.end(), blkKey, blkKey + 8);
            std::vector<unsigned char> out;
            if (!HashWithAlg(hashAlg, in.data(), in.size(), out)) return {};
            size_t keyLen = (size_t)keyBits / 8;
            if (out.size() < keyLen) return {};
            out.resize(keyLen);
            return out;
        }

        struct AgileParams
        {
            std::string hashAlg;        // encryptedKey hashAlgorithm
            std::string keyDataHashAlg; // keyData hashAlgorithm
            uint32_t spinCount = 0;
            int keyBits = 0;
            std::vector<unsigned char> encKeySalt;  // encryptedKey salt
            std::vector<unsigned char> keyDataSalt; // keyData salt
            std::vector<unsigned char> encVerIn;    // encryptedVerifierHashInput
            std::vector<unsigned char> encVerHash;  // encryptedVerifierHashValue
            std::vector<unsigned char> encKeyValue; // encryptedKeyValue
        };

        bool ParseAgileParams(const std::string& xml, AgileParams& p)
        {
            // <keyData ... /> comes first in the XML.
            size_t kd = xml.find("<keyData");
            if (kd == std::string::npos) return false;
            std::string kdSaltB64, kdHashAlg;
            if (!XmlAttr(xml, kd, "saltValue", kdSaltB64)) return false;
            if (!XmlAttr(xml, kd, "hashAlgorithm", kdHashAlg)) return false;
            p.keyDataSalt = Base64Decode(kdSaltB64);
            p.keyDataHashAlg = kdHashAlg;
            // <p:encryptedKey ... /> inside <keyEncryptors>. The first
            // "encryptedKey" in the document is that element (the wrapper
            // is "keyEncryptor", which does not contain the substring).
            size_t ek = xml.find("encryptedKey");
            if (ek == std::string::npos) return false;
            if (xml.find("spinCount", ek) == std::string::npos) return false;
            std::string spin, keyBitsS, hashAlg, saltB64, verInB64,
                verHashB64, keyValB64;
            if (!XmlAttr(xml, ek, "spinCount", spin)) return false;
            if (!XmlAttr(xml, ek, "keyBits", keyBitsS)) return false;
            if (!XmlAttr(xml, ek, "hashAlgorithm", hashAlg)) return false;
            if (!XmlAttr(xml, ek, "saltValue", saltB64)) return false;
            if (!XmlAttr(xml, ek, "encryptedVerifierHashInput", verInB64))
                return false;
            if (!XmlAttr(xml, ek, "encryptedVerifierHashValue", verHashB64))
                return false;
            if (!XmlAttr(xml, ek, "encryptedKeyValue", keyValB64))
                return false;
            p.spinCount = (uint32_t)atoi(spin.c_str());
            p.keyBits = atoi(keyBitsS.c_str());
            p.hashAlg = hashAlg;
            p.encKeySalt = Base64Decode(saltB64);
            p.encVerIn = Base64Decode(verInB64);
            p.encVerHash = Base64Decode(verHashB64);
            p.encKeyValue = Base64Decode(keyValB64);
            if (p.encKeySalt.empty() || p.encVerIn.empty() ||
                p.encVerHash.empty() || p.encKeyValue.empty())
                return false;
            if (p.keyBits != 128 && p.keyBits != 192 && p.keyBits != 256)
                return false;
            if (HashDigestSize(p.hashAlg) == 0 ||
                HashDigestSize(p.keyDataHashAlg) == 0)
                return false;
            return true;
        }

        // Derive the Agile data (secret) key from the password. Verifies
        // the password against the encrypted verifier first; returns false
        // when the password is wrong.
        bool AgileSecretKey(const AgileParams& p,
            const std::vector<unsigned char>& pwUtf16,
            std::vector<unsigned char>& secretKey)
        {
            static const unsigned char blkKeyEncKey[8] =
                { 0x14, 0x6E, 0x0B, 0xE7, 0xAB, 0xAC, 0xD0, 0xD6 };
            static const unsigned char blkKeyVerIn[8] =
                { 0xFE, 0xA7, 0xD2, 0x76, 0x3B, 0x4B, 0x9E, 0x79 };
            static const unsigned char blkKeyVerHash[8] =
                { 0xD7, 0xAA, 0x0F, 0x6D, 0x30, 0x61, 0x34, 0x4E };
            std::vector<unsigned char> h;
            if (!AgileIteratedHash(p.hashAlg, p.encKeySalt, pwUtf16,
                    p.spinCount, h))
                return false;
            std::vector<unsigned char> key1 =
                DeriveEncKey(p.hashAlg, h, blkKeyVerIn, p.keyBits);
            std::vector<unsigned char> key2 =
                DeriveEncKey(p.hashAlg, h, blkKeyVerHash, p.keyBits);
            if (key1.empty() || key2.empty()) return false;
            std::vector<unsigned char> verIn, verHash;
            if (!AesCbcDecrypt(key1.data(), key1.size(),
                    p.encKeySalt.data(), p.encVerIn.data(),
                    p.encVerIn.size(), verIn))
                return false;
            if (!AesCbcDecrypt(key2.data(), key2.size(),
                    p.encKeySalt.data(), p.encVerHash.data(),
                    p.encVerHash.size(), verHash))
                return false;
            std::vector<unsigned char> actual;
            if (!HashWithAlg(p.hashAlg, verIn.data(), verIn.size(), actual))
                return false;
            size_t hs = HashDigestSize(p.hashAlg);
            if (actual.size() != hs || verHash.size() < hs) return false;
            if (memcmp(actual.data(), verHash.data(), hs) != 0)
                return false; // wrong password
            std::vector<unsigned char> key3 =
                DeriveEncKey(p.hashAlg, h, blkKeyEncKey, p.keyBits);
            if (key3.empty()) return false;
            std::vector<unsigned char> sk;
            if (!AesCbcDecrypt(key3.data(), key3.size(),
                    p.encKeySalt.data(), p.encKeyValue.data(),
                    p.encKeyValue.size(), sk))
                return false;
            size_t keyLen = (size_t)p.keyBits / 8;
            if (sk.size() < keyLen) return false;
            secretKey.assign(sk.begin(), sk.begin() + keyLen);
            return true;
        }

        // Decrypt the Agile EncryptedPackage stream: 8-byte LE total size,
        // then 4096-byte segments, each AES-CBC with
        // IV = H(keyDataSalt + LE32(segmentIndex))[:16].
        bool AgileDecryptPackage(const AgileParams& p,
            const std::vector<unsigned char>& secretKey,
            const std::vector<unsigned char>& pkg,
            std::vector<unsigned char>& plain)
        {
            if (pkg.size() < 8) return false;
            uint64_t total = 0;
            for (int i = 0; i < 8; ++i)
                total |= (uint64_t)pkg[i] << (8 * i);
            if (total == 0 || total > (uint64_t)512 * 1024 * 1024)
                return false;
            plain.clear();
            size_t off = 8;
            uint32_t seg = 0;
            while (off < pkg.size() && plain.size() < total)
            {
                size_t chunk = std::min<size_t>(4096, pkg.size() - off);
                if (chunk % 16 != 0) return false;
                std::vector<unsigned char> ivIn = p.keyDataSalt;
                AppendU32LE(ivIn, seg);
                std::vector<unsigned char> ivHash;
                if (!HashWithAlg(p.keyDataHashAlg, ivIn.data(), ivIn.size(), ivHash))
                    return false;
                if (ivHash.size() < 16) return false;
                std::vector<unsigned char> dec;
                if (!AesCbcDecrypt(secretKey.data(), secretKey.size(),
                        ivHash.data(), pkg.data() + off, chunk, dec))
                    return false;
                plain.insert(plain.end(), dec.begin(), dec.end());
                off += chunk;
                ++seg;
            }
            if (plain.size() < total) return false;
            plain.resize((size_t)total);
            return true;
        }

        struct StdParams
        {
            uint32_t algId = 0;
            uint32_t algIdHash = 0;
            uint32_t keySize = 0; // bits
            uint32_t providerType = 0;
            std::vector<unsigned char> salt;     // 16 bytes
            std::vector<unsigned char> verifier; // 16 bytes
            std::vector<unsigned char> verHash;  // 32 bytes (AES)
        };

        // Parse the Office 2007 CryptoAPI binary header (payload after the
        // 8-byte version header). Field order mirrors Build2007Hash.
        bool ParseStdParams(const unsigned char* p, size_t len, StdParams& sp)
        {
            if (len < 4) return false;
            uint32_t headerLength = ReadU32(p);
            size_t pos = 4;
            if (len < pos + 32) return false;
            // fields: flags, sizeExtra, algId, algIdHash, keySize,
            // providerType, reserved, reserved.
            sp.algId = ReadU32(p + 12);
            sp.algIdHash = ReadU32(p + 16);
            sp.keySize = ReadU32(p + 20);
            sp.providerType = ReadU32(p + 24);
            if (headerLength < 32) return false;
            size_t cspLen = (size_t)headerLength - 32;
            pos += 32;
            if (len < pos + cspLen + 4 + 16 + 16 + 4) return false;
            pos += cspLen;
            uint32_t saltSize = ReadU32(p + pos); pos += 4;
            if (saltSize != 16) return false;
            if (len < pos + saltSize + 16 + 4) return false;
            sp.salt.assign(p + pos, p + pos + saltSize); pos += saltSize;
            sp.verifier.assign(p + pos, p + pos + 16); pos += 16;
            uint32_t vhSize = ReadU32(p + pos); pos += 4;
            if (len < pos + vhSize) return false;
            sp.verHash.assign(p + pos, p + pos + vhSize);
            return true;
        }

        // Office 2007 key derivation (MS-OFFCRYPTO 2.3.4.5): SHA1 with
        // 50000 iterations, then an HMAC-style derivation. Verifies the
        // password against the encrypted verifier; false = wrong password.
        bool StdSecretKey(const StdParams& sp,
            const std::vector<unsigned char>& pwUtf16,
            std::vector<unsigned char>& key)
        {
            std::vector<unsigned char> h;
            {
                std::vector<unsigned char> in = sp.salt;
                in.insert(in.end(), pwUtf16.begin(), pwUtf16.end());
                if (!HashWithAlg("SHA1", in.data(), in.size(), h))
                    return false;
            }
            bool ok = true;
            for (uint32_t i = 0; i < 50000 && ok; ++i)
            {
                std::vector<unsigned char> in;
                AppendU32LE(in, i);
                in.insert(in.end(), h.begin(), h.end());
                ok = HashWithAlg("SHA1", in.data(), in.size(), h);
            }
            if (!ok) return false;
            std::vector<unsigned char> hfIn = h;
            hfIn.push_back(0); hfIn.push_back(0);
            hfIn.push_back(0); hfIn.push_back(0);
            std::vector<unsigned char> hfinal;
            if (!HashWithAlg("SHA1", hfIn.data(), hfIn.size(), hfinal))
                return false;
            unsigned char buf1[64], buf2[64];
            memset(buf1, 0x36, 64);
            memset(buf2, 0x5c, 64);
            for (size_t i = 0; i < hfinal.size() && i < 64; ++i)
            {
                buf1[i] ^= hfinal[i];
                buf2[i] ^= hfinal[i];
            }
            std::vector<unsigned char> x1, x2;
            if (!HashWithAlg("SHA1", buf1, 64, x1))
                return false;
            if (!HashWithAlg("SHA1", buf2, 64, x2))
                return false;
            std::vector<unsigned char> kd = x1;
            kd.insert(kd.end(), x2.begin(), x2.end());
            size_t keyLen = (size_t)sp.keySize / 8;
            if (kd.size() < keyLen || keyLen == 0) return false;
            kd.resize(keyLen);
            // Verify: AES-ECB decrypt the verifier, SHA1 it, compare with
            // the first 20 bytes of the decrypted verifier hash.
            std::vector<unsigned char> ver, verHashDec;
            if (!AesEcbDecrypt(kd.data(), kd.size(),
                    sp.verifier.data(), sp.verifier.size(), ver))
                return false;
            if (sp.verHash.size() % 16 != 0 ||
                !AesEcbDecrypt(kd.data(), kd.size(),
                    sp.verHash.data(), sp.verHash.size(), verHashDec))
                return false;
            std::vector<unsigned char> vh;
            if (!HashWithAlg("SHA1", ver.data(), ver.size(), vh))
                return false;
            if (vh.size() != 20 || verHashDec.size() < 20) return false;
            if (memcmp(vh.data(), verHashDec.data(), 20) != 0)
                return false; // wrong password
            key = kd;
            return true;
        }

        // Decrypt the 2007 EncryptedPackage stream: 4-byte LE total size,
        // 4 reserved bytes, then the whole payload AES-ECB encrypted.
        bool StdDecryptPackage(const std::vector<unsigned char>& key,
            const std::vector<unsigned char>& pkg,
            std::vector<unsigned char>& plain)
        {
            if (pkg.size() < 8) return false;
            uint32_t total = ReadU32(pkg.data());
            if (total == 0 || total > (uint32_t)512 * 1024 * 1024)
                return false;
            std::vector<unsigned char> ct(pkg.begin() + 8, pkg.end());
            if (ct.empty() || ct.size() % 16 != 0) return false;
            std::vector<unsigned char> dec;
            if (!AesEcbDecrypt(key.data(), key.size(),
                    ct.data(), ct.size(), dec))
                return false;
            if (dec.size() < total) return false;
            dec.resize(total);
            plain = dec;
            return true;
        }
    }
    bool JohnCracker::RemoveXlsxProtection(const std::wstring& xlsxPath,
        std::wstring& outNewPath, std::wstring& outError, int& outRemovedCount)
    {
        outNewPath.clear();
        outRemovedCount = 0;
        if (LowerExt(xlsxPath) != L".xlsx")
        {
            outError = L"엑셀(.xlsx) 파일에만 사용할 수 있습니다.";
            return false;
        }
        // Output: "<stem>_보호해제.xlsx" next to the original.
        size_t dot = xlsxPath.find_last_of(L'.');
        std::wstring stem = (dot == std::wstring::npos)
            ? xlsxPath : xlsxPath.substr(0, dot);
        std::wstring newPath = stem + L"_보호해제.xlsx";
        if (!CopyFileW(xlsxPath.c_str(), newPath.c_str(), FALSE))
        {
            outError = L"파일을 복사할 수 없습니다.";
            return false;
        }
        // Extract the copy to a temp dir.
        wchar_t tempBase[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, tempBase);
        std::wstring tempDir = std::wstring(tempBase) + L"passbk_unprotect\\";
        // Clear any stale temp dir, then extract.
        {
            std::wstring cmd = L"cmd /c rmdir /s /q \"" + tempDir + L"\"";
            STARTUPINFOW si = { sizeof(si) };
            si.dwFlags = STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            PROCESS_INFORMATION pi = { 0 };
            std::vector<wchar_t> buf(cmd.begin(), cmd.end());
            buf.push_back(L'\0');
            if (CreateProcessW(NULL, buf.data(), NULL, NULL, FALSE,
                CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
            {
                WaitForSingleObject(pi.hProcess, INFINITE);
                CloseHandle(pi.hProcess);
                CloseHandle(pi.hThread);
            }
        }
        std::wstring err7z;
        if (!SevenZipHelper::ExtractAll(xlsxPath, tempDir, &err7z))
        {
            DeleteFileW(newPath.c_str());
            outError = L"엑셀 압축을 풀 수 없습니다 (암호화된 파일은 열기 암호를 먼저 찾아야 합니다): " + err7z;
            return false;
        }
        // Modify xl/workbook.xml and xl/worksheets/sheet*.xml.
        std::vector<std::wstring> relPaths;
        int removed = 0;
        std::wstring wbPath = tempDir + L"xl\\workbook.xml";
        std::string wbXml = ReadTextFile(wbPath);
        if (!wbXml.empty())
        {
            int n = RemoveXmlElement(wbXml, "workbookProtection");
            if (n > 0 && WriteTextFile(wbPath, wbXml))
            {
                removed += n;
                relPaths.push_back(L"xl\\workbook.xml");
            }
        }
        std::wstring wsDir = tempDir + L"xl\\worksheets\\";
        WIN32_FIND_DATAW fd = {};
        HANDLE hFind = FindFirstFileW((wsDir + L"sheet*.xml").c_str(), &fd);
        if (hFind != INVALID_HANDLE_VALUE)
        {
            do
            {
                std::wstring sp = wsDir + fd.cFileName;
                std::string sXml = ReadTextFile(sp);
                if (!sXml.empty())
                {
                    int n = RemoveXmlElement(sXml, "sheetProtection");
                    if (n > 0 && WriteTextFile(sp, sXml))
                    {
                        removed += n;
                        relPaths.push_back(std::wstring(L"xl\\worksheets\\") + fd.cFileName);
                    }
                }
            } while (FindNextFileW(hFind, &fd));
            FindClose(hFind);
        }
        if (removed == 0)
        {
            DeleteFileW(newPath.c_str());
            outError = L"보호가 걸려 있지 않습니다.";
            return false;
        }
        // Write the modified XML files back into the copied .xlsx.
        // 7za "u" preserves the rest of the archive (including the
        // [Content_Types].xml position and all other entries).
        if (!SevenZipHelper::UpdateFiles(newPath, tempDir, relPaths, &err7z))
        {
            DeleteFileW(newPath.c_str());
            outError = L"보호 해제 파일을 만드는 데 실패했습니다: " + err7z;
            return false;
        }
        outNewPath = newPath;
        outRemovedCount = removed;
        return true;
    }

    bool JohnCracker::DecryptOfficeFile(const std::wstring& filePath,
        const std::string& password, std::wstring& outNewPath,
        std::wstring& outError)
    {
        outNewPath.clear();
        // .xlsx/.pptx/.docx all use the same Office encryption
        // (MS-OFFCRYPTO Agile / ECMA-376 Standard), so one decrypt
        // path covers Excel, PowerPoint and Word (v1.3.9).
        std::wstring ext = LowerExt(filePath);
        if (ext != L".xlsx" && ext != L".pptx" && ext != L".docx" &&
            ext != L".xlsm" && ext != L".pptm" && ext != L".docm" &&
            ext != L".xlsb")
        {
            bool legacy = (ext == L".doc" || ext == L".xls" ||
                           ext == L".ppt");
            outError = legacy
                ? L"구형 Office 파일(doc/xls/ppt)은 암호를 찾은 뒤 원래 파일로 열어서 사용하세요. 암호 해제 파일 만들기는 docx/xlsx/pptx만 가능합니다."
                : L"워드(.docx)/엑셀(.xlsx)/파워포인트(.pptx) 파일만 암호 해제가 가능합니다.";
            return false;
        }
        // Output: "<stem>_암호해제<ext>" next to the original.
        size_t dot = filePath.find_last_of(L'.');
        std::wstring stem = (dot == std::wstring::npos)
            ? filePath : filePath.substr(0, dot);
        std::wstring newPath = stem + L"_암호해제" + ext;
        // Office derives the key from the password as UTF-16LE bytes.
        std::vector<unsigned char> pwUtf16 = Utf8ToUtf16LE(password);
        if (pwUtf16.empty())
        {
            outError = L"암호를 읽을 수 없습니다.";
            return false;
        }
        HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        bool coInit = SUCCEEDED(hr);
        IStorage* st = NULL;
        hr = StgOpenStorage(filePath.c_str(), NULL,
            STGM_READ | STGM_SHARE_DENY_WRITE, NULL, 0, &st);
        if (FAILED(hr) || !st)
        {
            if (coInit) CoUninitialize();
            outError = L"Office 파일을 열 수 없습니다. 암호가 걸려 있지 않거나 OLE 형식이 아닙니다.";
            return false;
        }
        std::vector<unsigned char> enc, pkg;
        bool ok = false;
        std::vector<unsigned char> plain;
        if (ReadOleStream(st, L"EncryptionInfo", enc) && enc.size() >= 8 &&
            ReadOleStream(st, L"EncryptedPackage", pkg,
                (size_t)512 * 1024 * 1024))
        {
            uint16_t major = ReadU16(enc.data());
            uint16_t minor = ReadU16(enc.data() + 2);
            uint32_t flags = ReadU32(enc.data() + 4);
            if (flags == 16)
            {
                outError = L"외부 암호화 공급자를 사용하는 Office 파일은 지원하지 않습니다.";
            }
            else if (major == 4 && minor == 4 && flags == 0x40)
            {
                // Agile (Office 2010+): XML payload after the 8-byte header.
                std::string xml((const char*)enc.data() + 8,
                    enc.size() - 8);
                AgileParams ap;
                if (!ParseAgileParams(xml, ap))
                    outError = L"Office Agile 암호화 정보를 읽을 수 없습니다.";
                else
                {
                    std::vector<unsigned char> secret;
                    if (!AgileSecretKey(ap, pwUtf16, secret))
                        outError = L"암호가 맞지 않습니다. (찾은 암호로 복호화할 수 없습니다.)";
                    else if (!AgileDecryptPackage(ap, secret, pkg, plain))
                        outError = L"암호화된 내용을 복호화할 수 없습니다.";
                    else ok = true;
                }
            }
            else if (minor == 2)
            {
                // Office 2007 CryptoAPI standard (binary header).
                StdParams sp;
                if (!ParseStdParams(enc.data() + 8, enc.size() - 8, sp))
                    outError = L"Office 2007 암호화 정보를 읽을 수 없습니다.";
                else if (sp.algId != 0x660E && sp.algId != 0x660F &&
                    sp.algId != 0x6610)
                    outError = L"Office 2007 RC4 암호화는 지원하지 않습니다 (AES만 가능).";
                else
                {
                    std::vector<unsigned char> key;
                    if (!StdSecretKey(sp, pwUtf16, key))
                        outError = L"암호가 맞지 않습니다. (찾은 암호로 복호화할 수 없습니다.)";
                    else if (!StdDecryptPackage(key, pkg, plain))
                        outError = L"암호화된 내용을 복호화할 수 없습니다.";
                    else ok = true;
                }
            }
            else
            {
                outError = L"지원하지 않는 Office 암호화 형식입니다.";
            }
        }
        else
        {
            outError = L"암호화 정보를 읽을 수 없습니다. 암호가 걸려 있지 않거나 형식을 읽을 수 없습니다.";
        }
        st->Release();
        if (coInit) CoUninitialize();
        if (!ok) return false;
        // Sanity check: the decrypted payload must be a ZIP
        // (.xlsx/.pptx/.docx are all ZIP packages).
        if (plain.size() < 4 || plain[0] != 'P' || plain[1] != 'K' ||
            plain[2] != 0x03 || plain[3] != 0x04)
        {
            outError = L"복호화 결과가 올바른 Office 파일이 아닙니다. 암호가 맞지 않을 수 있습니다.";
            return false;
        }
        std::ofstream f(newPath, std::ios::binary | std::ios::trunc);
        if (!f.is_open())
        {
            outError = L"암호 해제 파일을 만들 수 없습니다: " + newPath;
            return false;
        }
        f.write((const char*)plain.data(), (std::streamsize)plain.size());
        f.close();
        if (!f.good())
        {
            DeleteFileW(newPath.c_str());
            outError = L"암호 해제 파일을 쓰는 데 실패했습니다.";
            return false;
        }
        outNewPath = newPath;
        return true;
    }

    // ---- EasyCrypt (.ezc) password recovery + unlock (v1.3.7) ----
    // Format (verified against EasyCrypt 2.4.4.8 output, same analysis as
    // EasyZip's EzcEngine):
    //   [0..6]     "EZC" + version bytes (2,4,4,8)
    //   [59..66]   obfuscated "%08X" CRC32 check value
    //   [67..82]   IV (16 random bytes)
    //   [83..98]   salt (16 random bytes)
    //   [99..162]  SHA-512(password in CP_ACP || salt)
    //   [163..]    AES-256-CBC ciphertext, key = hash[0..31], PKCS#7
    //              padding (empty plaintext produces no ciphertext block)
    //   [last 32]  AES-256-CBC(key, IV, SHA-1(plaintext) + PKCS#7 padding)
    // The stored SHA-512 is a plain salted hash, so password recovery is
    // hashcat mode 1710 (sha512($pass.$salt)) on the GPU with --hex-salt;
    // ExtractHash writes it as "$ezc$<sha512hex>:<salthex>" and
    // HashcatRunner strips the marker. There is no JtR fallback for this
    // hash (the salt is random binary, not text), so .ezc cracking
    // requires hashcat.

    namespace
    {
        constexpr uint64_t kEzcHeaderSize = 163;
        constexpr uint64_t kEzcTrailerSize = 32;
        constexpr uint64_t kEzcOverhead = kEzcHeaderSize + kEzcTrailerSize;

        struct EzcHeaderInfo
        {
            unsigned char checkField[8] = {};
            unsigned char iv[16] = {};
            unsigned char salt[16] = {};
            unsigned char passwordHash[64] = {};
            uint64_t cipherSize = 0;
            unsigned char trailer[32] = {};
        };

        // CRC32 (zlib polynomial), chained like EasyCrypt does.
        uint32_t EzcCrc32Update(uint32_t crc, const unsigned char* data,
            size_t len)
        {
            static const std::array<uint32_t, 256> table = [] {
                std::array<uint32_t, 256> t = {};
                for (uint32_t n = 0; n < 256; ++n)
                {
                    uint32_t c = n;
                    for (int k = 0; k < 8; ++k)
                        c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
                    t[n] = c;
                }
                return t;
            }();
            uint32_t c = crc ^ 0xFFFFFFFFu;
            for (size_t i = 0; i < len; ++i)
                c = table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
            return c ^ 0xFFFFFFFFu;
        }

        // EasyCrypt stores sprintf("%08X", crc) at offset 59 after a
        // rolling XOR obfuscation. This is the exact inverse.
        bool EzcDecodeCheckField(const unsigned char field[8],
            uint32_t& outCrc)
        {
            unsigned char b[8];
            memcpy(b, field, 8);
            int32_t edx = static_cast<int32_t>(b[0] * 0xCE6Du - 0x1A32B988u);
            b[0] ^= 0x1C;
            for (int i = 1; i < 8; ++i)
            {
                // The rolling state advances on the encoded byte.
                unsigned char encoded = b[i];
                b[i] ^= static_cast<unsigned char>(edx >> 8);
                if (i < 7)
                {
                    uint32_t eax = static_cast<uint32_t>(encoded) +
                        static_cast<uint32_t>(edx);
                    edx = static_cast<int32_t>(eax * 0xCE6Du + 0x58BFu);
                }
            }
            uint32_t value = 0;
            for (int i = 0; i < 8; ++i)
            {
                value <<= 4;
                if (b[i] >= '0' && b[i] <= '9')
                    value |= static_cast<uint32_t>(b[i] - '0');
                else if (b[i] >= 'A' && b[i] <= 'F')
                    value |= static_cast<uint32_t>(b[i] - 'A' + 10);
                else
                    return false;
            }
            outCrc = value;
            return true;
        }

        bool EzcReadExact(HANDLE hFile, void* buf, DWORD len)
        {
            DWORD done = 0;
            return ReadFile(hFile, buf, len, &done, NULL) && done == len;
        }

        // Parses and validates the fixed header/trailer. The file handle
        // is left positioned at the start of the ciphertext (offset 163).
        bool EzcReadHeader(HANDLE hFile, EzcHeaderInfo& header,
            std::wstring& outError)
        {
            LARGE_INTEGER fileSize = {};
            if (!GetFileSizeEx(hFile, &fileSize) ||
                fileSize.QuadPart < static_cast<LONGLONG>(kEzcOverhead) ||
                ((static_cast<uint64_t>(fileSize.QuadPart) - kEzcOverhead) % 16) != 0)
            {
                outError = L"EasyCrypt(.ezc) 파일이 아니거나 파일이 손상되었습니다.";
                return false;
            }
            header.cipherSize =
                static_cast<uint64_t>(fileSize.QuadPart) - kEzcOverhead;

            unsigned char head[kEzcHeaderSize] = {};
            LARGE_INTEGER zero = {};
            if (!SetFilePointerEx(hFile, zero, NULL, FILE_BEGIN) ||
                !EzcReadExact(hFile, head, static_cast<DWORD>(kEzcHeaderSize)))
            {
                outError = L"파일을 읽을 수 없습니다.";
                return false;
            }
            if (head[0] != 'E' || head[1] != 'Z' || head[2] != 'C')
            {
                outError = L"EasyCrypt(.ezc) 파일이 아닙니다.";
                return false;
            }
            // EasyCrypt itself accepts major versions 2 and 3 only.
            int major = head[3] & 0x0F;
            if (major < 2 || major > 3)
            {
                outError = L"지원하지 않는 EasyCrypt 버전의 파일입니다.";
                return false;
            }
            memcpy(header.checkField, head + 59, 8);
            memcpy(header.iv, head + 67, 16);
            memcpy(header.salt, head + 83, 16);
            memcpy(header.passwordHash, head + 99, 64);

            LARGE_INTEGER trailerPos = {};
            trailerPos.QuadPart =
                static_cast<LONGLONG>(kEzcHeaderSize + header.cipherSize);
            if (!SetFilePointerEx(hFile, trailerPos, NULL, FILE_BEGIN) ||
                !EzcReadExact(hFile, header.trailer,
                    static_cast<DWORD>(kEzcTrailerSize)))
            {
                outError = L"파일을 읽을 수 없습니다.";
                return false;
            }
            LARGE_INTEGER cipherPos = {};
            cipherPos.QuadPart = static_cast<LONGLONG>(kEzcHeaderSize);
            if (!SetFilePointerEx(hFile, cipherPos, NULL, FILE_BEGIN))
            {
                outError = L"파일을 읽을 수 없습니다.";
                return false;
            }
            return true;
        }

        // Streaming AES-256-CBC decryptor (BCrypt). Unlike AesCbcDecrypt
        // above (one-shot, key rebuilt per call), the key object is kept
        // so a large .ezc can be decrypted chunk by chunk.
        struct EzcAesKey
        {
            BCRYPT_ALG_HANDLE alg = NULL;
            BCRYPT_KEY_HANDLE key = NULL;
            std::vector<unsigned char> keyObject;

            ~EzcAesKey()
            {
                if (key) BCryptDestroyKey(key);
                if (alg) BCryptCloseAlgorithmProvider(alg, 0);
            }

            bool Init(const unsigned char keyBytes[32])
            {
                if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM,
                        NULL, 0) != 0)
                    return false;
                if (BCryptSetProperty(alg, BCRYPT_CHAINING_MODE,
                        (PUCHAR)BCRYPT_CHAIN_MODE_CBC,
                        sizeof(BCRYPT_CHAIN_MODE_CBC), 0) != 0)
                    return false;
                DWORD objLen = 0, result = 0;
                if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH,
                        (PUCHAR)&objLen, sizeof(objLen), &result, 0) != 0)
                    return false;
                keyObject.resize(objLen);
                return BCryptGenerateSymmetricKey(alg, &key,
                    keyObject.data(), objLen, (PUCHAR)keyBytes, 32, 0) == 0;
            }

            // In-place CBC decrypt; iv is updated to the chaining value.
            bool Decrypt(unsigned char* data, size_t len,
                unsigned char iv[16])
            {
                ULONG done = 0;
                return BCryptDecrypt(key, data, (ULONG)len, NULL,
                    iv, 16, data, (ULONG)len, &done, 0) == 0 &&
                    done == len;
            }
        };

        // Streaming SHA-1 (BCrypt) for the plaintext integrity trailer.
        struct EzcSha1
        {
            BCRYPT_HASH_HANDLE hash = NULL;
            std::vector<unsigned char> hashObject;

            ~EzcSha1()
            {
                if (hash) BCryptDestroyHash(hash);
            }

            bool Init()
            {
                DWORD objLen = 0, result = 0;
                if (BCryptGetProperty(BCRYPT_SHA1_ALG_HANDLE,
                        BCRYPT_OBJECT_LENGTH, (PUCHAR)&objLen,
                        sizeof(objLen), &result, 0) != 0)
                    return false;
                hashObject.resize(objLen);
                return BCryptCreateHash(BCRYPT_SHA1_ALG_HANDLE, &hash,
                    hashObject.data(), objLen, NULL, 0, 0) == 0;
            }

            bool Update(const unsigned char* data, size_t len)
            {
                return len == 0 ||
                    BCryptHashData(hash, (PUCHAR)data, (ULONG)len, 0) == 0;
            }

            bool Finish(unsigned char out[20])
            {
                return BCryptFinishHash(hash, out, 20, 0) == 0;
            }
        };
    }

    bool JohnCracker::DecryptEzcFile(const std::wstring& filePath,
        const std::string& password, std::wstring& outNewPath,
        std::wstring& outError)
    {
        outNewPath.clear();
        if (LowerExt(filePath) != L".ezc")
        {
            outError = L"EasyCrypt(.ezc) 파일에만 사용할 수 있습니다.";
            return false;
        }
        HANDLE hFile = CreateFileW(filePath.c_str(), GENERIC_READ,
            FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
            NULL);
        if (hFile == INVALID_HANDLE_VALUE)
        {
            outError = L"파일을 열 수 없습니다.";
            return false;
        }
        EzcHeaderInfo header;
        if (!EzcReadHeader(hFile, header, outError))
        {
            CloseHandle(hFile);
            return false;
        }
        // The found password is the raw candidate bytes hashcat matched,
        // i.e. exactly the CP_ACP bytes EasyCrypt hashed. Verify against
        // the stored SHA-512(password || salt) without any conversion.
        std::vector<unsigned char> msg(password.begin(), password.end());
        msg.insert(msg.end(), header.salt, header.salt + 16);
        std::vector<unsigned char> hash = Sha512(msg.data(), msg.size());
        if (hash.size() != 64 ||
            memcmp(hash.data(), header.passwordHash, 64) != 0)
        {
            CloseHandle(hFile);
            outError = L"암호가 맞지 않습니다. (찾은 암호로 복호화할 수 없습니다.)";
            return false;
        }

        // Output: original name (.ezc stripped) next to the .ezc file.
        // If that name is already taken, insert "_암호해제" before the
        // extension (then " (2)", " (3)", ...) instead of overwriting.
        std::wstring origPath = filePath.substr(0, filePath.size() - 4);
        std::wstring newPath = origPath;
        if (FileExists(newPath))
        {
            size_t slash = origPath.find_last_of(L"\\/");
            size_t dot = origPath.find_last_of(L'.');
            std::wstring stem = origPath, ext;
            if (dot != std::wstring::npos &&
                (slash == std::wstring::npos || dot > slash))
            {
                stem = origPath.substr(0, dot);
                ext = origPath.substr(dot);
            }
            newPath = stem + L"_암호해제" + ext;
            for (int n = 2; FileExists(newPath); ++n)
                newPath = stem + L"_암호해제 (" + std::to_wstring(n) +
                    L")" + ext;
        }

        // Decrypt to a temp file first; only a fully verified result
        // (padding + SHA-1 trailer + CRC check value) is moved into
        // place, so a corrupt .ezc never leaves a partial file behind.
        std::wstring tempPath = newPath + L".ezctmp-" +
            std::to_wstring(GetCurrentProcessId());
        HANDLE hOut = CreateFileW(tempPath.c_str(), GENERIC_WRITE, 0,
            NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hOut == INVALID_HANDLE_VALUE)
        {
            CloseHandle(hFile);
            outError = L"파일을 쓸 수 없습니다. 디스크 공간이나 권한을 확인해 주세요.";
            return false;
        }

        EzcAesKey aes;
        EzcSha1 sha1;
        bool ok = aes.Init(hash.data()) && sha1.Init();
        if (!ok)
            outError = L"암호화 모듈을 초기화할 수 없습니다.";

        uint32_t crc = 0;
        crc = EzcCrc32Update(crc, header.iv, 16);
        crc = EzcCrc32Update(crc, header.salt, 16);
        crc = EzcCrc32Update(crc, header.passwordHash, 64);

        unsigned char iv[16];
        memcpy(iv, header.iv, 16);
        std::vector<unsigned char> buffer(1024 * 1024);
        uint64_t remaining = header.cipherSize;
        while (ok && remaining > 0)
        {
            size_t chunk = static_cast<size_t>(
                remaining < buffer.size() ? remaining : buffer.size());
            if (!EzcReadExact(hFile, buffer.data(), (DWORD)chunk))
            {
                outError = L"파일을 읽을 수 없습니다.";
                ok = false;
                break;
            }
            crc = EzcCrc32Update(crc, buffer.data(), chunk);
            if (!aes.Decrypt(buffer.data(), chunk, iv))
            {
                outError = L"복호화에 실패했습니다. 파일이 손상되었을 수 있습니다.";
                ok = false;
                break;
            }
            size_t plainChunk = chunk;
            if (chunk == remaining) // last block: strip PKCS#7 padding
            {
                unsigned char pad = buffer[chunk - 1];
                if (pad < 1 || pad > 16 || pad > chunk)
                {
                    outError = L"복호화에 실패했습니다. 파일이 손상되었을 수 있습니다.";
                    ok = false;
                    break;
                }
                for (size_t i = chunk - pad; i < chunk; ++i)
                {
                    if (buffer[i] != pad)
                    {
                        outError = L"복호화에 실패했습니다. 파일이 손상되었을 수 있습니다.";
                        ok = false;
                        break;
                    }
                }
                if (!ok) break;
                plainChunk = chunk - pad;
            }
            if (!sha1.Update(buffer.data(), plainChunk))
            {
                outError = L"암호화 모듈 오류가 발생했습니다.";
                ok = false;
                break;
            }
            if (plainChunk > 0)
            {
                DWORD written = 0;
                if (!WriteFile(hOut, buffer.data(), (DWORD)plainChunk,
                        &written, NULL) || written != plainChunk)
                {
                    outError = L"파일을 쓸 수 없습니다. 디스크 공간이나 권한을 확인해 주세요.";
                    ok = false;
                    break;
                }
            }
            remaining -= chunk;
        }

        if (ok)
        {
            // Trailer: SHA-1(plaintext) encrypted with the original IV.
            unsigned char trailerPlain[kEzcTrailerSize];
            memcpy(trailerPlain, header.trailer, kEzcTrailerSize);
            unsigned char trailerIv[16];
            memcpy(trailerIv, header.iv, 16);
            unsigned char digest[20] = {};
            if (!aes.Decrypt(trailerPlain, kEzcTrailerSize, trailerIv) ||
                trailerPlain[kEzcTrailerSize - 1] != 12 ||
                !sha1.Finish(digest) ||
                memcmp(digest, trailerPlain, 20) != 0)
            {
                outError = L"파일 무결성 검사에 실패했습니다. 파일이 손상되었을 수 있습니다.";
                ok = false;
            }
        }
        if (ok)
        {
            crc = EzcCrc32Update(crc, header.trailer, kEzcTrailerSize);
            uint32_t storedCrc = 0;
            if (!EzcDecodeCheckField(header.checkField, storedCrc) ||
                storedCrc != crc)
            {
                outError = L"파일 무결성 검사에 실패했습니다. 파일이 손상되었을 수 있습니다.";
                ok = false;
            }
        }

        CloseHandle(hOut);
        CloseHandle(hFile);
        if (!ok)
        {
            DeleteFileW(tempPath.c_str());
            return false;
        }
        if (!MoveFileExW(tempPath.c_str(), newPath.c_str(),
                MOVEFILE_WRITE_THROUGH))
        {
            DeleteFileW(tempPath.c_str());
            outError = L"파일을 쓸 수 없습니다. 디스크 공간이나 권한을 확인해 주세요.";
            return false;
        }
        outNewPath = newPath;
        return true;
    }

    // ---- OpenDocument (.odt/.ods/.odp) support (v1.4.0) ----
    // Hash extraction mirrors libreoffice2john.py: the encrypted
    // content.xml entry's encryption-data in META-INF/manifest.xml
    // becomes a $odf$ hash (hashcat 18400 AES / 18600 Blowfish, John
    // "odf" format). Decryption supports the ODF 1.2 AES-256 profile.

    namespace
    {
        struct OdfEntry
        {
            std::string path;
            uint64_t size = 0;
            bool encrypted = false;
            std::string checksumType;
            std::vector<unsigned char> checksum;
            std::string algorithm;
            std::vector<unsigned char> iv;
            int iterationCount = 0;
            std::vector<unsigned char> salt;
            int keySize = 16;
            std::string startKeyGen = "SHA1";
            std::string keyDerivation;
        };

        bool ParseOdfManifest(const std::string& xml,
            std::vector<OdfEntry>& out)
        {
            size_t pos = 0;
            while (true)
            {
                size_t fe = xml.find("file-entry", pos);
                if (fe == std::string::npos) break;
                size_t next = xml.find("file-entry", fe + 10);
                std::string slice = xml.substr(fe,
                    next == std::string::npos ? std::string::npos
                                              : next - fe);
                pos = fe + 10;
                OdfEntry e;
                if (!XmlAttr(slice, 0, "full-path", e.path)) continue;
                size_t tagEnd = slice.find('>');
                std::string sizeS;
                if (tagEnd != std::string::npos &&
                    XmlAttr(slice.substr(0, tagEnd), 0, "size", sizeS))
                    e.size = strtoull(sizeS.c_str(), NULL, 10);
                if (slice.find("encryption-data") != std::string::npos)
                {
                    e.encrypted = true;
                    std::string v;
                    if (XmlAttr(slice, 0, "checksum-type", v))
                        e.checksumType = v;
                    if (XmlAttr(slice, 0, "checksum", v))
                        e.checksum = Base64Decode(v);
                    if (XmlAttr(slice, 0, "algorithm-name", v))
                        e.algorithm = v;
                    if (XmlAttr(slice, 0, "initialisation-vector", v))
                        e.iv = Base64Decode(v);
                    if (XmlAttr(slice, 0, "iteration-count", v))
                        e.iterationCount = atoi(v.c_str());
                    if (XmlAttr(slice, 0, "salt", v))
                        e.salt = Base64Decode(v);
                    if (XmlAttr(slice, 0, "key-size", v))
                        e.keySize = atoi(v.c_str());
                    if (XmlAttr(slice, 0, "start-key-generation-name", v))
                        e.startKeyGen = v;
                    if (XmlAttr(slice, 0, "key-derivation-name", v))
                        e.keyDerivation = v;
                }
                out.push_back(e);
            }
            return !out.empty();
        }

        // Extract an ODF package to a fresh temp dir (7za). The caller
        // owns tempDir; stale content is cleared first.
        bool OdfExtractTemp(const std::wstring& filePath,
            std::wstring& tempDir, std::wstring& outError)
        {
            wchar_t tempBase[MAX_PATH] = {};
            GetTempPathW(MAX_PATH, tempBase);
            tempDir = std::wstring(tempBase) + L"passbk_odf\\";
            std::wstring cmd = L"cmd /c rmdir /s /q \"" + tempDir + L"\"";
            STARTUPINFOW si = { sizeof(si) };
            si.dwFlags = STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            PROCESS_INFORMATION pi = { 0 };
            std::vector<wchar_t> buf(cmd.begin(), cmd.end());
            buf.push_back(L'\0');
            if (CreateProcessW(NULL, buf.data(), NULL, NULL, FALSE,
                    CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
            {
                WaitForSingleObject(pi.hProcess, INFINITE);
                CloseHandle(pi.hProcess);
                CloseHandle(pi.hThread);
            }
            std::wstring err7z;
            if (!SevenZipHelper::ExtractAll(filePath, tempDir, &err7z))
            {
                outError = L"ODF 파일 압축을 풀 수 없습니다: " + err7z;
                return false;
            }
            return true;
        }

        std::vector<unsigned char> ReadBinaryFile(const std::wstring& path,
            size_t maxBytes = (size_t)512 * 1024 * 1024)
        {
            std::ifstream f(path, std::ios::binary);
            if (!f) return {};
            f.seekg(0, std::ios::end);
            std::streamoff n = f.tellg();
            if (n <= 0 || (uint64_t)n > maxBytes) return {};
            f.seekg(0, std::ios::beg);
            std::vector<unsigned char> data((size_t)n);
            f.read((char*)data.data(), n);
            if (!f) return {};
            return data;
        }

        bool WriteBinaryFile(const std::wstring& path,
            const std::vector<unsigned char>& data)
        {
            std::ofstream f(path, std::ios::binary | std::ios::trunc);
            if (!f) return false;
            f.write((const char*)data.data(), (std::streamsize)data.size());
            f.close();
            return f.good();
        }

        // $odf$ hash from the content.xml entry, like libreoffice2john.py.
        bool ExtractOdfHashNative(const std::wstring& filePath,
            const std::wstring& hashFile, std::wstring& outError)
        {
            std::wstring tempDir;
            if (!OdfExtractTemp(filePath, tempDir, outError)) return false;
            std::string manifest =
                ReadTextFile(tempDir + L"META-INF\\manifest.xml");
            std::vector<OdfEntry> entries;
            if (manifest.empty() || !ParseOdfManifest(manifest, entries))
            {
                outError = L"ODF 파일이 아니거나 manifest를 읽을 수 없습니다.";
                return false;
            }
            if (manifest.find("encrypted-key") != std::string::npos)
            {
                outError = L"OpenPGP로 암호화된 ODF 파일은 암호로 찾을 수 없습니다.";
                return false;
            }
            for (const auto& e : entries)
            {
                std::string algLower = e.algorithm;
                std::string kdLower = e.keyDerivation;
                for (auto& c : algLower) c = (char)tolower((unsigned char)c);
                for (auto& c : kdLower) c = (char)tolower((unsigned char)c);
                if (e.path == "encrypted-package" ||
                    algLower.find("aes256-gcm") != std::string::npos ||
                    kdLower.find("argon2") != std::string::npos)
                {
                    outError = L"최신 LibreOffice의 Argon2 암호화 방식은 아직 지원하지 않습니다. LibreOffice에서 ODF 1.2 형식으로 다시 저장하면 찾을 수 있습니다.";
                    return false;
                }
            }
            // Prefer content.xml, but for AES-CBC the ciphertext must
            // be at least 1040 bytes or the checksum (over the first
            // 1024 deflated bytes) can never match in hashcat/John.
            const OdfEntry* content = NULL;
            size_t contentCipherSize = 0;
            for (const auto& e : entries)
            {
                if (!e.encrypted) continue;
                std::wstring rel(e.path.begin(), e.path.end());
                for (auto& c : rel) if (c == L'/') c = L'\\';
                std::vector<unsigned char> data =
                    ReadBinaryFile(tempDir + rel);
                bool isAes = e.algorithm.find("aes256-cbc") !=
                    std::string::npos;
                if (isAes && data.size() < 1040) continue;
                if (!content || e.path == "content.xml" ||
                    (content->path != "content.xml" &&
                     data.size() > contentCipherSize))
                {
                    content = &e;
                    contentCipherSize = data.size();
                }
            }
            if (!content)
            {
                bool anyEncrypted = false;
                for (const auto& e : entries)
                    if (e.encrypted) anyEncrypted = true;
                outError = anyEncrypted
                    ? L"문서가 너무 작아 암호를 찾을 수 없습니다. (암호화 데이터가 1040바이트 미만)"
                    : L"암호가 걸려 있지 않은 ODF 파일입니다.";
                return false;
            }
            int algType = -1, csType = -1, startType = -1;
            std::string algLower2 = content->algorithm;
            for (auto& c : algLower2) c = (char)tolower((unsigned char)c);
            if (algLower2.find("blowfish") != std::string::npos)
                algType = 0;
            else if (content->algorithm.find("aes256-cbc") != std::string::npos)
                algType = 1;
            std::string csUpper = content->checksumType;
            std::string startUpper = content->startKeyGen;
            for (auto& c : csUpper) c = (char)toupper((unsigned char)c);
            for (auto& c : startUpper) c = (char)toupper((unsigned char)c);
            if (csUpper.find("SHA256") != std::string::npos) csType = 1;
            else if (csUpper.find("SHA1") != std::string::npos) csType = 0;
            if (startUpper.find("SHA256") != std::string::npos) startType = 1;
            else if (startUpper.find("SHA1") != std::string::npos) startType = 0;
            if (algType < 0 || csType < 0 || csType != startType)
            {
                outError = L"지원하지 않는 ODF 암호화 방식입니다.";
                return false;
            }
            std::wstring contentRel(content->path.begin(),
                content->path.end());
            for (auto& c : contentRel) if (c == L'/') c = L'\\';
            std::vector<unsigned char> contentData =
                ReadBinaryFile(tempDir + contentRel);
            if (contentData.empty())
            {
                outError = L"ODF 암호화 데이터를 읽을 수 없습니다.";
                return false;
            }
            if (contentData.size() > 1024) contentData.resize(1024);
            std::string hash = "$odf$*" + std::to_string(algType) + "*" +
                std::to_string(csType) + "*" +
                std::to_string(content->iterationCount) + "*" +
                std::to_string(content->keySize) + "*" +
                HexEncode(content->checksum.data(),
                    content->checksum.size()) + "*" +
                std::to_string(content->iv.size()) + "*" +
                HexEncode(content->iv.data(), content->iv.size()) + "*" +
                std::to_string(content->salt.size()) + "*" +
                HexEncode(content->salt.data(), content->salt.size()) +
                "*0*" + HexEncode(contentData.data(), contentData.size());
            if (!WriteTextFile(hashFile, hash + "\n"))
            {
                outError = L"해시 파일을 만들 수 없습니다: " + hashFile;
                return false;
            }
            return true;
        }

        std::vector<unsigned char> HmacSha1(
            const std::vector<unsigned char>& key,
            const unsigned char* data, size_t len)
        {
            std::vector<unsigned char> k = key;
            if (k.size() > 64) k = Sha1(k.data(), k.size());
            k.resize(64, 0);
            std::vector<unsigned char> inner(64 + len);
            for (int i = 0; i < 64; ++i) inner[i] = k[i] ^ 0x36;
            memcpy(inner.data() + 64, data, len);
            std::vector<unsigned char> ih = Sha1(inner.data(), inner.size());
            std::vector<unsigned char> outer(64 + ih.size());
            for (int i = 0; i < 64; ++i) outer[i] = k[i] ^ 0x5c;
            memcpy(outer.data() + 64, ih.data(), ih.size());
            return Sha1(outer.data(), outer.size());
        }

        // PBKDF2-HMAC-SHA1 (the ODF key derivation function).
        std::vector<unsigned char> Pbkdf2Sha1(
            const std::vector<unsigned char>& password,
            const std::vector<unsigned char>& salt, int iterations,
            size_t keyLen)
        {
            std::vector<unsigned char> out;
            uint32_t block = 1;
            while (out.size() < keyLen)
            {
                std::vector<unsigned char> msg = salt;
                msg.push_back((unsigned char)(block >> 24));
                msg.push_back((unsigned char)(block >> 16));
                msg.push_back((unsigned char)(block >> 8));
                msg.push_back((unsigned char)block);
                std::vector<unsigned char> u =
                    HmacSha1(password, msg.data(), msg.size());
                std::vector<unsigned char> t = u;
                for (int i = 1; i < iterations; ++i)
                {
                    u = HmacSha1(password, u.data(), u.size());
                    for (size_t j = 0; j < t.size(); ++j) t[j] ^= u[j];
                }
                out.insert(out.end(), t.begin(), t.end());
                ++block;
            }
            out.resize(keyLen);
            return out;
        }
        // Raw DEFLATE (RFC 1951) decompression. ODF entries are
        // deflated first, then encrypted, so decryption must inflate.
        struct InflateState
        {
            const unsigned char* data;
            size_t len;
            size_t pos = 0;
            uint32_t bitbuf = 0;
            int bitcnt = 0;
            bool ok = true;
            int Bits(int need)
            {
                while (bitcnt < need)
                {
                    if (pos >= len) { ok = false; return 0; }
                    bitbuf |= (uint32_t)data[pos++] << bitcnt;
                    bitcnt += 8;
                }
                int v = (int)(bitbuf & ((1u << need) - 1));
                bitbuf >>= need;
                bitcnt -= need;
                return v;
            }
        };

        struct Huffman
        {
            // Canonical Huffman decoding via counts + sorted symbols.
            int counts[16] = {};
            std::vector<int> symbols;
            bool Build(const std::vector<int>& lengths)
            {
                for (int l : lengths)
                {
                    if (l < 0 || l > 15) return false;
                    counts[l]++;
                }
                if (counts[0] == (int)lengths.size()) return false;
                int left = 1;
                for (int len = 1; len <= 15; ++len)
                {
                    left <<= 1;
                    left -= counts[len];
                    if (left < 0) return false;
                }
                int offs[16] = {};
                for (int len = 1; len < 15; ++len)
                    offs[len + 1] = offs[len] + counts[len];
                symbols.assign(lengths.size(), 0);
                for (size_t i = 0; i < lengths.size(); ++i)
                    if (lengths[i] != 0)
                        symbols[offs[lengths[i]]++] = (int)i;
                return true;
            }
            int Decode(InflateState& st) const
            {
                int code = 0, first = 0, index = 0;
                for (int len = 1; len <= 15; ++len)
                {
                    code |= st.Bits(1);
                    if (!st.ok) return -1;
                    int count = counts[len];
                    if (code - first < count)
                        return symbols[index + (code - first)];
                    index += count;
                    first = (first + count) << 1;
                    code <<= 1;
                }
                return -1;
            }
        };

        bool InflateRaw(const std::vector<unsigned char>& in,
            size_t expectedSize, std::vector<unsigned char>& out)
        {
            static const int kLenBase[] = {3,4,5,6,7,8,9,10,11,13,15,17,19,
                23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
            static const int kLenExtra[] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,
                2,3,3,3,3,4,4,4,4,5,5,5,5,0};
            static const int kDistBase[] = {1,2,3,4,5,7,9,13,17,25,33,49,
                65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,
                6145,8193,12289,16385,24577};
            static const int kDistExtra[] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,
                6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
            InflateState st{in.data(), in.size()};
            out.clear();
            if (expectedSize > 0) out.reserve(expectedSize);
            while (true)
            {
                int bfinal = st.Bits(1);
                int btype = st.Bits(2);
                if (!st.ok) return false;
                if (btype == 0)
                {
                    st.bitbuf = 0; st.bitcnt = 0;
                    if (st.pos + 4 > st.len) return false;
                    int n = in[st.pos] | (in[st.pos + 1] << 8);
                    int nn = in[st.pos + 2] | (in[st.pos + 3] << 8);
                    st.pos += 4;
                    if (n != (nn ^ 0xFFFF) || st.pos + n > st.len)
                        return false;
                    out.insert(out.end(), in.begin() + st.pos,
                        in.begin() + st.pos + n);
                    st.pos += n;
                }
                else
                {
                    Huffman lit, dist;
                    if (btype == 1)
                    {
                        std::vector<int> ll(288), dd(32, 5);
                        for (int i = 0; i < 144; ++i) ll[i] = 8;
                        for (int i = 144; i < 256; ++i) ll[i] = 9;
                        for (int i = 256; i < 280; ++i) ll[i] = 7;
                        for (int i = 280; i < 288; ++i) ll[i] = 8;
                        if (!lit.Build(ll) || !dist.Build(dd)) return false;
                    }
                    else if (btype == 2)
                    {
                        int hlit = st.Bits(5) + 257;
                        int hdist = st.Bits(5) + 1;
                        int hclen = st.Bits(4) + 4;
                        static const int kOrder[] = {16,17,18,0,8,7,9,6,10,
                            5,11,4,12,3,13,2,14,1,15};
                        std::vector<int> cl(19, 0);
                        for (int i = 0; i < hclen; ++i)
                            cl[kOrder[i]] = st.Bits(3);
                        Huffman ch;
                        if (!st.ok || !ch.Build(cl)) return false;
                        std::vector<int> lengths;
                        while ((int)lengths.size() < hlit + hdist)
                        {
                            int sym = ch.Decode(st);
                            if (sym < 0) return false;
                            if (sym < 16)
                                lengths.push_back(sym);
                            else if (sym == 16)
                            {
                                if (lengths.empty()) return false;
                                int rep = 3 + st.Bits(2);
                                for (int i = 0; i < rep; ++i)
                                    lengths.push_back(lengths.back());
                            }
                            else if (sym == 17)
                            {
                                int rep = 3 + st.Bits(3);
                                lengths.insert(lengths.end(), rep, 0);
                            }
                            else
                            {
                                int rep = 11 + st.Bits(7);
                                lengths.insert(lengths.end(), rep, 0);
                            }
                        }
                        if (!st.ok ||
                            (int)lengths.size() != hlit + hdist)
                            return false;
                        std::vector<int> ll(lengths.begin(),
                            lengths.begin() + hlit);
                        std::vector<int> dd(lengths.begin() + hlit,
                            lengths.end());
                        if (ll[256] == 0) return false;
                        if (!lit.Build(ll) || !dist.Build(dd)) return false;
                    }
                    else
                        return false;
                    while (true)
                    {
                        int sym = lit.Decode(st);
                        if (sym < 0) return false;
                        if (sym < 256)
                            out.push_back((unsigned char)sym);
                        else if (sym == 256)
                            break;
                        else
                        {
                            int idx = sym - 257;
                            if (idx >= 29) return false;
                            int length = kLenBase[idx] +
                                (kLenExtra[idx] ? st.Bits(kLenExtra[idx]) : 0);
                            int dsym = dist.Decode(st);
                            if (dsym < 0 || dsym >= 30) return false;
                            int distance = kDistBase[dsym] +
                                (kDistExtra[dsym]
                                    ? st.Bits(kDistExtra[dsym]) : 0);
                            if (!st.ok || distance > (int)out.size())
                                return false;
                            size_t from = out.size() - distance;
                            for (int i = 0; i < length; ++i)
                                out.push_back(out[from + i]);
                        }
                        if (expectedSize > 0 &&
                            out.size() > expectedSize + 1024 * 1024)
                            return false;
                    }
                }
                if (bfinal) break;
            }
            return st.ok;
        }
    }

    bool JohnCracker::DecryptOdfFile(const std::wstring& filePath,
        const std::string& password, std::wstring& outNewPath,
        std::wstring& outError)
    {
        outNewPath.clear();
        std::wstring ext = LowerExt(filePath);
        if (ext != L".odt" && ext != L".ods" && ext != L".odp")
        {
            outError = L"ODF 파일(odt/ods/odp)만 암호 해제가 가능합니다.";
            return false;
        }
        size_t dot = filePath.find_last_of(L'.');
        std::wstring stem = (dot == std::wstring::npos)
            ? filePath : filePath.substr(0, dot);
        std::wstring newPath = stem + L"_암호해제" + ext;
        std::wstring tempDir;
        if (!OdfExtractTemp(filePath, tempDir, outError)) return false;
        std::string manifest =
            ReadTextFile(tempDir + L"META-INF\\manifest.xml");
        std::vector<OdfEntry> entries;
        if (manifest.empty() || !ParseOdfManifest(manifest, entries))
        {
            outError = L"ODF 파일이 아니거나 manifest를 읽을 수 없습니다.";
            return false;
        }
        // Start key: SHA-256 of the password bytes (ODF 1.2 AES profile).
        std::vector<unsigned char> startKey = Sha256(
            (const unsigned char*)password.data(), password.size());
        std::vector<std::wstring> relPaths;
        bool anyEncrypted = false;
        for (const auto& e : entries)
        {
            if (!e.encrypted) continue;
            anyEncrypted = true;
            std::string algLower = e.algorithm;
            std::string kdLower = e.keyDerivation;
            for (auto& c : algLower) c = (char)tolower((unsigned char)c);
            for (auto& c : kdLower) c = (char)tolower((unsigned char)c);
            if (e.path == "encrypted-package" ||
                algLower.find("aes256-gcm") != std::string::npos ||
                kdLower.find("argon2") != std::string::npos)
            {
                outError = L"최신 LibreOffice의 Argon2 암호화 방식은 아직 지원하지 않습니다.";
                return false;
            }
            if (algLower.find("aes256-cbc") == std::string::npos)
            {
                outError = L"구형 ODF(Blowfish) 파일은 암호를 찾은 뒤 원래 파일로 열어서 사용하세요. 암호 해제 파일 만들기는 AES 방식만 가능합니다.";
                return false;
            }
            std::wstring rel(e.path.begin(), e.path.end());
            for (auto& c : rel) if (c == L'/') c = L'\\';
            std::vector<unsigned char> cipher =
                ReadBinaryFile(tempDir + rel);
            if (cipher.empty() || cipher.size() % 16 != 0 ||
                e.iv.size() != 16)
            {
                outError = L"ODF 암호화 데이터를 읽을 수 없습니다.";
                return false;
            }
            std::vector<unsigned char> key = Pbkdf2Sha1(startKey, e.salt,
                e.iterationCount, (size_t)e.keySize);
            std::vector<unsigned char> plain;
            if (!AesCbcDecrypt(key.data(), key.size(), e.iv.data(),
                    cipher.data(), cipher.size(), plain))
            {
                outError = L"ODF 복호화에 실패했습니다.";
                return false;
            }
            // Entries are raw-DEFLATE compressed first, then
            // encrypted with PKCS#7 padding. The checksum covers the
            // first 1024 bytes of the deflated stream.
            if (plain.empty() || plain.back() == 0 || plain.back() > 16 ||
                plain.back() > plain.size())
            {
                outError = L"암호가 맞지 않습니다. (찾은 암호로 복호화할 수 없습니다.)";
                return false;
            }
            size_t pad = plain.back();
            for (size_t i = plain.size() - pad; i < plain.size(); ++i)
                if (plain[i] != pad)
                {
                    outError = L"암호가 맞지 않습니다. (찾은 암호로 복호화할 수 없습니다.)";
                    return false;
                }
            plain.resize(plain.size() - pad);
            size_t checkLen = plain.size() < 1024 ? plain.size() : 1024;
            std::vector<unsigned char> digest =
                Sha256(plain.data(), checkLen);
            if (digest != e.checksum)
            {
                outError = L"암호가 맞지 않습니다. (찾은 암호로 복호화할 수 없습니다.)";
                return false;
            }
            std::vector<unsigned char> inflated;
            if (!InflateRaw(plain, (size_t)e.size, inflated) ||
                (e.size > 0 && inflated.size() != e.size))
            {
                outError = L"ODF 압축 해제에 실패했습니다.";
                return false;
            }
            if (!WriteBinaryFile(tempDir + rel, inflated))
            {
                outError = L"복호화한 파일을 쓸 수 없습니다.";
                return false;
            }
            relPaths.push_back(rel);
        }
        if (!anyEncrypted)
        {
            outError = L"암호가 걸려 있지 않은 ODF 파일입니다.";
            return false;
        }
        int removed = RemoveXmlElement(manifest, "manifest:encryption-data");
        if (removed == 0)
            removed = RemoveXmlElement(manifest, "encryption-data");
        if (!WriteTextFile(tempDir + L"META-INF\\manifest.xml", manifest))
        {
            outError = L"manifest를 쓸 수 없습니다.";
            return false;
        }
        relPaths.push_back(L"META-INF\\manifest.xml");
        if (!CopyFileW(filePath.c_str(), newPath.c_str(), FALSE))
        {
            outError = L"파일을 복사할 수 없습니다.";
            return false;
        }
        std::wstring err7z;
        if (!SevenZipHelper::UpdateFiles(newPath, tempDir, relPaths, &err7z))
        {
            DeleteFileW(newPath.c_str());
            outError = L"암호 해제 파일을 만드는 데 실패했습니다: " + err7z;
            return false;
        }
        outNewPath = newPath;
        return true;
    }

    bool JohnCracker::ExtractHash(const std::wstring& archivePath,
        const std::wstring& hashFile, std::wstring& outError,
        const ProgressCallback& onProgress, const std::atomic<bool>* cancel)
    {
        std::wstring ext = LowerExt(archivePath);
        if (ext == L".ezc")
        {
            // EasyCrypt: native extraction, no John the Ripper needed.
            // The stored SHA-512(password || salt) + salt go into the
            // hash file as "$ezc$<sha512hex>:<salthex>"; HashcatRunner
            // cracks it on the GPU (mode 1710, --hex-salt).
            HANDLE hFile = CreateFileW(archivePath.c_str(), GENERIC_READ,
                FILE_SHARE_READ, NULL, OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL, NULL);
            if (hFile == INVALID_HANDLE_VALUE)
            {
                outError = L"파일을 열 수 없습니다.";
                return false;
            }
            EzcHeaderInfo header;
            bool ok = EzcReadHeader(hFile, header, outError);
            CloseHandle(hFile);
            if (!ok) return false;
            std::string line = "$ezc$" +
                HexEncode(header.passwordHash, 64) + ":" +
                HexEncode(header.salt, 16) + "\n";
            if (!WriteTextFile(hashFile, line))
            {
                outError = L"해시 파일을 만들 수 없습니다: " + hashFile;
                return false;
            }
            return true;
        }
        if (!IsJohnInstalled())
        {
            if (!EnsureJohnInstalled(onProgress, outError, cancel)) return false;
        }
        std::wstring runDir = GetJohnRunDir();
        std::wstring cmd;
        if (ext == L".zip")
            cmd = L"\"" + runDir + L"\\zip2john.exe\" \"" + archivePath + L"\"";
        else if (ext == L".rar")
            cmd = L"\"" + runDir + L"\\rar2john.exe\" \"" + archivePath + L"\"";
        else if (ext == L".7z" || ext == L".pdf")
        {
            if (!EnsurePerlInstalled(onProgress, outError, cancel)) return false;
            std::wstring tool = (ext == L".7z") ? L"7z2john.pl" : L"pdf2john.pl";
            cmd = L"\"" + GetPerlDir() + L"\\portableshell.bat\" \"" +
                runDir + L"\\" + tool + L"\" \"" + archivePath + L"\"";
        }
        else if (ext == L".doc" || ext == L".xls" || ext == L".ppt" ||
                 ext == L".docx" || ext == L".xlsx" || ext == L".pptx" ||
                 ext == L".docm" || ext == L".xlsm" || ext == L".pptm" ||
                 ext == L".xlsb")
        {
            // Office documents: legacy binary (doc/xls/ppt) and OOXML
            // (docx/xlsx/pptx + macro/binary variants). Native
            // extraction via Windows structured storage
            // (StgOpenStorage) -- no Python, no office2john.py.
            // ExtractOfficeHashNative writes the hash file itself.
            return ExtractOfficeHashNative(archivePath, hashFile, outError);
        }
        else if (ext == L".odt" || ext == L".ods" || ext == L".odp")
        {
            // OpenDocument (LibreOffice/OpenOffice): native extraction
            // from META-INF/manifest.xml, like libreoffice2john.py.
            return ExtractOdfHashNative(archivePath, hashFile, outError);
        }
        else
        {
            outError = L"지원하지 않는 형식입니다 (ZIP/RAR/7z/PDF/Office 문서 doc·xls·ppt·docx·xlsx·pptx/ODF odt·ods·odp/EasyCrypt만 가능).";
            return false;
        }

        std::string output;
        DWORD code = 0;
        if (!RunCapture(cmd, output, code, cancel))
        {
            outError = L"해시 추출 도구를 실행할 수 없습니다.";
            return false;
        }
        if (output.empty())
        {
            outError = L"해시를 추출할 수 없습니다. 암호가 걸려 있지 않거나 형식을 읽을 수 없습니다.";
            return false;
        }
        std::ofstream f(hashFile, std::ios::binary | std::ios::trunc);
        if (!f.is_open())
        {
            outError = L"해시 파일을 만들 수 없습니다: " + hashFile;
            return false;
        }
        f.write(output.data(), (std::streamsize)output.size());
        f.close();
        return true;
    }

    // ---- crack session ----

    namespace
    {
        // Built-in incremental charset names in john.conf.
        const char* IncrementalForCharset(const std::string& charset)
        {
            bool d = charset.find_first_of("0123456789") != std::string::npos;
            bool l = charset.find_first_of("abcdefghijklmnopqrstuvwxyz") != std::string::npos;
            bool u = charset.find_first_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") != std::string::npos;
            bool s = charset.size() > 0 &&
                charset.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ") != std::string::npos;
            if (d && !l && !u && !s) return "Digits";
            if (l && !d && !u && !s) return "Lower";
            if (l && d && !u && !s) return "LowerNum";
            if (u && d && !l && !s) return "UpperNum";
            if (u && !d && !l && !s) return "Upper";
            if (l && u && !d && !s) return "Alpha";
            return "ASCII";
        }

        int CharsetSizeForMode(const char* incremental)
        {
            if (!strcmp(incremental, "Digits")) return 10;
            if (!strcmp(incremental, "Lower")) return 26;
            if (!strcmp(incremental, "LowerNum")) return 36;
            if (!strcmp(incremental, "UpperNum")) return 36;
            if (!strcmp(incremental, "Upper")) return 26;
            if (!strcmp(incremental, "Alpha")) return 52;
            return 95; // ASCII
        }

        // Parse a john status line. Accepts both the live line
        // ("123g 0:00:01:23 45.67% ... 1234c/s ... abc123") and
        // --status output ("guesses: 123 ... c/s: 1234 trying: abc").
        bool ParseStatusLine(const std::string& line, uint64_t& guesses,
            double& cps, std::string& trying)
        {
            bool got = false;
            // guesses: N
            size_t p = line.find("guesses:");
            if (p != std::string::npos)
            {
                guesses = strtoull(line.c_str() + p + 8, NULL, 10);
                got = true;
            }
            else
            {
                // "<N>g " at line start
                char* end = NULL;
                unsigned long long v = strtoull(line.c_str(), &end, 10);
                if (end && end != line.c_str() && *end == 'g')
                {
                    guesses = v;
                    got = true;
                }
            }
            // c/s: N  or  Nc/s
            // NOTE (2026-12-02, v1.1.5): john prints the rate with a K/M/G
            // suffix ("22053Kp/s"). The old code walked back digits only, so
            // the 'K' stopped it and cps stayed 0 (speed showed 0/s).
            p = line.find("c/s:");
            if (p != std::string::npos)
            {
                const char* numStart = line.c_str() + p + 4;
                char* numEnd = NULL;
                cps = strtod(numStart, &numEnd);
                if (numEnd && *numEnd == 'K') cps *= 1e3;
                else if (numEnd && *numEnd == 'M') cps *= 1e6;
                else if (numEnd && *numEnd == 'G') cps *= 1e9;
            }
            else
            {
                p = line.find("c/s");
                if (p != std::string::npos && p > 0)
                {
                    size_t end = p;
                    double mult = 1.0;
                    if (end > 0)
                    {
                        char suf = line[end - 1];
                        if (suf == 'K') { mult = 1e3; --end; }
                        else if (suf == 'M') { mult = 1e6; --end; }
                        else if (suf == 'G') { mult = 1e9; --end; }
                    }
                    size_t s = end;
                    while (s > 0 && (isdigit((unsigned char)line[s - 1]) || line[s - 1] == '.'))
                        --s;
                    if (s < end) cps = strtod(line.c_str() + s, NULL) * mult;
                }
            }
            // trying: xxx
            p = line.find("trying:");
            if (p != std::string::npos)
            {
                size_t s = p + 7;
                while (s < line.size() && line[s] == ' ') ++s;
                size_t e = line.find_first_of(" \r\n", s);
                trying = line.substr(s, e == std::string::npos ? e : e - s);
            }
            return got;
        }

    }

    JohnCracker::JohnCracker() {}
    JohnCracker::~JohnCracker()
    {
        Stop();
        if (m_worker.joinable()) m_worker.join();
    }

    bool JohnCracker::Start(const std::wstring& hashFile, Mode mode,
        const std::wstring& wordlistPath, const std::string& charset,
        int minLen, int maxLen, const StatusCallback& onStatus)
    {
        if (IsRunning()) return false;
        Stop();
        if (m_worker.joinable()) m_worker.join();

        m_hashFile = hashFile;
        m_mode = mode;
        m_wordlistPath = wordlistPath;
        m_charset = charset;
        m_minLen = minLen;
        m_maxLen = maxLen;
        m_onStatus = onStatus;
        m_stop = false;
        // Calibrated rate for the live progress display (benchmarked once
        // per format, then cached). First run costs ~6s for the benchmark.
        m_rateCps = GetFormatRate(FormatForHashFile(hashFile));
        {
            std::lock_guard<std::mutex> lk(m_statusMutex);
            m_status = CrackStatus{};
            m_status.running = true;
            m_status.rateCps = m_rateCps;
            m_status.speedCps = m_rateCps;
            m_status.levelText = (mode == Mode::Wordlist)
                ? "사전 탐색 중"
                : "무차별 대입 " + std::to_string(minLen) + "자리부터";
        }
        // NOTE (2026-12-02, v1.1.4): a previous john session can leave a
        // stale ezcrack.rec/.log behind (killed run, crash, or a finished
        // run whose session file john still treats as "in progress"). A new
        // john run with --session=ezcrack then fails immediately with
        // "Crash recovery file is locked: ezcrack.rec" and the dialog shows
        // "John the Ripper가 비정상 종료되었습니다." with 0 guesses.
        // Start() always begins a FRESH crack (the dialog never calls
        // Resume()), so drop the stale session files here. john.pot (the
        // cracked-password database) is NOT touched. If a john process is
        // genuinely still running, DeleteFileW fails silently and john will
        // report the lock error as before.
        DeleteFileW((GetJohnRunDir() + L"\\ezcrack.rec").c_str());
        DeleteFileW((GetJohnRunDir() + L"\\ezcrack.log").c_str());
        m_sessionDir = GetJohnRunDir();
        m_worker = std::thread(&JohnCracker::WorkerMain, this);
        return true;
    }

    void JohnCracker::Stop()
    {
        m_stop = true;
        // v1.3.4: john.exe is a 9KB launcher; the real worker is its child
        // (john-avx2-omp.exe). TerminateProcess on the launcher alone leaves
        // the child running orphaned (CPU burn). Kill the whole job tree.
        if (m_johnJob)
        {
            TerminateJobObject(m_johnJob, 1);
            CloseHandle(m_johnJob);
            m_johnJob = NULL;
        }
        if (m_johnProcess)
        {
            TerminateProcess(m_johnProcess, 1);
            CloseHandle(m_johnProcess);
            m_johnProcess = NULL;
        }
    }

    bool JohnCracker::Resume(const StatusCallback& onStatus)
    {
        if (IsRunning()) return false;
        // Resume re-runs the worker with the same parameters; john restores
        // the session from ezcrack.rec.
        m_onStatus = onStatus;
        m_stop = false;
        {
            std::lock_guard<std::mutex> lk(m_statusMutex);
            m_status.running = true;
            m_status.finished = false;
        }
        m_worker = std::thread(&JohnCracker::WorkerMain, this);
        return true;
    }

    JohnCracker::CrackStatus JohnCracker::GetStatus()
    {
        std::lock_guard<std::mutex> lk(m_statusMutex);
        return m_status;
    }

    std::string JohnCracker::GetLevelText()
    {
        return GetStatus().levelText;
    }

    std::string JohnCracker::FormatForHashFile(const std::wstring& hashFile)
    {
        // Map the hash prefix to the JtR format name used for benchmarking.
        std::ifstream in(hashFile, std::ios::binary);
        if (!in) return "PKZIP";
        char head[16] = {};
        in.read(head, sizeof(head) - 1);
        std::string h(head);
        if (h.rfind("$office$", 0) == 0) return "office";
        if (h.rfind("$oldoffice$", 0) == 0) return "oldoffice";
        if (h.rfind("$odf$", 0) == 0) return "odf";
        if (h.rfind("$pkzip$", 0) == 0) return "PKZIP";
        if (h.rfind("$rar5$", 0) == 0) return "RAR5";
        if (h.rfind("$rar$", 0) == 0) return "rar";
        if (h.rfind("$7z$", 0) == 0) return "7z";
        if (h.rfind("$zip2$", 0) == 0) return "ZIP";
        return "PKZIP";
    }

    double JohnCracker::ParseRateText(const std::string& text)
    {
        // Parse a rate like "31449K c/s" or "22448K c/s" (K/M/G suffix).
        // NOTE (2026-12-02, v1.1.5): the benchmark prints a SPACE between the
        // number and "c/s" ("22448K c/s"), so the char before "c/s" is ' ',
        // not 'K'. Skip whitespace first or the parse returns 0 and the
        // rate falls back to the 10M default.
        size_t p = text.find("c/s");
        if (p == std::string::npos || p == 0) return 0;
        size_t end = p;
        while (end > 0 && (text[end - 1] == ' ' || text[end - 1] == '\t')) --end;
        double mult = 1.0;
        if (end > 0)
        {
            char suf = text[end - 1];
            if (suf == 'K') { mult = 1e3; --end; }
            else if (suf == 'M') { mult = 1e6; --end; }
            else if (suf == 'G') { mult = 1e9; --end; }
        }
        size_t st = end;
        while (st > 0 && (isdigit((unsigned char)text[st - 1]) || text[st - 1] == '.'))
            --st;
        if (st >= end) return 0;
        return strtod(text.c_str() + st, NULL) * mult;
    }

    double JohnCracker::GetFormatRate(const std::string& format)
    {
        // One-time benchmark per format, cached in the John dir. john prints
        // NO live status to a pipe, so the current-length display is derived
        // from this calibrated rate x elapsed time.
        std::wstring fmtW(format.begin(), format.end());
        std::wstring cache = GetJohnDir() + L"\\rate_" + fmtW + L".txt";
        {
            std::ifstream in(cache);
            double v = 0;
            if (in && (in >> v) && v > 0) return v;
        }
        std::wstring cmd = L"\"" + GetJohnExe() + L"\" --test --format=" + fmtW;
        std::string out;
        DWORD exitCode = 0;
        double rate = 0;
        if (RunCapture(cmd, out, exitCode) && exitCode == 0)
        {
            // "Only one salt" matches a single-hash crack; fall back to
            // "Many salts" when it is absent.
            size_t pos = out.find("Only one salt:");
            if (pos == std::string::npos) pos = out.find("Many salts:");
            if (pos == std::string::npos) pos = out.find("Raw:");
            if (pos != std::string::npos)
                rate = ParseRateText(out.substr(pos));
        }
        if (rate > 0)
        {
            std::ofstream f(cache);
            if (f) f << rate;
            return rate;
        }
        // Benchmark failed: generic fallback (PKZIP-class speed). The level
        // boundaries are ~36x apart, so even a rough rate lands on the
        // right length in almost every case.
        return 10000000.0;
    }

    std::string JohnCracker::BuildLevelText(uint64_t guesses)
    {
        if (m_mode == Mode::Wordlist)
        {
            size_t slash = m_wordlistPath.find_last_of(L"\\/");
            std::wstring name = (slash == std::wstring::npos)
                ? m_wordlistPath : m_wordlistPath.substr(slash + 1);
            return "사전: " + WstrToUtf8(name) + " (규칙 적용)";
        }
        const char* inc = IncrementalForCharset(m_charset);
        int c = CharsetSizeForMode(inc);
        // Current length: smallest L with sum_{i=1..L} c^i >= guesses.
        uint64_t cum = 0, pow = 1;
        int len = m_minLen;
        for (int l = 1; l <= m_maxLen; ++l)
        {
            if (pow > UINT64_MAX / (uint64_t)c) break;
            pow *= (uint64_t)c;
            if (cum > UINT64_MAX - pow) { cum = UINT64_MAX; break; }
            cum += pow;
            if (guesses <= cum) { len = l; break; }
            len = l;
        }
        if (len < m_minLen) len = m_minLen;
        std::string charsetDesc;
        bool d = m_charset.find_first_of("0123456789") != std::string::npos;
        bool l = m_charset.find_first_of("abcdefghijklmnopqrstuvwxyz") != std::string::npos;
        bool u = m_charset.find_first_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") != std::string::npos;
        bool s = m_charset.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ") != std::string::npos;
        if (d) charsetDesc += "숫자";
        if (l) charsetDesc += (charsetDesc.empty() ? "" : "+") + std::string("소문자");
        if (u) charsetDesc += (charsetDesc.empty() ? "" : "+") + std::string("대문자");
        if (s) charsetDesc += (charsetDesc.empty() ? "" : "+") + std::string("기호");
        return "무차별 대입 " + std::to_string(len) + "자리 (" + charsetDesc + ")";
    }

    void JohnCracker::WorkerMain()
    {
        std::wstring johnExe = GetJohnExe();
        std::wstring session = L"ezcrack";
        std::wstring cmd;
        if (m_mode == Mode::Wordlist)
        {
            cmd = L"\"" + johnExe + L"\" --session=" + session +
                L" --wordlist=\"" + m_wordlistPath + L"\" --rules \"" + m_hashFile + L"\"";
        }
        else
        {
            const char* inc = IncrementalForCharset(m_charset);
            std::wstring incW(inc, inc + strlen(inc));
            cmd = L"\"" + johnExe + L"\" --session=" + session +
                L" --incremental=" + incW +
                L" --min-length=" + std::to_wstring(m_minLen) +
                L" --max-length=" + std::to_wstring(m_maxLen) +
                L" \"" + m_hashFile + L"\"";
        }

        SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
        HANDLE hRead = NULL, hWrite = NULL;
        if (!CreatePipe(&hRead, &hWrite, &sa, 0))
        {
            std::lock_guard<std::mutex> lk(m_statusMutex);
            m_status.running = false;
            m_status.finished = true;
            m_status.error = L"파이프를 만들 수 없습니다.";
            if (m_onStatus) m_onStatus();
            return;
        }
        SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si = { sizeof(si) };
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        si.hStdOutput = hWrite;
        si.hStdError = hWrite;
        PROCESS_INFORMATION pi = { 0 };
        std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
        cmdBuf.push_back(L'\0');
        // Run with run dir as CWD so john finds john.conf / .chr files.
        std::wstring runDir = GetJohnRunDir();
        BOOL ok = CreateProcessW(NULL, cmdBuf.data(), NULL, NULL, TRUE,
            CREATE_NO_WINDOW, NULL, runDir.c_str(), &si, &pi);
        CloseHandle(hWrite);
        if (!ok)
        {
            CloseHandle(hRead);
            std::lock_guard<std::mutex> lk(m_statusMutex);
            m_status.running = false;
            m_status.finished = true;
            m_status.error = L"John the Ripper를 실행할 수 없습니다.";
            if (m_onStatus) m_onStatus();
            return;
        }
        m_johnProcess = pi.hProcess;
        // v1.3.4: put the launcher in a job object so stopping kills the
        // whole tree (launcher + john-avx2-omp.exe child). KILL_ON_JOB_CLOSE
        // also kills john if PassBk itself is killed/crashes (no orphan).
        {
            HANDLE hJob = CreateJobObjectW(NULL, NULL);
            if (hJob)
            {
                JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli = {};
                jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
                SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli));
                if (AssignProcessToJobObject(hJob, pi.hProcess))
                    m_johnJob = hJob;
                else
                    CloseHandle(hJob);
            }
        }

        auto startTime = std::chrono::steady_clock::now();
        std::string lineBuf;
        char buf[4096];
        DWORD read = 0;
        while (true)
        {
            if (m_stop.load())
            {
                HANDLE hJob = m_johnJob; // may be NULL if Stop() already closed it
                if (hJob) TerminateJobObject(hJob, 1);
                TerminateProcess(pi.hProcess, 1);
                break;
            }
            DWORD avail = 0;
            while (PeekNamedPipe(hRead, NULL, 0, NULL, &avail, NULL) && avail > 0)
            {
                if (ReadFile(hRead, buf, sizeof(buf) - 1, &read, NULL) && read > 0)
                {
                    for (DWORD i = 0; i < read; ++i)
                    {
                        char ch = buf[i];
                        if (ch == '\n' || ch == '\r')
                        {
                            if (!lineBuf.empty())
                            {
                                uint64_t g = 0;
                                double cps = 0;
                                std::string trying;
                                if (ParseStatusLine(lineBuf, g, cps, trying))
                                {
                                    std::lock_guard<std::mutex> lk(m_statusMutex);
                                    if (cps > 0) m_status.speedCps = cps;
                                    if (!trying.empty()) m_status.currentTry = trying;
                                    m_status.elapsedSec = (uint64_t)std::chrono::duration_cast<std::chrono::seconds>(
                                        std::chrono::steady_clock::now() - startTime).count();
                                    // NOTE (2026-12-02, v1.1.5): the "<N>g" in john's live
                                    // line is the CRACKED count (0 until a password is
                                    // found), NOT the tried count. Feeding it to
                                    // BuildLevelText kept the level stuck at the initial
                                    // length ("1자리부터") forever. The level and the
                                    // "tried" count come from rate x elapsed instead.
                                    // ("guesses: N" in the end summary IS the tried count.)
                                    if (lineBuf.find("guesses:") != std::string::npos && g > 0)
                                    {
                                        if (g > m_status.guesses) m_status.guesses = g;
                                    }
                                    else
                                    {
                                        uint64_t tried = (uint64_t)(m_status.speedCps * (double)m_status.elapsedSec);
                                        if (tried > m_status.guesses) m_status.guesses = tried;
                                    }
                                    m_status.levelText = BuildLevelText(m_status.guesses);
                                    if (m_onStatus) m_onStatus();
                                }
                                lineBuf.clear();
                            }
                        }
                        else lineBuf.push_back(ch);
                    }
                }
                else break;
            }
            if (WaitForSingleObject(pi.hProcess, 50) == WAIT_OBJECT_0) break;
            // Progress refresh (1s throttle): john prints no live status to
            // a pipe, so elapsed / tried / level are derived from the
            // calibrated rate x elapsed time. Without this the level label
            // stays at the initial length forever.
            {
                auto now = std::chrono::steady_clock::now();
                uint64_t elapsed = (uint64_t)std::chrono::duration_cast<std::chrono::seconds>(now - startTime).count();
                std::lock_guard<std::mutex> lk(m_statusMutex);
                if (elapsed != m_status.elapsedSec)
                {
                    m_status.elapsedSec = elapsed;
                    if (m_mode == Mode::BruteForce && m_rateCps > 0)
                    {
                        uint64_t tried = (uint64_t)(m_rateCps * (double)elapsed);
                        if (tried > m_status.guesses) m_status.guesses = tried;
                        m_status.levelText = BuildLevelText(m_status.guesses);
                    }
                    if (m_onStatus) m_onStatus();
                }
            }
        }

        // Drain remaining output.
        DWORD avail = 0;
        while (PeekNamedPipe(hRead, NULL, 0, NULL, &avail, NULL) && avail > 0)
        {
            if (ReadFile(hRead, buf, sizeof(buf) - 1, &read, NULL) && read > 0)
            {
                for (DWORD i = 0; i < read; ++i)
                {
                    char ch = buf[i];
                    if (ch == '\n' || ch == '\r')
                    {
                        if (!lineBuf.empty())
                        {
                            uint64_t g = 0;
                            double cps = 0;
                            std::string trying;
                            if (ParseStatusLine(lineBuf, g, cps, trying))
                            {
                                std::lock_guard<std::mutex> lk(m_statusMutex);
                                if (cps > 0) m_status.speedCps = cps;
                                if (!trying.empty()) m_status.currentTry = trying;
                                if (lineBuf.find("guesses:") != std::string::npos && g > 0)
                                {
                                    if (g > m_status.guesses) m_status.guesses = g;
                                }
                                else
                                {
                                    uint64_t tried = (uint64_t)(m_status.speedCps * (double)m_status.elapsedSec);
                                    if (tried > m_status.guesses) m_status.guesses = tried;
                                }
                                m_status.levelText = BuildLevelText(m_status.guesses);
                            }
                            lineBuf.clear();
                        }
                    }
                    else lineBuf.push_back(ch);
                }
            }
            else break;
        }

        DWORD exitCode = 0;
        GetExitCodeProcess(pi.hProcess, &exitCode);
        CloseHandle(pi.hThread);
        CloseHandle(hRead);
        if (m_johnProcess == pi.hProcess) m_johnProcess = NULL;
        if (m_johnJob) { CloseHandle(m_johnJob); m_johnJob = NULL; }

        bool stopped = m_stop.load();
        RefreshFoundPassword();
        {
            std::lock_guard<std::mutex> lk(m_statusMutex);
            m_status.running = false;
            m_status.finished = true;
            m_status.elapsedSec = (uint64_t)std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - startTime).count();
            if (!stopped && !m_status.found && exitCode != 0)
                m_status.error = L"John the Ripper가 비정상 종료되었습니다.";
            if (m_onStatus) m_onStatus();
        }
    }

    void JohnCracker::RefreshFoundPassword()
    {
        std::wstring cmd = L"\"" + GetJohnExe() + L"\" --show \"" + m_hashFile + L"\"";
        std::string output;
        DWORD code = 0;
        if (!RunCapture(cmd, output, code)) return;
        std::istringstream ss(output);
        std::string line;
        while (std::getline(ss, line))
        {
            std::string t = TrimStr(line);
            if (t.empty()) continue;
            // john --show prints cracked entries in one of two shapes:
            //   <name>:<password>                          (e.g. ZIP: "test.zip:dragon")
            //   <name>:<password>:<uid>:<gid>:<gecos>:...  (passwd-style, e.g. RAR)
            // The old code required TWO colons, so ZIP entries (one colon) were
            // skipped and a cracked ZIP password was reported as "not found".
            // (2026-12-02: user report "found but no password" — verified: john
            //  1.9.1-ce --show really prints "test.zip:dragon" for pkzip hashes.)
            // Header/summary lines must be skipped ("Using default input encoding:
            // UTF-8" has a colon too, and "N password hash(es) cracked, ...").
            if (t.rfind("Session", 0) == 0 || t.rfind("Loaded", 0) == 0 ||
                t.rfind("Using", 0) == 0 || t.rfind("Will run", 0) == 0 ||
                t.rfind("Press", 0) == 0 || t.rfind("Node", 0) == 0 ||
                t.find("password hash") != std::string::npos)
                continue;
            size_t first = t.find(':');
            if (first == std::string::npos) continue;
            size_t second = t.find(':', first + 1);
            // One colon: the rest of the line is the password.
            // Two or more: the password is between the first and second colon.
            std::string pw = (second == std::string::npos)
                ? t.substr(first + 1)
                : t.substr(first + 1, second - first - 1);
            pw = TrimStr(pw);
            if (pw.empty()) continue;
            // JtR prints the literal placeholder "NO PASSWORD" for a hash it
            // lists without a cracked password (seen when the hash file was
            // contaminated with zip2john stderr). It is never a real password
            // (extraction with it fails with exit code 2), so never accept
            // it as "found" -- keep searching / report not found instead.
            if (pw == "NO PASSWORD") continue;
            std::lock_guard<std::mutex> lk(m_statusMutex);
            m_status.found = true;
            m_status.foundPassword = pw;
            return;
        }
    }

    uint64_t JohnCracker::GetTotalGuesses()
    {
        if (m_mode != Mode::BruteForce) return 0;
        const char* inc = IncrementalForCharset(m_charset);
        int c = CharsetSizeForMode(inc);
        uint64_t cum = 0, pow = 1;
        for (int l = 1; l <= m_maxLen; ++l)
        {
            if (pow > UINT64_MAX / (uint64_t)c) return UINT64_MAX;
            pow *= (uint64_t)c;
            if (cum > UINT64_MAX - pow) return UINT64_MAX;
            cum += pow;
        }
        return cum;
    }
}
