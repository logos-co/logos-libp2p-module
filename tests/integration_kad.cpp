#include <logos_test.h>
#include <plugin.h>
#include <chrono>
#include "test_helpers.h"

LOGOS_TEST(kad_put_get) {
    Libp2pModuleImpl nodeA;
    LOGOS_ASSERT_TRUE(nodeA.start().success);
    auto [peerIdA, addrsA] = getPeerInfoPair(nodeA);

    Libp2pModuleImpl nodeB(Libp2pModuleOptions{
        .bootstrapNodes = { {peerIdA, addrsA} },
    });
    LOGOS_ASSERT_TRUE(nodeB.start().success);
    LOGOS_ASSERT_TRUE(nodeB.kadWaitBootstrap(5000).success);

    std::string key = "integration-key";
    std::string value = "hello";
    LOGOS_ASSERT_TRUE(nodeA.kadPutValue(key, value).success);

    int quorum = 1;
    auto result = nodeB.kadGetValue(key, quorum);
    LOGOS_ASSERT_TRUE(result.success);

    std::string record = base64Decode(result.value.get<std::string>());
    LOGOS_ASSERT_TRUE(record == value);

    LOGOS_ASSERT_TRUE(nodeA.stop().success);
    LOGOS_ASSERT_TRUE(nodeB.stop().success);
}

LOGOS_TEST(kad_find_node) {
    Libp2pModuleImpl nodeA;
    LOGOS_ASSERT_TRUE(nodeA.start().success);
    auto [peerIdA, addrsA] = getPeerInfoPair(nodeA);

    Libp2pModuleImpl nodeB(Libp2pModuleOptions{
        .bootstrapNodes = { {peerIdA, addrsA} }
    });
    LOGOS_ASSERT_TRUE(nodeB.start().success);
    LOGOS_ASSERT_TRUE(nodeB.kadWaitBootstrap(5000).success);
    auto [peerIdB, addrsB] = getPeerInfoPair(nodeB);

    Libp2pModuleImpl nodeC(Libp2pModuleOptions{
        .bootstrapNodes = { {peerIdA, addrsA} }
    });
    LOGOS_ASSERT_TRUE(nodeC.start().success);
    LOGOS_ASSERT_TRUE(nodeC.kadWaitBootstrap(5000).success);
    auto [peerIdC, addrsC] = getPeerInfoPair(nodeC);

    Libp2pModuleImpl nodeD(Libp2pModuleOptions{
        .bootstrapNodes = { {peerIdA, addrsA} }
    });
    LOGOS_ASSERT_TRUE(nodeD.start().success);
    LOGOS_ASSERT_TRUE(nodeD.kadWaitBootstrap(5000).success);

    auto result = nodeD.kadFindNode(peerIdB);
    LOGOS_ASSERT_TRUE(result.success);

    auto peers = result.value;
    LOGOS_ASSERT_EQ(peers.size(), size_t(3));

    bool foundA = false, foundB = false, foundC = false;
    for (const auto& p : peers) {
        std::string pid = p.get<std::string>();
        if (pid == peerIdA) foundA = true;
        if (pid == peerIdB) foundB = true;
        if (pid == peerIdC) foundC = true;
    }
    LOGOS_ASSERT_TRUE(foundA);
    LOGOS_ASSERT_TRUE(foundB);
    LOGOS_ASSERT_TRUE(foundC);

    LOGOS_ASSERT_TRUE(nodeA.stop().success);
    LOGOS_ASSERT_TRUE(nodeB.stop().success);
    LOGOS_ASSERT_TRUE(nodeC.stop().success);
    LOGOS_ASSERT_TRUE(nodeD.stop().success);
}

