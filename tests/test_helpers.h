#pragma once

#include <chrono>
#include <cstdint>
#include <logos_test.h>
#include <plugin.h>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// The default arguments take the caller's file and line, so a timeout points at the test.
template <typename Condition>
void pollUntil(Condition done, int timeoutMs, int intervalMs = 50,
               const char* file = __builtin_FILE(), int line = __builtin_LINE()) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!done()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            std::ostringstream oss;
            oss << "pollUntil timed out  (" << file << ":" << line << ")";
            throw LogosTestFailure(oss.str());
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(intervalMs));
    }
}

// Returns 0 until the counter has its first sample.
inline int64_t metricCount(Libp2pModuleImpl& node, const std::string& metricName,
                           const std::string& labelName, const std::string& labelValue) {
    // payload keeps the result alive. A loop over collectMetrics()["metrics"] reads freed memory.
    const auto payload = node.collectMetrics();
    for (const auto& m : payload["metrics"]) {
        if (m.value("name", std::string{}) != metricName) {
            continue;
        }
        if (m["labels"].value(labelName, std::string{}) != labelValue) {
            continue;
        }
        return static_cast<int64_t>(m["value"].get<double>());
    }
    return 0;
}

inline std::pair<std::string, std::vector<std::string>> getPeerInfoPair(Libp2pModuleImpl& node) {
    auto res = node.peerInfo();
    auto info = res.value;
    std::string peerId = info["peerId"].get<std::string>();
    std::vector<std::string> addrs;
    for (const auto& a : info["addrs"]) {
        addrs.push_back(a.get<std::string>());
    }
    return {peerId, addrs};
}

inline std::vector<uint8_t> toBytes(const std::string& s) {
    return std::vector<uint8_t>(s.begin(), s.end());
}

inline std::string decodedValue(const StdLogosResult& res) {
    return decodeTaggedBytes(res.value);
}

// Opens a stream from nodeA to nodeB on `proto` whose ends never write.
struct IdleStreamPair {
    Libp2pModuleImpl nodeA;
    Libp2pModuleImpl nodeB;
    uint64_t clientStreamId = 0;
    uint64_t serverStreamId = 0;

    explicit IdleStreamPair(const std::string& proto) {
        LOGOS_ASSERT_TRUE(nodeB.start().success);
        LOGOS_ASSERT_TRUE(nodeB.mountProtocol(proto).success);
        LOGOS_ASSERT_TRUE(nodeA.start().success);

        auto [peerIdB, addrsB] = getPeerInfoPair(nodeB);
        LOGOS_ASSERT_TRUE(nodeA.connectPeer(peerIdB, addrsB, 500).success);
        auto dialResult = nodeA.dial(peerIdB, proto);
        LOGOS_ASSERT_TRUE(dialResult.success);
        clientStreamId = dialResult.value.get<uint64_t>();

        auto acc = nodeB.protocolAcceptStream(nlohmann::json{{"proto", proto}, {"timeoutMs", 5000}}.dump());
        LOGOS_ASSERT_TRUE(acc.success);
        serverStreamId = acc.value["streamId"].get<uint64_t>();
    }

    void finish() {
        LOGOS_ASSERT_TRUE(nodeB.streamRelease(serverStreamId).success);
        LOGOS_ASSERT_TRUE(nodeA.streamRelease(clientStreamId).success);
        LOGOS_ASSERT_TRUE(nodeA.stop().success);
        LOGOS_ASSERT_TRUE(nodeB.stop().success);
    }
};
