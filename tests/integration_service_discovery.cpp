#include <logos_test.h>
#include <plugin.h>
#include <map>
#include <memory>
#include <thread>
#include <chrono>
#include "test_helpers.h"

static Libp2pModuleOptions discoOptions() {
    return Libp2pModuleOptions{ .mountServiceDiscovery = true };
}

static std::unique_ptr<Libp2pModuleImpl> startDiscoPeer(
    const std::string& bootstrapId, const std::vector<std::string>& bootstrapAddrs,
    Libp2pModuleOptions opts = discoOptions())
{
    opts.bootstrapNodes = { {bootstrapId, bootstrapAddrs} };
    auto node = std::make_unique<Libp2pModuleImpl>(opts);
    LOGOS_ASSERT_TRUE(node->start().success);
    LOGOS_ASSERT_TRUE(node->discoStart().success);
    LOGOS_ASSERT_TRUE(node->connectPeer(bootstrapId, bootstrapAddrs, 5000).success);
    return node;
}

// Returns 0 until the counter has its first sample.
static int64_t metricCount(Libp2pModuleImpl& node, const std::string& metricName,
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

LOGOS_TEST(disco_start_stop) {
    Libp2pModuleImpl node(discoOptions());
    LOGOS_ASSERT_TRUE(node.start().success);

    LOGOS_ASSERT_TRUE(node.discoStart().success);
    LOGOS_ASSERT_TRUE(node.discoStop().success);

    LOGOS_ASSERT_TRUE(node.stop().success);
}

LOGOS_TEST(disco_advertise_and_lookup) {
    Libp2pModuleImpl nodeC(discoOptions());
    LOGOS_ASSERT_TRUE(nodeC.start().success);
    LOGOS_ASSERT_TRUE(nodeC.discoStart().success);
    auto [peerIdC, addrsC] = getPeerInfoPair(nodeC);

    Libp2pModuleOptions seekerOpts = discoOptions();
    seekerOpts.serviceDiscoveryFLookup = 1;
    seekerOpts.serviceDiscoveryLookupBucketWaitMs = 100;
    auto nodeA = startDiscoPeer(peerIdC, addrsC);
    auto nodeB = startDiscoPeer(peerIdC, addrsC, seekerOpts);

    std::string serviceId = "test-service";
    LOGOS_ASSERT_TRUE(nodeA->discoStartAdvertising(serviceId, "", "").success);
    LOGOS_ASSERT_TRUE(nodeB->discoRegisterInterest(serviceId).success);

    std::this_thread::sleep_for(std::chrono::milliseconds(2000));

    auto res = nodeB->discoLookup(serviceId, "", 5000);
    LOGOS_ASSERT_TRUE(res.success);

    auto records = res.value;
    LOGOS_ASSERT_EQ(records.size(), size_t(1));

    auto [peerIdA, addrsA] = getPeerInfoPair(*nodeA);
    LOGOS_ASSERT_TRUE(records[0].is_string());
    auto decoded = nodeB->decodeXpr(records[0].get<std::string>());
    LOGOS_ASSERT_TRUE(decoded.success);
    LOGOS_ASSERT_TRUE(decoded.value["peerId"].get<std::string>() == peerIdA);

    LOGOS_ASSERT_TRUE(nodeA->discoStop().success);
    LOGOS_ASSERT_TRUE(nodeB->discoStop().success);
    LOGOS_ASSERT_TRUE(nodeC.discoStop().success);

    LOGOS_ASSERT_TRUE(nodeA->stop().success);
    LOGOS_ASSERT_TRUE(nodeB->stop().success);
    LOGOS_ASSERT_TRUE(nodeC.stop().success);
}

LOGOS_TEST(disco_advertise_with_data) {
    Libp2pModuleImpl nodeC(discoOptions());
    LOGOS_ASSERT_TRUE(nodeC.start().success);
    LOGOS_ASSERT_TRUE(nodeC.discoStart().success);
    auto [peerIdC, addrsC] = getPeerInfoPair(nodeC);

    auto nodeA = startDiscoPeer(peerIdC, addrsC);
    auto nodeB = startDiscoPeer(peerIdC, addrsC);

    std::string serviceId = "data-service";
    std::string serviceData = "version=2;proto=test";

    LOGOS_ASSERT_TRUE(nodeA->discoStartAdvertising(serviceId, serviceData, "").success);
    LOGOS_ASSERT_TRUE(nodeB->discoRegisterInterest(serviceId).success);

    std::this_thread::sleep_for(std::chrono::milliseconds(2000));

    auto res = nodeB->discoLookup(serviceId, serviceData);
    LOGOS_ASSERT_TRUE(res.success);

    auto records = res.value;
    LOGOS_ASSERT_FALSE(records.empty());

    LOGOS_ASSERT_TRUE(nodeA->discoStop().success);
    LOGOS_ASSERT_TRUE(nodeB->discoStop().success);
    LOGOS_ASSERT_TRUE(nodeC.discoStop().success);

    LOGOS_ASSERT_TRUE(nodeA->stop().success);
    LOGOS_ASSERT_TRUE(nodeB->stop().success);
    LOGOS_ASSERT_TRUE(nodeC.stop().success);
}

LOGOS_TEST(disco_lookup_deadline_returns_success) {
    Libp2pModuleImpl nodeC(discoOptions());
    LOGOS_ASSERT_TRUE(nodeC.start().success);
    LOGOS_ASSERT_TRUE(nodeC.discoStart().success);
    auto [peerIdC, addrsC] = getPeerInfoPair(nodeC);

    auto nodeB = startDiscoPeer(peerIdC, addrsC);

    auto res = nodeB->discoLookup("no-such-service", "", 1);
    LOGOS_ASSERT_TRUE(res.success);
    LOGOS_ASSERT_TRUE(res.value.is_array());

    LOGOS_ASSERT_TRUE(nodeB->stop().success);
    LOGOS_ASSERT_TRUE(nodeC.stop().success);
}

LOGOS_TEST(disco_advertise_foreign_xpr) {
    Libp2pModuleImpl nodeC(discoOptions());
    LOGOS_ASSERT_TRUE(nodeC.start().success);
    LOGOS_ASSERT_TRUE(nodeC.discoStart().success);
    auto [peerIdC, addrsC] = getPeerInfoPair(nodeC);

    auto nodeA = startDiscoPeer(peerIdC, addrsC);
    auto nodeB = startDiscoPeer(peerIdC, addrsC);

    // The consuming module's own switch: it mounts no service discovery, so only
    // the record it hands over can carry it into the DHT.
    Libp2pModuleImpl nodeS(Libp2pModuleOptions{ .mountServiceDiscovery = false });
    LOGOS_ASSERT_TRUE(nodeS.start().success);
    auto [peerIdS, addrsS] = getPeerInfoPair(nodeS);

    std::string serviceId = "foreign-service";
    std::string serviceData = "version=3";
    std::map<std::string, std::vector<uint8_t>> services = {
        {serviceId, std::vector<uint8_t>(serviceData.begin(), serviceData.end())},
    };

    auto xpr = nodeS.createXpr(addrsS, services, 0);
    LOGOS_ASSERT_TRUE(xpr.success);
    std::string advertisement = xpr.value.get<std::string>();

    LOGOS_ASSERT_TRUE(
        nodeA->discoStartAdvertising(serviceId, serviceData, advertisement).success);
    LOGOS_ASSERT_TRUE(nodeB->discoRegisterInterest(serviceId).success);

    std::this_thread::sleep_for(std::chrono::milliseconds(2000));

    auto res = nodeB->discoLookup(serviceId, serviceData);
    LOGOS_ASSERT_TRUE(res.success);

    auto records = res.value;
    LOGOS_ASSERT_FALSE(records.empty());

    // The advertiser published someone else's record, so the discoverer reaches
    // the service switch and not the advertiser.
    LOGOS_ASSERT_TRUE(records[0].is_string());
    auto decoded = nodeB->decodeXpr(records[0].get<std::string>());
    LOGOS_ASSERT_TRUE(decoded.success);
    LOGOS_ASSERT_EQ(decoded.value["peerId"].get<std::string>(), peerIdS);
    LOGOS_ASSERT_FALSE(decoded.value["addrs"].empty());
    LOGOS_ASSERT_EQ(decoded.value["addrs"][0].get<std::string>(), addrsS[0]);

    LOGOS_ASSERT_TRUE(nodeA->discoStop().success);
    LOGOS_ASSERT_TRUE(nodeB->discoStop().success);
    LOGOS_ASSERT_TRUE(nodeC.discoStop().success);

    LOGOS_ASSERT_TRUE(nodeA->stop().success);
    LOGOS_ASSERT_TRUE(nodeB->stop().success);
    LOGOS_ASSERT_TRUE(nodeC.stop().success);
    LOGOS_ASSERT_TRUE(nodeS.stop().success);
}

LOGOS_TEST(spec160_lookup_returns_encoded_advertisements) {
    Libp2pModuleImpl nodeC(discoOptions());
    LOGOS_ASSERT_TRUE(nodeC.start().success);
    LOGOS_ASSERT_TRUE(nodeC.discoStart().success);
    auto [peerIdC, addrsC] = getPeerInfoPair(nodeC);

    auto nodeA = startDiscoPeer(peerIdC, addrsC);
    auto nodeB = startDiscoPeer(peerIdC, addrsC);

    Libp2pModuleImpl nodeS(Libp2pModuleOptions{ .mountServiceDiscovery = false });
    LOGOS_ASSERT_TRUE(nodeS.start().success);
    auto [peerIdS, addrsS] = getPeerInfoPair(nodeS);

    std::string serviceId = "spec160-service";
    std::map<std::string, std::vector<uint8_t>> services = {{serviceId, {0x01, 0x00, 0xff}}};
    auto xpr = nodeS.createXpr(addrsS, services, 0);
    LOGOS_ASSERT_TRUE(xpr.success);
    std::string advertisement = xpr.value.get<std::string>();

    LOGOS_ASSERT_TRUE(nodeA->discoStartAdvertising(serviceId, "", advertisement).success);
    LOGOS_ASSERT_TRUE(nodeB->discoRegisterInterest(serviceId).success);
    std::this_thread::sleep_for(std::chrono::milliseconds(2000));

    auto res = nodeB->discoLookup(serviceId, "");
    LOGOS_ASSERT_TRUE(res.success);
    LOGOS_ASSERT_TRUE(res.value.is_array());
    LOGOS_ASSERT_FALSE(res.value.empty());

    bool everyElementIsAnEncodedAdvertisement = true;
    bool advertisedBytesReturnedUnchanged = false;
    for (const auto& ad : res.value) {
        if (!ad.is_string() || !nodeB->decodeXpr(ad.get<std::string>()).success) {
            everyElementIsAnEncodedAdvertisement = false;
            continue;
        }
        if (ad.get<std::string>() == advertisement) advertisedBytesReturnedUnchanged = true;
    }
    LOGOS_ASSERT_TRUE(everyElementIsAnEncodedAdvertisement);
    LOGOS_ASSERT_TRUE(advertisedBytesReturnedUnchanged);

    std::string looked = res.value[0].get<std::string>();
    auto decoded = nodeB->decodeXpr(looked);
    LOGOS_ASSERT_TRUE(decoded.success);
    LOGOS_ASSERT_EQ(decoded.value["peerId"].get<std::string>(), peerIdS);
    LOGOS_ASSERT_TRUE(nodeB->discoStartAdvertising(serviceId, "", looked).success);

    LOGOS_ASSERT_TRUE(nodeA->discoStop().success);
    LOGOS_ASSERT_TRUE(nodeB->discoStop().success);
    LOGOS_ASSERT_TRUE(nodeC.discoStop().success);

    LOGOS_ASSERT_TRUE(nodeA->stop().success);
    LOGOS_ASSERT_TRUE(nodeB->stop().success);
    LOGOS_ASSERT_TRUE(nodeC.stop().success);
    LOGOS_ASSERT_TRUE(nodeS.stop().success);
}

LOGOS_TEST(disco_advertise_rejects_bad_xpr) {
    Libp2pModuleImpl node(discoOptions());
    LOGOS_ASSERT_TRUE(node.start().success);

    std::string serviceId = "checked-service";

    LOGOS_ASSERT_FALSE(node.discoStartAdvertising(serviceId, "", "not base64!").success);

    auto [peerId, addrs] = getPeerInfoPair(node);
    auto other = node.createXpr(addrs, {{"other-service", {}}}, 0);
    LOGOS_ASSERT_TRUE(other.success);
    LOGOS_ASSERT_FALSE(
        node.discoStartAdvertising(serviceId, "", other.value.get<std::string>()).success);

    auto signedXpr = node.createXpr(addrs, {{serviceId, {}}}, 0);
    LOGOS_ASSERT_TRUE(signedXpr.success);
    std::string rawBytes = base64Decode(signedXpr.value.get<std::string>());
    rawBytes[rawBytes.size() / 2] ^= 0xff;
    std::string tampered = base64Encode(
        std::vector<uint8_t>(rawBytes.begin(), rawBytes.end()));
    LOGOS_ASSERT_FALSE(node.discoStartAdvertising(serviceId, "", tampered).success);

    LOGOS_ASSERT_TRUE(node.stop().success);
}

LOGOS_TEST(disco_start_stop_advertising) {
    Libp2pModuleImpl nodeA(discoOptions());
    Libp2pModuleImpl nodeB(discoOptions());

    LOGOS_ASSERT_TRUE(nodeA.start().success);
    LOGOS_ASSERT_TRUE(nodeB.start().success);

    LOGOS_ASSERT_TRUE(nodeA.discoStart().success);
    LOGOS_ASSERT_TRUE(nodeB.discoStart().success);

    auto [peerIdA, addrsA] = getPeerInfoPair(nodeA);
    LOGOS_ASSERT_TRUE(nodeB.connectPeer(peerIdA, addrsA, 500).success);

    std::string serviceId = "ephemeral-service";

    LOGOS_ASSERT_TRUE(nodeA.discoStartAdvertising(serviceId, "", "").success);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    LOGOS_ASSERT_TRUE(nodeA.discoStopAdvertising(serviceId).success);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    auto res = nodeB.discoLookup(serviceId, "");
    LOGOS_ASSERT_TRUE(res.success);

    auto records = res.value;
    LOGOS_ASSERT_TRUE(records.empty());

    LOGOS_ASSERT_TRUE(nodeA.discoStop().success);
    LOGOS_ASSERT_TRUE(nodeB.discoStop().success);

    LOGOS_ASSERT_TRUE(nodeA.stop().success);
    LOGOS_ASSERT_TRUE(nodeB.stop().success);
}

LOGOS_TEST(disco_advertised_ad_drops_out_of_lookups_after_e) {
    // registrarNode keeps an ad for E = 2 s.
    Libp2pModuleOptions registrarOpts = discoOptions();
    registrarOpts.serviceDiscoveryAdvertExpiryMs = 2000;
    Libp2pModuleImpl registrarNode(registrarOpts);
    LOGOS_ASSERT_TRUE(registrarNode.start().success);
    LOGOS_ASSERT_TRUE(registrarNode.discoStart().success);
    auto [registrarPeerId, registrarAddrs] = getPeerInfoPair(registrarNode);

    // advertiserNode uses the same E, because it also registers the ad with itself.
    auto advertiserNode = startDiscoPeer(registrarPeerId, registrarAddrs, registrarOpts);
    auto [advertiserPeerId, advertiserAddrs] = getPeerInfoPair(*advertiserNode);

    // discovererNode is a client whose lookup stops at the first ad, with a short bucket wait.
    Libp2pModuleOptions discovererOpts = discoOptions();
    discovererOpts.serviceDiscoveryMode = SERVICE_DISCOVERY_MODE_CLIENT;
    discovererOpts.serviceDiscoveryFLookup = 1;
    discovererOpts.serviceDiscoveryLookupBucketWaitMs = 100;
    auto discovererNode = startDiscoPeer(registrarPeerId, registrarAddrs, discovererOpts);

    std::string serviceId = "expiry-service";

    const auto advertiseTime = std::chrono::steady_clock::now();
    LOGOS_ASSERT_TRUE(advertiserNode->discoStartAdvertising(serviceId, "", "").success);

    // discovererNode finds the ad within E.
    StdLogosResult res;
    pollUntil(advertiseTime + std::chrono::seconds(2), [&] {
        res = discovererNode->discoLookup(serviceId, "", 5000);
        LOGOS_ASSERT_TRUE(res.success);
        return !res.value.empty();
    });

    LOGOS_ASSERT_FALSE(res.value.empty());
    auto decoded = discovererNode->decodeXpr(res.value[0].get<std::string>());
    LOGOS_ASSERT_TRUE(decoded.success);
    LOGOS_ASSERT_EQ(decoded.value["peerId"].get<std::string>(), advertiserPeerId);

    // advertiserNode stops advertising; registrars still hold the ad until E.
    LOGOS_ASSERT_TRUE(advertiserNode->discoStopAdvertising(serviceId).success);

    // discovererNode looks up until the ad drops out.
    pollUntil(advertiseTime + std::chrono::seconds(4), [&] {
        res = discovererNode->discoLookup(serviceId, "", 5000);
        LOGOS_ASSERT_TRUE(res.success);
        return res.value.empty();
    });

    LOGOS_ASSERT_TRUE(res.value.empty());
    // A registrar keeps the ad for E after its admission.
    LOGOS_ASSERT_TRUE(std::chrono::steady_clock::now() >= advertiseTime + std::chrono::seconds(2));

    LOGOS_ASSERT_TRUE(discovererNode->stop().success);
    LOGOS_ASSERT_TRUE(advertiserNode->stop().success);
    LOGOS_ASSERT_TRUE(registrarNode.stop().success);
}

LOGOS_TEST(disco_advertiser_registers_with_k_register_registrars_per_bucket) {
    // These keys put three registrars in each of the 2 buckets, one more than K_register.
    std::vector<std::string> registrarKeys = {
        "080212205195a1e608f9f47d62d00ad59eebe0a63eace6508e39fb05906d4788d9b9c8ba",
        "0802122080b97801e4b8076e7bad4e122ac8dc8a57cfd09929a03634c467bb6bb85a791a",
        "08021220ca247d03b11a986aaa459ca78130d8f8e554ca851fefe613cd9c0369ad7991ef",
        "080212209505e014cc061a533177eb263ab03d015fe67f7782430fb0ebcca75d5cb7610e",
        "08021220f3775fb83bd8b57229fdedccdd68c5d0e908e254fc0de90bc5530de2979af6b4",
        "080212205d6fcdc1c155673d543180ba93b592c21ddddeafc1c5f67a917a95c70ebb297e",
    };

    // advertiserNode bootstraps from all six registrarNodes, with K_register = 2 over 2 buckets.
    std::vector<std::unique_ptr<Libp2pModuleImpl>> registrarNodes;
    Libp2pModuleOptions advertiserOpts = discoOptions();
    advertiserOpts.serviceDiscoveryKRegister = 2;
    advertiserOpts.serviceDiscoveryBucketsCount = 2;
    for (const auto& key : registrarKeys) {
        Libp2pModuleOptions registrarOpts = discoOptions();
        registrarOpts.privKey = decodeHex(key);
        registrarNodes.push_back(std::make_unique<Libp2pModuleImpl>(registrarOpts));
        LOGOS_ASSERT_TRUE(registrarNodes.back()->start().success);
        LOGOS_ASSERT_TRUE(registrarNodes.back()->discoStart().success);
        advertiserOpts.bootstrapNodes.push_back(getPeerInfoPair(*registrarNodes.back()));
    }

    Libp2pModuleImpl advertiserNode(advertiserOpts);
    LOGOS_ASSERT_TRUE(advertiserNode.start().success);
    LOGOS_ASSERT_TRUE(advertiserNode.discoStart().success);
    auto [registrarPeerId, registrarAddrs] = advertiserOpts.bootstrapNodes.front();
    LOGOS_ASSERT_TRUE(advertiserNode.connectPeer(registrarPeerId, registrarAddrs, 5000).success);

    std::string serviceId = "spread-service";
    // Every node in this process counts into the one registrar-side counter.
    int64_t baselineCount =
        metricCount(advertiserNode, "cd_register_requests_total", "status", "Confirmed");

    LOGOS_ASSERT_TRUE(advertiserNode.discoStartAdvertising(serviceId, "", "").success);

    // Two registrars from each of the 2 buckets, plus the advertiser's own registration.
    int64_t confirmedCount = 0;
    pollUntil(std::chrono::steady_clock::now() + std::chrono::seconds(2), [&] {
        confirmedCount =
            metricCount(advertiserNode, "cd_register_requests_total", "status", "Confirmed");
        return confirmedCount >= baselineCount + 5;
    });
    LOGOS_ASSERT_EQ(confirmedCount, baselineCount + 5);

    // The third registrar in each bucket gets no REGISTER.
    std::this_thread::sleep_for(std::chrono::milliseconds(2000));
    LOGOS_ASSERT_EQ(
        metricCount(advertiserNode, "cd_register_requests_total", "status", "Confirmed"),
        baselineCount + 5);

    LOGOS_ASSERT_TRUE(advertiserNode.stop().success);
    for (auto& node : registrarNodes) LOGOS_ASSERT_TRUE(node->stop().success);
}

LOGOS_TEST(disco_start_advertising_succeeds_when_service_already_advertised) {
    Libp2pModuleImpl node(discoOptions());
    LOGOS_ASSERT_TRUE(node.start().success);
    LOGOS_ASSERT_TRUE(node.discoStart().success);

    std::string serviceId = "repeated-service";

    auto [peerId, addrs] = getPeerInfoPair(node);
    auto xpr = node.createXpr(addrs, {{serviceId, {}}}, 0);
    LOGOS_ASSERT_TRUE(xpr.success);
    std::string advertisement = xpr.value.get<std::string>();

    LOGOS_ASSERT_TRUE(node.discoStartAdvertising(serviceId, advertisement).success);
    LOGOS_ASSERT_TRUE(node.discoStartAdvertising(serviceId, advertisement).success);

    LOGOS_ASSERT_TRUE(node.stop().success);
}

LOGOS_TEST(disco_stop_advertising_succeeds_for_service_not_advertised) {
    Libp2pModuleImpl node(discoOptions());
    LOGOS_ASSERT_TRUE(node.start().success);
    LOGOS_ASSERT_TRUE(node.discoStart().success);

    std::string serviceId = "stopped-service";

    auto [peerId, addrs] = getPeerInfoPair(node);
    auto xpr = node.createXpr(addrs, {{serviceId, {}}}, 0);
    LOGOS_ASSERT_TRUE(xpr.success);
    LOGOS_ASSERT_TRUE(
        node.discoStartAdvertising(serviceId, xpr.value.get<std::string>()).success);

    LOGOS_ASSERT_TRUE(node.discoStopAdvertising(serviceId).success);
    LOGOS_ASSERT_TRUE(node.discoStopAdvertising(serviceId).success);
    LOGOS_ASSERT_TRUE(node.discoStopAdvertising("other-service").success);

    LOGOS_ASSERT_TRUE(node.stop().success);
}

LOGOS_TEST(disco_register_interest_succeeds_when_interest_already_registered) {
    // TODO: iftech/nim-libp2p#3644
    Libp2pModuleImpl node(discoOptions());
    LOGOS_ASSERT_TRUE(node.start().success);
    LOGOS_ASSERT_TRUE(node.discoStart().success);

    std::string serviceId = "interest-service";

    LOGOS_ASSERT_TRUE(node.discoRegisterInterest(serviceId).success);
    LOGOS_ASSERT_TRUE(node.discoRegisterInterest(serviceId).success);

    LOGOS_ASSERT_TRUE(node.stop().success);
}

LOGOS_TEST(disco_unregister_interest_succeeds_without_registered_interest) {
    Libp2pModuleImpl node(discoOptions());
    LOGOS_ASSERT_TRUE(node.start().success);
    LOGOS_ASSERT_TRUE(node.discoStart().success);

    std::string serviceId = "unregistered-service";

    LOGOS_ASSERT_TRUE(node.discoRegisterInterest(serviceId).success);

    LOGOS_ASSERT_TRUE(node.discoUnregisterInterest(serviceId).success);
    LOGOS_ASSERT_TRUE(node.discoUnregisterInterest(serviceId).success);
    LOGOS_ASSERT_TRUE(node.discoUnregisterInterest("other-service").success);

    LOGOS_ASSERT_TRUE(node.stop().success);
}

LOGOS_TEST(disco_random_lookup) {
    Libp2pModuleImpl nodeA(discoOptions());
    Libp2pModuleImpl nodeB(discoOptions());

    LOGOS_ASSERT_TRUE(nodeA.start().success);
    LOGOS_ASSERT_TRUE(nodeB.start().success);

    LOGOS_ASSERT_TRUE(nodeA.discoStart().success);
    LOGOS_ASSERT_TRUE(nodeB.discoStart().success);

    auto [peerIdA, addrsA] = getPeerInfoPair(nodeA);
    LOGOS_ASSERT_TRUE(nodeB.connectPeer(peerIdA, addrsA, 500).success);

    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    auto res = nodeA.discoRandomLookup();
    LOGOS_ASSERT_TRUE(res.success);

    LOGOS_ASSERT_TRUE(nodeA.discoStop().success);
    LOGOS_ASSERT_TRUE(nodeB.discoStop().success);

    LOGOS_ASSERT_TRUE(nodeA.stop().success);
    LOGOS_ASSERT_TRUE(nodeB.stop().success);
}

LOGOS_TEST(create_xpr) {
    Libp2pModuleImpl node(discoOptions());
    LOGOS_ASSERT_TRUE(node.start().success);

    auto [peerId, addrs] = getPeerInfoPair(node);

    std::map<std::string, std::vector<uint8_t>> services = {
        {"chat", {0x01, 0x02, 0x03}},
        {"file-share", {}},
    };

    auto res = node.createXpr(addrs, services, 42);
    LOGOS_ASSERT_TRUE(res.success);
    LOGOS_ASSERT_FALSE(res.value.get<std::string>().empty());

    // Only seqNo changes, so a differing payload isolates the seqNo branch.
    auto resSeq = node.createXpr(addrs, services, 43);
    LOGOS_ASSERT_TRUE(resSeq.success);
    LOGOS_ASSERT_TRUE(res.value.get<std::string>() != resSeq.value.get<std::string>());

    // Empty addrs falls back to listen addresses; seqNo 0 uses current time.
    auto resDefaults = node.createXpr({}, {}, 0);
    LOGOS_ASSERT_TRUE(resDefaults.success);
    LOGOS_ASSERT_FALSE(resDefaults.value.get<std::string>().empty());

    LOGOS_ASSERT_TRUE(node.stop().success);
}

LOGOS_TEST(decode_xpr) {
    Libp2pModuleImpl node(discoOptions());
    LOGOS_ASSERT_TRUE(node.start().success);

    auto [peerId, addrs] = getPeerInfoPair(node);

    // None of 0x80/0xfe/0xff is valid UTF-8 and 0x00 terminates a C string:
    // together they catch a lossy UTF-8 round-trip and a truncating one alike.
    const std::vector<uint8_t> binData{0x01, 0x00, 0x02, 0x80, 0xfe, 0xff, 0x03};
    const std::string binDataStr(binData.begin(), binData.end());
    std::map<std::string, std::vector<uint8_t>> services = {
        {"chat", binData},
        {"file-share", {}},
    };

    auto created = node.createXpr(addrs, services, 42);
    LOGOS_ASSERT_TRUE(created.success);

    // createXpr's base64 output feeds straight into decodeXpr, no manual decode.
    std::string signedXpr = created.value.get<std::string>();
    auto decoded = node.decodeXpr(signedXpr);
    LOGOS_ASSERT_TRUE(decoded.success);
    LOGOS_ASSERT_EQ(decoded.value["peerId"].get<std::string>(), peerId);
    LOGOS_ASSERT_EQ(decoded.value["seqNo"].get<uint64_t>(), 42u);
    LOGOS_ASSERT_EQ(decoded.value["services"].size(), services.size());
    // std::map orders its keys, so "chat" precedes "file-share" on the wire.
    LOGOS_ASSERT_EQ(decoded.value["services"][0]["id"].get<std::string>(), "chat");
    // Every advertised byte survives — this is what `bstr` buys over the old
    // std::string parameter, which mangled anything that was not valid UTF-8.
    LOGOS_ASSERT_EQ(base64Decode(decoded.value["services"][0]["data"].get<std::string>()),
                    binDataStr);
    LOGOS_ASSERT_EQ(decoded.value["services"][1]["id"].get<std::string>(), "file-share");
    LOGOS_ASSERT_TRUE(decoded.value["services"][1]["data"].get<std::string>().empty());

    // A flipped byte must fail signature verification, not silently decode.
    std::string rawBytes = base64Decode(signedXpr);
    rawBytes[rawBytes.size() / 2] ^= 0xff;
    std::string tampered = base64Encode(
        std::vector<uint8_t>(rawBytes.begin(), rawBytes.end()));
    LOGOS_ASSERT_FALSE(node.decodeXpr(tampered).success);

    LOGOS_ASSERT_FALSE(node.decodeXpr("").success);

    LOGOS_ASSERT_TRUE(node.stop().success);
}
