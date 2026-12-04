#include "pch.h"
#include "Logos.h"
#include "Native/Net.h"
#include "Render/Bimi.h"
#include "Store/MailStore.h"

#include <filesystem>
#include <fstream>

namespace Kabelpost::Logos
{
    namespace
    {
        namespace fs = std::filesystem;
        namespace Bimi = ::Kabelpost::Core::Render::Bimi;

        /// A logo kept a month; a domain without one asked again after a
        /// week - it may have published one since.
        constexpr auto KeepLogo = std::chrono::hours(24 * 30);
        constexpr auto KeepNone = std::chrono::hours(24 * 7);

        fs::path Folder()
        {
            auto store = fs::path(::Kabelpost::Core::Store::MailStore::DefaultPath());
            return store.parent_path() / L"Logos";
        }

        /// The domain as a file name: already only letters, digits, - and .
        /// (Bimi::VerifiedDomain); anything else refused.
        std::optional<fs::path> FileFor(std::string const& domain, wchar_t const* extension)
        {
            if (domain.empty() || domain.size() > 200) return std::nullopt;
            for (char c : domain)
                if (!(isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '.')) return std::nullopt;
            return Folder() / (std::wstring(domain.begin(), domain.end()) + extension);
        }

        bool Fresh(fs::path const& file, std::chrono::hours keep)
        {
            std::error_code error;
            auto written = fs::last_write_time(file, error);
            return !error && fs::file_time_type::clock::now() - written < keep;
        }

        void Write(fs::path const& file, std::string const& bytes)
        {
            std::error_code error;
            fs::create_directories(file.parent_path(), error);
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        }
    }

    std::optional<std::string> KeptSvg(std::string const& domain)
    {
        auto svg = FileFor(domain, L".svg");
        auto none = FileFor(domain, L".none");
        if (!svg || !none) return std::string();
        if (Fresh(*svg, KeepLogo))
        {
            std::ifstream in(*svg, std::ios::binary);
            std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (!Bimi::LogoData(bytes).empty()) return bytes;
        }
        if (Fresh(*none, KeepNone)) return std::string();
        return std::nullopt;
    }

    std::optional<std::wstring> Kept(std::string const& domain)
    {
        auto svg = KeptSvg(domain);
        if (!svg) return std::nullopt;
        return Bimi::LogoData(*svg);
    }

    std::wstring LookUp(std::string const& domain)
    {
        auto svg = FileFor(domain, L".svg");
        auto none = FileFor(domain, L".none");
        if (!svg || !none) return {};

        std::optional<std::wstring> address;
        for (auto const& name : Bimi::LookupNames(domain))
        {
            for (auto const& record : ::Kabelpost::Native::Net::TextRecords(std::wstring(name.begin(), name.end())))
                if (auto found = Bimi::LogoAddress(record))
                {
                    address = found;
                    break;
                }
            if (address) break;
        }
        std::string bytes;
        if (address)
            if (auto body = ::Kabelpost::Native::Net::HttpsGet(*address)) bytes = *body;
        auto logo = Bimi::LogoData(bytes);

        std::error_code error;
        if (logo.empty())
        {
            fs::remove(*svg, error);
            Write(*none, {});
            return {};
        }
        fs::remove(*none, error);
        Write(*svg, bytes);
        return logo;
    }
}