LOGOS_TEST(kad_start_stop_providing) {
    Libp2pModuleImpl nodeA;
    LOGOS_ASSERT_TRUE(nodeA.start().success);
    auto [peerIdA, addrsA] = getPeerInfoPair(nodeA);

    Libp2pModuleImpl nodeB(Libp2pModuleOptions{
        .bootstrapNodes = { {peerIdA, addrsA} }
    });
    LOGOS_ASSERT_TRUE(nodeB.start().success);
    LOGOS_ASSERT_TRUE(nodeB.kadWaitBootstrap(5000).success);

    std::string key = "provider-test-key";
    auto cidResult = nodeA.toCid(key);
    LOGOS_ASSERT_TRUE(cidResult.success);
    std::string cid = cidResult.value.get<std::string>();
    LOGOS_ASSERT_FALSE(cid.empty());

    LOGOS_ASSERT_TRUE(nodeA.kadStartProviding(cid).success);

    auto res = nodeB.kadGetProviders(cid);
    LOGOS_ASSERT_TRUE(res.success);
    auto providers = res.value;

    LOGOS_ASSERT_FALSE(providers.empty());
    LOGOS_ASSERT_TRUE(providers[0]["peerId"].get<std::string>() == peerIdA);

    LOGOS_ASSERT_TRUE(nodeA.kadStopProviding(cid).success);

    res = nodeB.kadGetProviders(cid);
    LOGOS_ASSERT_TRUE(res.success);
    providers = res.value;
    LOGOS_ASSERT_TRUE(providers.empty());

    LOGOS_ASSERT_TRUE(nodeA.stop().success);
    LOGOS_ASSERT_TRUE(nodeB.stop().success);
}

LOGOS_TEST(kad_random_records) {
    Libp2pModuleImpl nodeA(Libp2pModuleOptions{ .mountServiceDiscovery = true });
    LOGOS_ASSERT_TRUE(nodeA.start().success);
    auto [peerIdA, addrsA] = getPeerInfoPair(nodeA);

    Libp2pModuleOptions optsB;
    optsB.mountServiceDiscovery = true;
    optsB.bootstrapNodes = { {peerIdA, addrsA} };
    Libp2pModuleImpl nodeB(optsB);
    LOGOS_ASSERT_TRUE(nodeB.start().success);
    LOGOS_ASSERT_TRUE(nodeB.kadWaitBootstrap(5000).success);
    auto [peerIdB, addrsB] = getPeerInfoPair(nodeB);

    // Own XPR publishing is disabled, so nodeB publishes only caller-supplied XPRs.
    auto xpr = nodeB.createXpr(addrsB, {{"random-service", {}}}, 0);
    LOGOS_ASSERT_TRUE(xpr.success);
    LOGOS_ASSERT_TRUE(
        nodeB.discoStartAdvertising("random-service", "", xpr.value.get<std::string>()).success);

    // nodeB stores the advertised record on nodeA shortly after advertising, so poll for it.
    StdLogosResult res;
    pollUntil([&] {
        res = nodeA.kadGetRandomRecords();
        LOGOS_ASSERT_TRUE(res.success);
        return !res.value.empty();
    }, 5000);

    LOGOS_ASSERT_TRUE(res.value[0]["peerId"].get<std::string>() == peerIdB);

    LOGOS_ASSERT_TRUE(nodeA.stop().success);
    LOGOS_ASSERT_TRUE(nodeB.stop().success);
}

LOGOS_TEST(kad_calls_reject_nul_bytes) {
    Libp2pModuleImpl node;
    LOGOS_ASSERT_TRUE(node.start().success);

    std::string peerId = "nul-peer" + std::string(1, '\0') + "tail";
    std::string cid = "nul-cid" + std::string(1, '\0') + "tail";
    std::string nulError = "must not contain NUL bytes";

    LOGOS_ASSERT_TRUE(node.kadFindNode(peerId).error.find(nulError) != std::string::npos);
    LOGOS_ASSERT_TRUE(node.kadAddProvider(cid).error.find(nulError) != std::string::npos);
    LOGOS_ASSERT_TRUE(node.kadStartProviding(cid).error.find(nulError) != std::string::npos);
    LOGOS_ASSERT_TRUE(node.kadStopProviding(cid).error.find(nulError) != std::string::npos);
    LOGOS_ASSERT_TRUE(node.kadGetProviders(cid).error.find(nulError) != std::string::npos);

    LOGOS_ASSERT_TRUE(node.stop().success);
}
