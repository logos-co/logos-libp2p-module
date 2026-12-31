#include <logos_test.h>
#include <plugin.h>
#include "test_helpers.h"

#include <atomic>
#include <future>
#include <thread>

LOGOS_TEST(sync_connect_disconnect_peer) {
    Libp2pModuleImpl plugin;
    LOGOS_ASSERT_TRUE(plugin.start().success);

    std::string fakePeer = "12D3KooWInvalidPeerForTest";
    std::vector<std::string> fakeAddrs = { "/ip4/127.0.0.1/tcp/9999" };

    LOGOS_ASSERT_FALSE(plugin.connectPeer(fakePeer, fakeAddrs, -1).success);
    LOGOS_ASSERT_FALSE(plugin.disconnectPeer(fakePeer).success);

    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_peer_info) {
    Libp2pModuleImpl plugin;
    LOGOS_ASSERT_TRUE(plugin.start().success);

    auto res = plugin.peerInfo();
    LOGOS_ASSERT_TRUE(res.success);

    LOGOS_ASSERT_FALSE(res.value["peerId"].get<std::string>().empty());

    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_connected_peers) {
    Libp2pModuleImpl plugin;
    LOGOS_ASSERT_TRUE(plugin.start().success);

    auto res = plugin.connectedPeers(0);
    LOGOS_ASSERT_TRUE(res.success);

    auto peers = res.value;
    LOGOS_ASSERT_TRUE(peers.is_array());
    LOGOS_ASSERT_EQ(peers.size(), size_t(0));

    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_dial) {
    Libp2pModuleImpl plugin;
    LOGOS_ASSERT_TRUE(plugin.start().success);

    std::string fakePeer = "12D3KooWInvalidPeerForTest";
    std::string proto = "/test/1.0.0";

    LOGOS_ASSERT_FALSE(plugin.dial(fakePeer, proto).success);

    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_dial_with_addrs) {
    Libp2pModuleImpl plugin;
    LOGOS_ASSERT_TRUE(plugin.start().success);

    std::string proto = "/test/1.0.0";
    std::string ownPeer = plugin.peerInfo().value["peerId"].get<std::string>();
    auto forced = plugin.dialWithAddrs(ownPeer, {}, proto, true, 500);
    LOGOS_ASSERT_FALSE(forced.success);
    LOGOS_ASSERT_TRUE(forced.error.find("forceDial requires multiaddrs") != std::string::npos);

    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_public_key) {
    Libp2pModuleImpl plugin;
    LOGOS_ASSERT_TRUE(plugin.start().success);
    LOGOS_ASSERT_TRUE(plugin.publicKey().success);
    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_new_private_key_then_create_node) {
    Libp2pModuleImpl keygen;
    auto key = keygen.newPrivateKey("ed25519");
    LOGOS_ASSERT_TRUE(key.success);
    LOGOS_ASSERT_FALSE(keygen.ok());

    std::string config = R"({"addrs": ["/ip4/127.0.0.1/tcp/0"], "privKey": ")" +
                         key.value.get<std::string>() + R"("})";
    Libp2pModuleImpl twin;
    LOGOS_ASSERT_TRUE(keygen.createNode(config).success);
    LOGOS_ASSERT_TRUE(twin.createNode(config).success);

    auto id = keygen.getNodeInfo("PeerId");
    auto twinId = twin.getNodeInfo("PeerId");
    LOGOS_ASSERT_TRUE(id.success && twinId.success);
    LOGOS_ASSERT_TRUE(id.value == twinId.value);
}

LOGOS_TEST(sync_new_private_key_unknown_scheme) {
    Libp2pModuleImpl plugin;
    // An unknown name is rejected by name, not silently mapped onto a scheme.
    auto res = plugin.newPrivateKey("ed25519 ");
    LOGOS_ASSERT_FALSE(res.success);
    LOGOS_ASSERT_FALSE(res.error.empty());
}

