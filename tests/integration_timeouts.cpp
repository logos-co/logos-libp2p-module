#include <logos_test.h>
#include <plugin.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <vector>
#include "test_helpers.h"

namespace {
constexpr int64_t kPastDefaultAwaitMs = kDefaultOpTimeoutMs + 2000;
// A timed-out read resets the stream, so the client read must not expire before the server read.
constexpr int64_t kClientReadMs = kPastDefaultAwaitMs + 2000;
const std::string kSilentService = "silent-lookup-service";

// Their peer ids fall in buckets 0, 1 and 2 of kSilentService, so the walk waits on each in turn.
const std::vector<std::string> kSilentPeerKeys = {
    "080112405e806f9d258a2386ee11947b3307f7a194ae760a1e728483cf1ce57786678a78e4c119ccb0894c60a5ea7c9d0d10532716d7f1f50c43ab36ed2474084d1b5e06",
    "08011240ae5eb1cb22dd2262737eee6105ea06b59aac0e6699b86d22de5886d315d1111d78fdf3e0faafcf1b73badd6fc754ac7a6340b65ff65ff91380d6b8ee4bc495f9",
    "08011240b35bdee0b86260a16475b490783de569bbf7ba9dcaf523f9320e066a12eeafd7ff97e9c160fba06fe530b2192faab831ec45dc808326e03efc4d5a6ca8276dab",
};
const std::string kUnreachablePeerId = "12D3KooWRDKuLeRm49kVD6Q47gaVSH9XbgUwqyXCk2k3BydTMiXw";

// Accepts TCP connections in the kernel backlog and never answers, so a dial hangs in the handshake.
struct SilentListener {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    std::string addr;

    SilentListener() {
        sockaddr_in sa{};
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t len = sizeof(sa);
        LOGOS_ASSERT_TRUE(bind(fd, reinterpret_cast<sockaddr*>(&sa), len) == 0);
        LOGOS_ASSERT_TRUE(listen(fd, 16) == 0);
        LOGOS_ASSERT_TRUE(getsockname(fd, reinterpret_cast<sockaddr*>(&sa), &len) == 0);
        addr = "/ip4/127.0.0.1/tcp/" + std::to_string(ntohs(sa.sin_port));
    }

