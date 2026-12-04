#include "Test.h"
#include <cstdio>
#include "Store/MailStore.h"
#include "Json.h"

int main()
{
    int failed = 0;

    for (auto const& test : Test::Registry())
    {
        try
        {
            test.Body();
        }
        catch (Test::Failure const& failure)
        {
            ++failed;
            std::printf("FAIL  %s\n      %s\n", test.Name, failure.Message.c_str());
        }
        catch (Kabelpost::Core::Store::StoreError const& error)
        {
            ++failed;
            std::printf("FAIL  %s\n      store: %s\n", test.Name, Kabelpost::Core::Json::ToUtf8(error.Message).c_str());
        }
        catch (std::exception const& ex)
        {
            ++failed;
            std::printf("FAIL  %s\n      threw: %s\n", test.Name, ex.what());
        }
        catch (...)
        {
            // Core's own error types (TransportError, ImapError, StoreError)
            // are not std::exceptions; one escaping is still a failure.
            ++failed;
            std::printf("FAIL  %s\n      threw something other than a std::exception\n", test.Name);
        }
    }

    std::printf("\n%zu tests, %d failed\n", Test::Registry().size(), failed);
    return failed;
}