LOGOS_TEST(sync_stream_close) {
    Libp2pModuleImpl plugin;
    LOGOS_ASSERT_TRUE(plugin.start().success);

    uint64_t fakeStreamId = 1234;
    LOGOS_ASSERT_FALSE(plugin.streamClose(fakeStreamId).success);

    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_stream_close_with_eof) {
    Libp2pModuleImpl plugin;
    LOGOS_ASSERT_TRUE(plugin.start().success);

    uint64_t fakeStreamId = 1234;
    LOGOS_ASSERT_FALSE(plugin.streamCloseWithEOF(fakeStreamId).success);

    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_stream_release) {
    Libp2pModuleImpl plugin;
    LOGOS_ASSERT_TRUE(plugin.start().success);

    uint64_t fakeStreamId = 1234;
    LOGOS_ASSERT_FALSE(plugin.streamRelease(fakeStreamId).success);

    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_stream_read_exactly) {
    Libp2pModuleImpl plugin;
    LOGOS_ASSERT_TRUE(plugin.start().success);

    uint64_t fakeStreamId = 1234;
    size_t len = 16;
    LOGOS_ASSERT_FALSE(plugin.streamReadExactly(fakeStreamId, len, 0).success);

    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_stream_read_lp) {
    Libp2pModuleImpl plugin;
    LOGOS_ASSERT_TRUE(plugin.start().success);

    uint64_t fakeStreamId = 1234;
    size_t maxSize = 4096;
    LOGOS_ASSERT_FALSE(plugin.streamReadLp(fakeStreamId, maxSize, 0).success);

    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_stream_write) {
    Libp2pModuleImpl plugin;
    LOGOS_ASSERT_TRUE(plugin.start().success);

    uint64_t fakeStreamId = 1234;
    std::string data = "hello-stream";
    LOGOS_ASSERT_FALSE(plugin.streamWrite(fakeStreamId, data).success);

    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_stream_write_lp) {
    Libp2pModuleImpl plugin;
    LOGOS_ASSERT_TRUE(plugin.start().success);

    uint64_t fakeStreamId = 1234;
    std::string data = "hello-stream-lp";
    LOGOS_ASSERT_FALSE(plugin.streamWriteLp(fakeStreamId, data).success);

    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_gossipsub_subscribe_publish) {
    Libp2pModuleImpl plugin;
    LOGOS_ASSERT_TRUE(plugin.start().success);

    std::string topic = "sync-topic";
    std::string msg = "sync-gossipsub-msg";

    LOGOS_ASSERT_TRUE(plugin.gossipsubSubscribe(topic).success);
    LOGOS_ASSERT_TRUE(plugin.gossipsubPublish(topic, toBytes(msg)).success);

    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_gossipsub_unsubscribe) {
    Libp2pModuleImpl plugin;
    LOGOS_ASSERT_TRUE(plugin.start().success);

    std::string topic = "sync-topic";

    LOGOS_ASSERT_TRUE(plugin.gossipsubSubscribe(topic).success);
    LOGOS_ASSERT_TRUE(plugin.gossipsubUnsubscribe(topic).success);

    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_kad_get_put_value) {
    Libp2pModuleImpl plugin;
    LOGOS_ASSERT_TRUE(plugin.start().success);

    std::string key = "sync-test-key";
    std::string value = "sync-hello-world";

    LOGOS_ASSERT_TRUE(plugin.kadPutValue(key, value).success);

    auto res = plugin.kadGetValue(key, 1);
    LOGOS_ASSERT_TRUE(res.success);
    LOGOS_ASSERT_TRUE(base64Decode(res.value.get<std::string>()) == value);

    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_key_to_cid_and_providers) {
    Libp2pModuleImpl plugin;
    LOGOS_ASSERT_TRUE(plugin.start().success);

    std::string key = "sync-provider-test-key";
    std::string value = "sync-provider-test-value";

    auto res = plugin.toCid(key);
    LOGOS_ASSERT_TRUE(res.success);

    std::string cid = res.value.get<std::string>();
    LOGOS_ASSERT_FALSE(cid.empty());

    LOGOS_ASSERT_TRUE(plugin.kadPutValue(key, value).success);
    LOGOS_ASSERT_TRUE(plugin.kadAddProvider(cid).success);

    auto provRes = plugin.kadGetProviders(cid);
    LOGOS_ASSERT_TRUE(provRes.success);

    auto providers = provRes.value;
    LOGOS_ASSERT_TRUE(providers.is_array());
    LOGOS_ASSERT_EQ(providers.size(), size_t(0));

    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_kad_wait_bootstrap) {
    Libp2pModuleImpl plugin;
    LOGOS_ASSERT_FALSE(plugin.kadWaitBootstrap(1000).success);

    LOGOS_ASSERT_TRUE(plugin.start().success);
    LOGOS_ASSERT_TRUE(plugin.kadWaitBootstrap(5000).success);

    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_kad_find_node) {
    Libp2pModuleImpl plugin;
    LOGOS_ASSERT_TRUE(plugin.start().success);

    std::string fakePeer = "12D3KooWInvalidPeerForSyncTest";
    LOGOS_ASSERT_FALSE(plugin.kadFindNode(fakePeer).success);

    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_kad_provide_lifecycle) {
    Libp2pModuleImpl plugin;
    LOGOS_ASSERT_TRUE(plugin.start().success);

    std::string key = "sync-providing-key";

    auto res = plugin.toCid(key);
    LOGOS_ASSERT_TRUE(res.success);

    std::string cid = res.value.get<std::string>();
    LOGOS_ASSERT_FALSE(cid.empty());

    LOGOS_ASSERT_TRUE(plugin.kadStartProviding(cid).success);
    LOGOS_ASSERT_TRUE(plugin.kadStopProviding(cid).success);

    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_kad_random_records) {
    Libp2pModuleImpl plugin(Libp2pModuleOptions{ .mountServiceDiscovery = true });
    LOGOS_ASSERT_TRUE(plugin.start().success);

    auto res = plugin.kadGetRandomRecords();
    LOGOS_ASSERT_TRUE(res.success);
    LOGOS_ASSERT_TRUE(res.value.is_array());

    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

LOGOS_TEST(sync_stop_without_a_context_is_rejected) {
    Libp2pModuleImpl plugin;

    auto res = plugin.stop();
    LOGOS_ASSERT_FALSE(res.success);
    LOGOS_ASSERT_TRUE(res.error == "No libp2p context");
}

// A reader on another thread while start() installs the context: every call sees either no context or a fully installed one, and TSAN sees no race on the pointer.
LOGOS_TEST(sync_reader_races_context_create) {
    Libp2pModuleImpl plugin;

    std::atomic<bool> reading{false};
    std::atomic<bool> done{false};
    std::atomic<bool> unexpectedError{false};

    std::thread reader([&] {
        reading.store(true, std::memory_order_release);
        while (!done.load(std::memory_order_relaxed)) {
            auto res = plugin.peerInfo();
            if (!res.success && res.error != "No libp2p context" &&
                res.error.rfind("Failed to get peer info", 0) != 0) {
                unexpectedError.store(true, std::memory_order_relaxed);
            }
        }
    });

    // The reader must be inside its loop before the create publishes the pointer, or there is no race to observe.
    while (!reading.load(std::memory_order_acquire)) {
        std::this_thread::yield();
    }

    LOGOS_ASSERT_TRUE(plugin.start().success);
    done.store(true, std::memory_order_relaxed);
    reader.join();

    LOGOS_ASSERT_FALSE(unexpectedError.load());
    // The hammering left a usable context behind, not one the race half-installed.
    LOGOS_ASSERT_TRUE(plugin.peerInfo().success);
    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

// A failed create writes the init error while status() reads it from another thread.
LOGOS_TEST(sync_status_races_failed_create) {
    Libp2pModuleImpl plugin;
    std::atomic<bool> done{false};

    std::thread reader([&] {
        while (!done.load(std::memory_order_relaxed)) plugin.status();
    });

    for (int i = 0; i < 5; ++i) {
        auto res = plugin.createNode(R"({"natPortMappingAuto": true, "natPortMappingUpnp": true})");
        LOGOS_ASSERT_FALSE(res.success);
    }
    done.store(true, std::memory_order_relaxed);
    reader.join();

    auto res = plugin.status();
    LOGOS_ASSERT_FALSE(res.success);
    LOGOS_ASSERT_TRUE(res.error.find("mutually exclusive") != std::string::npos);
}

LOGOS_TEST(sync_overlapping_starts) {
    Libp2pModuleImpl plugin;
    std::atomic<int> started{0};

    std::vector<std::thread> callers(6);
    for (auto& t : callers) {
        t = std::thread([&] {
            if (plugin.start().success) started.fetch_add(1, std::memory_order_relaxed);
        });
    }
    for (auto& t : callers) t.join();

    LOGOS_ASSERT_EQ(started.load(), static_cast<int>(callers.size()));
    LOGOS_ASSERT_TRUE(plugin.peerInfo().success);
    LOGOS_ASSERT_TRUE(plugin.stop().success);
}

// stop() holds its lock until the handler returns, so a blocking lock in the handler never returns.
LOGOS_TEST(sync_handler_start_stop_during_stop_are_rejected) {
    std::promise<void> entered;
    StdLogosResult startRes, stopRes;
    Libp2pModuleImpl plugin;
    plugin.emitEvent = [&](const std::string& name, const std::string&) {
        if (name != "gossipsubMessage") return;
        entered.set_value();
        pollUntil([&] { startRes = plugin.start(); return !startRes.success; }, 5000, 5);
        stopRes = plugin.stop();
    };
    LOGOS_ASSERT_TRUE(plugin.start().success);
    LOGOS_ASSERT_TRUE(plugin.gossipsubSubscribe("run-lock-topic").success);
    LOGOS_ASSERT_TRUE(plugin.gossipsubPublish("run-lock-topic", toBytes("x")).success);
    entered.get_future().wait();

    LOGOS_ASSERT_TRUE(plugin.stop().success);

    LOGOS_ASSERT_TRUE(startRes.error == "Failed to start libp2p: a create, rebuild, start or stop is in progress");
    LOGOS_ASSERT_TRUE(stopRes.error == "Failed to stop libp2p: a create, rebuild, start or stop is in progress");
}
