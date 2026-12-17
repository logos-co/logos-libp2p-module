#include <logos_test.h>
#include <plugin.h>

#include <string>

using NoArgs = StdLogosResult (Libp2pModuleImpl::*)();
using StartAdvertising = StdLogosResult (Libp2pModuleImpl::*)(const std::string&, const std::string&);
using Lookup = StdLogosResult (Libp2pModuleImpl::*)(const std::string&);
using LookupWithTimeout =
    StdLogosResult (Libp2pModuleImpl::*)(const std::string&, const std::string&, int64_t);

// Compile-time check: overload resolution fails here if a signature goes away.
[[maybe_unused]] constexpr NoArgs kDiscoStart = &Libp2pModuleImpl::discoStart;
[[maybe_unused]] constexpr NoArgs kDiscoStop = &Libp2pModuleImpl::discoStop;
[[maybe_unused]] constexpr StartAdvertising kStart = &Libp2pModuleImpl::discoStartAdvertising;
[[maybe_unused]] constexpr Lookup kLookup = &Libp2pModuleImpl::discoLookup;
[[maybe_unused]] constexpr LookupWithTimeout kLookupWithTimeout = &Libp2pModuleImpl::discoLookup;

LOGOS_TEST(disco_spec_signatures_exist) {
    LOGOS_ASSERT_TRUE(true);
}
