#include "pch.h"
#include "Ai/ModelFiles.h"
#include "Native/Shell.h"
#include "Store/MailStore.h"
#include "Trace.h"

#include <bcrypt.h>
#include <winhttp.h>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "winhttp.lib")

namespace Kabelpost::Ai::ModelFiles
{
    namespace
    {
        struct Handle
        {
            HINTERNET Value{};
            explicit Handle(HINTERNET v) : Value(v) {}
            ~Handle() { if (Value) WinHttpCloseHandle(Value); }
            operator HINTERNET() const { return Value; }
            Handle(Handle const&) = delete;
            Handle& operator=(Handle const&) = delete;
        };

        uint64_t FileSize(std::wstring const& path)
        {
            WIN32_FILE_ATTRIBUTE_DATA data{};
            if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return 0;
            return (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
        }

        std::string Sha256(std::wstring const& path, std::atomic<bool> const& cancel)
        {
            HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                      FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
            if (file == INVALID_HANDLE_VALUE) return {};
            BCRYPT_HASH_HANDLE hash = nullptr;
            BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash, nullptr, 0, nullptr, 0, 0);
            std::vector<unsigned char> buffer(4 * 1024 * 1024);
            DWORD read = 0;
            while (!cancel && ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr) && read > 0)
                BCryptHashData(hash, buffer.data(), read, 0);
            CloseHandle(file);
            unsigned char digest[32]{};
            BCryptFinishHash(hash, digest, sizeof(digest), 0);
            BCryptDestroyHash(hash);
            if (cancel) return {};
            static constexpr char Digits[] = "0123456789abcdef";
            std::string hex;
            for (auto b : digest)
            {
                hex.push_back(Digits[b >> 4]);
                hex.push_back(Digits[b & 15]);
            }
            return hex;
        }
    }

    std::wstring Folder()
    {
        auto store = Core::Store::MailStore::DefaultPath();
        auto folder = store.substr(0, store.find_last_of(L'\\')) + L"\\Models";
        CreateDirectoryW(folder.c_str(), nullptr);
        return folder;
    }

    std::wstring PathOf(Core::Assistant::ModelInfo const& model)
    {
        return Folder() + L"\\" + model.File;
    }

    bool IsHere(Core::Assistant::ModelInfo const& model)
    {
        return FileSize(PathOf(model)) == model.Size;
    }

    uint64_t Partial(Core::Assistant::ModelInfo const& model)
    {
        return FileSize(PathOf(model) + L".part");
    }

    void Remove(Core::Assistant::ModelInfo const& model)
    {
        DeleteFileW(PathOf(model).c_str());
        DeleteFileW((PathOf(model) + L".part").c_str());
    }

    Memory CurrentMemory()
    {
        MEMORYSTATUSEX status{ sizeof(status) };
        GlobalMemoryStatusEx(&status);
        return { status.ullAvailPhys, status.ullTotalPhys };
    }

    std::wstring Download(Core::Assistant::ModelInfo const& model, std::function<void(uint64_t)> const& progress,
                          std::atomic<bool> const& cancel)
    {
        auto target = PathOf(model);
        auto part = target + L".part";
        uint64_t have = FileSize(part);
        if (have > model.Size)
        {
            DeleteFileW(part.c_str());
            have = 0;
        }

        if (have < model.Size)
        {
            URL_COMPONENTS parts{ sizeof(parts) };
            wchar_t host[256]{}, path[2048]{};
            parts.lpszHostName = host;
            parts.dwHostNameLength = static_cast<DWORD>(std::size(host));
            parts.lpszUrlPath = path;
            parts.dwUrlPathLength = static_cast<DWORD>(std::size(path));
            if (!WinHttpCrackUrl(model.Url.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS)
                return L"The model's address is not HTTPS.";

            Handle session{ WinHttpOpen((L"Kabelpost/" + Native::Shell::Version()).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0) };
            if (!session) return L"Windows could not open a connection.";
            WinHttpSetTimeouts(session, 15000, 15000, 30000, 60000);
            Handle connection{ WinHttpConnect(session, host, parts.nPort, 0) };
            Handle request{ connection ? WinHttpOpenRequest(connection, L"GET", path, nullptr, WINHTTP_NO_REFERER,
                                                            WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                                       : nullptr };
            if (!request) return L"Could not reach " + std::wstring(host) + L".";

            // On from where the last try stopped.
            std::wstring range = have ? L"Range: bytes=" + std::to_wstring(have) + L"-\r\n" : L"";
            if (!WinHttpSendRequest(request, range.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : range.c_str(),
                                    static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
                !WinHttpReceiveResponse(request, nullptr))
                return L"The download could not start (" + std::to_wstring(GetLastError()) + L").";
            DWORD status = 0, size = sizeof(status);
            WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                                &status, &size, WINHTTP_NO_HEADER_INDEX);
            if (status == 200) have = 0; // the server sends it all again
            else if (status != 206) return L"The server answered " + std::to_wstring(status) + L".";

            HANDLE file = CreateFileW(part.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) return L"The model's file could not be written.";
            LARGE_INTEGER at{};
            at.QuadPart = static_cast<LONGLONG>(have);
            SetFilePointerEx(file, at, nullptr, FILE_BEGIN);
            SetEndOfFile(file);

            std::vector<char> buffer(1024 * 1024);
            std::wstring error;
            ULONGLONG lastReport = 0;
            while (!cancel)
            {
                DWORD read = 0;
                if (!WinHttpReadData(request, buffer.data(), static_cast<DWORD>(buffer.size()), &read))
                {
                    error = L"The connection broke off; the download goes on from here next time.";
                    break;
                }
                if (read == 0) break;
                DWORD written = 0;
                if (!WriteFile(file, buffer.data(), read, &written, nullptr) || written != read)
                {
                    error = L"The disk is full, or the file could not be written.";
                    break;
                }
                have += read;
                if (GetTickCount64() - lastReport > 250)
                {
                    lastReport = GetTickCount64();
                    if (progress) progress(have);
                }
            }
            CloseHandle(file);
            if (progress) progress(have);
            if (cancel) return L"Cancelled.";
            if (!error.empty()) return error;
            if (have != model.Size) return L"The download ended early; it goes on from here next time.";
        }

        // Only a file whose checksum is the pinned one is used.
        auto hash = Sha256(part, cancel);
        if (cancel) return L"Cancelled.";
        if (hash != model.Sha256)
        {
            DeleteFileW(part.c_str());
            Trace::Log(L"ai: " + model.File + L" checksum did not match");
            return L"The downloaded file is not the one expected, and was removed.";
        }
        DeleteFileW(target.c_str());
        if (!MoveFileW(part.c_str(), target.c_str())) return L"The model's file could not be put in place.";
        Trace::Log(L"ai: " + model.File + L" downloaded and checked");
        return {};
    }
}
