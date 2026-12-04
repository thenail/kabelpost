#include "pch.h"
#include "Native/Credentials.h"

#include <wincred.h>
#pragma comment(lib, "advapi32.lib")

namespace Kabelpost::Native::Credentials
{
    std::wstring ImapTarget(std::wstring const& address)
    {
        return L"Kabelpost:imap:" + address;
    }

    std::wstring RelayTarget(std::wstring const& address)
    {
        return L"Kabelpost:relay:" + address;
    }

    std::wstring SignInTarget(std::string const& service, std::wstring const& address)
    {
        return L"Kabelpost:" + std::wstring(service.begin(), service.end()) + L":" + address;
    }

    namespace
    {
        // One credential holds 2,560 bytes; a refresh token can be longer.
        // A longer secret goes in parts - "<target>#1", "#2", ... - and the
        // credential itself holds only how many there are.
        constexpr size_t PartSize = 2048;
        constexpr std::string_view PartsMarker{ "\x01parts:" };

        std::wstring PartTarget(std::wstring const& target, size_t index)
        {
            return target + L"#" + std::to_wstring(index);
        }

        bool Write(std::wstring const& target, std::wstring const& userName, std::string_view secret)
        {
            CREDENTIALW credential{};
            credential.Type = CRED_TYPE_GENERIC;
            credential.TargetName = const_cast<wchar_t*>(target.c_str());
            credential.UserName = const_cast<wchar_t*>(userName.c_str());
            credential.CredentialBlobSize = static_cast<DWORD>(secret.size());
            credential.CredentialBlob = reinterpret_cast<BYTE*>(const_cast<char*>(secret.data()));
            // This user, this PC: not roamed to other machines.
            credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
            return CredWriteW(&credential, 0) != FALSE;
        }

        std::optional<std::string> ReadOne(std::wstring const& target)
        {
            PCREDENTIALW credential = nullptr;
            if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &credential))
                return std::nullopt;

            std::string secret(reinterpret_cast<char const*>(credential->CredentialBlob), credential->CredentialBlobSize);
            SecureZeroMemory(credential->CredentialBlob, credential->CredentialBlobSize);
            CredFree(credential);
            return secret;
        }

        size_t PartCount(std::string const& stored)
        {
            if (stored.rfind(PartsMarker, 0) != 0) return 0;
            return static_cast<size_t>(std::strtoul(stored.c_str() + PartsMarker.size(), nullptr, 10));
        }
    }

    bool Save(std::wstring const& target, std::wstring const& userName, std::string const& secret)
    {
        // Written over what is there, so a failure keeps the old secret;
        // parts the old one had and the new one has not are deleted after.
        size_t oldParts = 0;
        if (auto stored = ReadOne(target)) oldParts = PartCount(*stored);

        size_t parts = 0;
        if (secret.size() <= PartSize)
        {
            if (!Write(target, userName, secret)) return false;
        }
        else
        {
            parts = (secret.size() + PartSize - 1) / PartSize;
            for (size_t i = 0; i < parts; ++i)
                if (!Write(PartTarget(target, i + 1), userName, std::string_view(secret).substr(i * PartSize, PartSize)))
                    return false;
            if (!Write(target, userName, std::string(PartsMarker) + std::to_string(parts))) return false;
        }
        for (size_t i = parts; i < oldParts; ++i)
            CredDeleteW(PartTarget(target, i + 1).c_str(), CRED_TYPE_GENERIC, 0);
        return true;
    }

    std::optional<std::string> Read(std::wstring const& target)
    {
        auto stored = ReadOne(target);
        if (!stored) return std::nullopt;
        size_t parts = PartCount(*stored);
        if (parts == 0) return stored;

        std::string secret;
        for (size_t i = 0; i < parts; ++i)
        {
            auto part = ReadOne(PartTarget(target, i + 1));
            if (!part)
            {
                SecureZeroMemory(secret.data(), secret.size());
                return std::nullopt;
            }
            secret += *part;
            SecureZeroMemory(part->data(), part->size());
        }
        return secret;
    }

    void Remove(std::wstring const& target)
    {
        if (auto stored = ReadOne(target))
            for (size_t i = 0, parts = PartCount(*stored); i < parts; ++i)
                CredDeleteW(PartTarget(target, i + 1).c_str(), CRED_TYPE_GENERIC, 0);
        CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0);
    }
}