    ~SilentListener() { close(fd); }
};

std::unique_ptr<Libp2pModuleImpl> startSilentDiscoPeer(const std::string& privKeyHex) {
    auto node = std::make_unique<Libp2pModuleImpl>(
        Libp2pModuleOptions{ .mountKad = false, .privKey = decodeHex(privKeyHex) });
    LOGOS_ASSERT_TRUE(node->start().success);
    LOGOS_ASSERT_TRUE(node->mountProtocol("/logos/service-discovery/1.0.0").success);
    return node;
}

template <class Op>
StdLogosResult runPastDefaultAwait(Op&& op) {
    const auto started = std::chrono::steady_clock::now();
    auto res = op();
    LOGOS_ASSERT_TRUE(std::chrono::steady_clock::now() - started >=
                      std::chrono::milliseconds(kDefaultOpTimeoutMs));
    return res;
}

void lookupAgainstSilentPeers(int64_t timeoutMs) {
    std::vector<std::unique_ptr<Libp2pModuleImpl>> silent;
    Libp2pModuleOptions seekerOpts{ .mountServiceDiscovery = true,
                                    .serviceDiscoveryLookupBucketWaitMs = 5000 };
    for (const auto& key : kSilentPeerKeys) {
        silent.push_back(startSilentDiscoPeer(key));
        seekerOpts.bootstrapNodes.push_back(getPeerInfoPair(*silent.back()));
    }
    Libp2pModuleImpl seeker(seekerOpts);
    LOGOS_ASSERT_TRUE(seeker.start().success);
    LOGOS_ASSERT_TRUE(seeker.discoStart().success);

    auto res = runPastDefaultAwait(
        [&] { return seeker.discoLookup(kSilentService, "", timeoutMs); });
    LOGOS_ASSERT_TRUE(res.success);
    LOGOS_ASSERT_TRUE(res.value.empty());

    LOGOS_ASSERT_TRUE(seeker.stop().success);
    for (auto& node : silent) LOGOS_ASSERT_TRUE(node->stop().success);
}

void lookupOutlastsDefaultAwait() {
    lookupAgainstSilentPeers(kPastDefaultAwaitMs + 5000);
}

void lookupWithoutTimeoutEndsInNim() {
    lookupAgainstSilentPeers(0);
}

// The dial leaves the multistream ack unread, and mplex resets a channel that leaves a frame unread for 5 s.
std::future<StdLogosResult> keepClientReading(IdleStreamPair& p) {
    return std::async(std::launch::async, [&p] {
        return p.nodeA.streamReadExactly(p.clientStreamId, 1, kClientReadMs);
    });
}

void readLpOutlastsDefaultAwait() {
    IdleStreamPair p("/test/timeouts/read-lp/1.0.0");
    auto clientRead = keepClientReading(p);
    auto res = runPastDefaultAwait(
        [&] { return p.nodeB.streamReadLp(p.serverStreamId, 64, kPastDefaultAwaitMs); });
    LOGOS_ASSERT_TRUE(res.error.find("read timeout") != std::string::npos);
    LOGOS_ASSERT_FALSE(clientRead.get().success);
    p.finish();
}

void readExactlyOutlastsDefaultAwait() {
    IdleStreamPair p("/test/timeouts/read-exactly/1.0.0");
    auto clientRead = keepClientReading(p);
    auto res = runPastDefaultAwait(
        [&] { return p.nodeB.streamReadExactly(p.serverStreamId, 5, kPastDefaultAwaitMs); });
    LOGOS_ASSERT_TRUE(res.error.find("read timeout") != std::string::npos);
    LOGOS_ASSERT_FALSE(clientRead.get().success);
    p.finish();
}

void connectWithoutTimeoutEndsInNim() {
    SilentListener target;
    Libp2pModuleImpl node;
    LOGOS_ASSERT_TRUE(node.start().success);

    auto res = runPastDefaultAwait(
        [&] { return node.connectPeer(kUnreachablePeerId, {target.addr}, 0); });
    LOGOS_ASSERT_TRUE(res.error.find("dial timeout") != std::string::npos);

    LOGOS_ASSERT_TRUE(node.stop().success);
}

void dialWithoutTimeoutEndsInNim() {
    SilentListener target;
    Libp2pModuleImpl node;
    LOGOS_ASSERT_TRUE(node.start().success);

    auto res = runPastDefaultAwait([&] {
        return node.dialWithAddrs(kUnreachablePeerId, {target.addr}, "/test/timeouts/dial/1.0.0",
                                  false, 0);
    });
    LOGOS_ASSERT_TRUE(res.error.find("dial timeout") != std::string::npos);

    LOGOS_ASSERT_TRUE(node.stop().success);
}

void bootstrapWaitWithoutTimeoutEndsInNim() {
    SilentListener seed;
    Libp2pModuleImpl node(Libp2pModuleOptions{ .bootstrapNodes = {{kUnreachablePeerId, {seed.addr}}} });
    LOGOS_ASSERT_TRUE(node.start().success);

    auto res = runPastDefaultAwait([&] { return node.kadWaitBootstrap(0); });
    LOGOS_ASSERT_TRUE(res.error.find("bootstrap wait timeout") != std::string::npos);
}
}  // namespace

// Each case keeps Nim busy past the default await, so it fails with a bare "timeout" when the C++ side gives up first.
LOGOS_TEST(slow_calls_outlast_the_default_await) {
    std::vector<std::future<void>> runs;
    for (auto run : {lookupOutlastsDefaultAwait, lookupWithoutTimeoutEndsInNim,
                     readLpOutlastsDefaultAwait, readExactlyOutlastsDefaultAwait,
                     connectWithoutTimeoutEndsInNim, dialWithoutTimeoutEndsInNim,
                     bootstrapWaitWithoutTimeoutEndsInNim}) {
        runs.push_back(std::async(std::launch::async, run));
    }
    for (auto& run : runs) run.get();
}
