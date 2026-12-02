#include "JohnCracker.h"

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
#include <objbase.h>
#pragma comment(lib, "ole32.lib")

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
            std::vector<unsigned char>& out)
        {
            IStream* s = NULL;
            HRESULT hr = st->OpenStream(name, NULL,
                STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &s);
            if (FAILED(hr) || !s) return false;
            STATSTG stg = {};
            if (FAILED(s->Stat(&stg, STATFLAG_NONAME)) ||
                stg.cbSize.QuadPart == 0 || stg.cbSize.QuadPart > (ULONGLONG)16 * 1024 * 1024)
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

        // Legacy .xls (RC4, no EncryptionInfo stream): scan the Workbook /
        // Book stream for the FILEPASS record (BIFF type 0x2f) and extract
        // the salt / verifier / verifierHash. Mirrors office2john.py
        // find_rc4_passinfo_xls (simple RC4 header only; the CryptoAPI
        // variant is rare for .xls and is not supported natively).
        bool BuildRc4Hash(const std::vector<unsigned char>& wb, std::string& outHash)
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
                        return false; // XOR obfuscation, not a real password
                    if (len >= 54 && d[0] == 1 && d[1] == 0 && d[2] == 1 &&
                        d[3] == 0 && d[4] == 1 && d[5] == 0)
                    {
                        // Simple RC4 header: salt(16) verifier(16) hash(16)
                        const unsigned char* salt = d + 6;
                        const unsigned char* verifier = d + 22;
                        const unsigned char* vhash = d + 38;
                        outHash = "$oldoffice$0*" +
                            HexEncode(salt, 16) + "*" +
                            HexEncode(verifier, 16) + "*" +
                            HexEncode(vhash, 16);
                        return true;
                    }
                    return false; // CryptoAPI RC4 variant: not supported
                }
                pos += len;
            }
            return false;
        }

        // Native Office hash extraction (no Python, no office2john.py).
        // Opens the OLE compound document with Windows structured storage,
        // reads EncryptionInfo (Agile/2007) or, for legacy .xls, the
        // Workbook FILEPASS record. Writes the clean hash to hashFile.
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
                // Legacy .xls: no EncryptionInfo stream, look for FILEPASS.
                std::vector<unsigned char> wb;
                if (ReadOleStream(st, L"Workbook", wb) ||
                    ReadOleStream(st, L"Book", wb))
                {
                    if (BuildRc4Hash(wb, hash))
                        ok = true;
                    else
                        outError = L"구형 엑셀(RC4) 해시를 읽을 수 없습니다.";
                }
                else
                {
                    outError = L"Office 해시를 추출할 수 없습니다. 암호가 걸려 있지 않거나 형식을 읽을 수 없습니다.";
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

    bool JohnCracker::ExtractHash(const std::wstring& archivePath,
        const std::wstring& hashFile, std::wstring& outError,
        const ProgressCallback& onProgress, const std::atomic<bool>* cancel)
    {
        if (!IsJohnInstalled())
        {
            if (!EnsureJohnInstalled(onProgress, outError, cancel)) return false;
        }
        std::wstring runDir = GetJohnRunDir();
        std::wstring ext = LowerExt(archivePath);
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
        else if (ext == L".xlsx" || ext == L".xls")
        {
            // Office (Excel): native extraction via Windows structured
            // storage (StgOpenStorage) -- no Python, no office2john.py.
            // ExtractOfficeHashNative writes the hash file itself.
            return ExtractOfficeHashNative(archivePath, hashFile, outError);
        }
        else
        {
            outError = L"지원하지 않는 형식입니다 (ZIP/RAR/7z/PDF/엑셀만 가능).";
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
