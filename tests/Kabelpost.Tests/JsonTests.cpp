#include "Test.h"
#include "Json.h"

using namespace Kabelpost::Core;

TEST(Json_RoundTripsNestedValues)
{
    auto list = Json::Value::MakeArray();
    list.Append(1);
    list.Append(L"två");
    list.Append(true);

    auto root = Json::Value::MakeObject();
    root.Set(L"name", L"Kabelpost");
    root.Set(L"list", std::move(list));
    root.Set(L"nothing", Json::Value{});

    auto parsed = Json::Parse(Json::Write(root));
    CHECK(parsed.has_value());
    CHECK_EQ(std::wstring(L"Kabelpost"), parsed->Find(L"name")->AsString().value());
    CHECK_EQ(size_t{ 3 }, parsed->Find(L"list")->Items().size());
    CHECK_EQ(std::wstring(L"två"), parsed->Find(L"list")->Items()[1].AsString().value());
    CHECK(parsed->Find(L"nothing")->IsNull());
}

TEST(Json_RejectsMalformedText)
{
    CHECK(!Json::Parse(L"{\"a\": }").has_value());
    CHECK(!Json::Parse(L"[1, 2").has_value());
    CHECK(!Json::Parse(L"").has_value());
}

TEST(Json_Utf8RoundTripsNonAscii)
{
    std::wstring text = L"Hej då, åäö ÅÄÖ – 📬";
    CHECK_EQ(text, Json::FromUtf8(Json::ToUtf8(text)));
}
