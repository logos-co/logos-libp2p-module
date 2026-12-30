#include <logos_test.h>
#include <plugin.h>
#include <map>
#include <set>
#include <memory>
#include <thread>
#include <chrono>
#include "test_helpers.h"

static Libp2pModuleOptions discoOptions() {
    return Libp2pModuleOptions{ .mountServiceDiscovery = true };
}

static std::unique_ptr<Libp2pModuleImpl> startDiscoPeer(Libp2pModuleOptions opts = discoOptions()) {
    auto node = std::make_unique<Libp2pModuleImpl>(opts);
    LOGOS_ASSERT_TRUE(node->start().success);
    LOGOS_ASSERT_TRUE(node->discoStart().success);
    return node;
}

static std::unique_ptr<Libp2pModuleImpl> startDiscoPeer(
    const std::string& bootstrapId, const std::vector<std::string>& bootstrapAddrs,
    Libp2pModuleOptions opts = discoOptions())
{
    opts.bootstrapNodes.push_back({bootstrapId, bootstrapAddrs});
    auto node = startDiscoPeer(opts);
    LOGOS_ASSERT_TRUE(node->connectPeer(bootstrapId, bootstrapAddrs, 5000).success);
    return node;
}

// Every node in this process adds to these counters.
static int64_t confirmedCount(Libp2pModuleImpl& node) {
    return metricCount(node, "cd_register_requests_total", "status", "Confirmed");
}

static int64_t waitCount(Libp2pModuleImpl& node) {
    return metricCount(node, "cd_register_requests_total", "status", "Wait");
}

// The gauge counts the registration tasks for other registrars and carries no label.
static int64_t pendingActionsCount(Libp2pModuleImpl& node) {
    return metricCount(node, "cd_advertiser_pending_actions", "", "");
}

// The gauge counts the Kad DHT instances serving inbound queries and carries no label.
static int64_t serverModeCount(Libp2pModuleImpl& node) {
    return metricCount(node, "kad_server_mode", "", "");
}

// Each table that drops a peer for resetting a REGISTER or GET_ADS stream adds one.
static int64_t resetEvictionCount(Libp2pModuleImpl& node) {
    return metricCount(node, "kad_routing_table_evictions_total", "reason", "reset");
}

static int64_t registerSentCount(Libp2pModuleImpl& node) {
    return metricCount(node, "cd_messages_sent_total", "type", "register");
}

static int64_t getAdsSentCount(Libp2pModuleImpl& node) {
    return metricCount(node, "cd_messages_sent_total", "type", "getAds");
}

// nim-libp2p Default_IpFree: an IP with fewer cached ads than this adds no IP wait.
constexpr int kIpFree = 5;

// A node caches one own ad only, so fillerNode sends kIpFree ads from 127.0.0.1 to registrarNode.
static std::unique_ptr<Libp2pModuleImpl> fillIpFree(
    Libp2pModuleImpl& registrarNode, const std::vector<std::string>& registrarIpv4Addrs)
{
    std::string registrarPeerId = getPeerInfoPair(registrarNode).first;
    auto fillerNode = startDiscoPeer(registrarPeerId, registrarIpv4Addrs);

    int64_t confirmedBaselineCount = confirmedCount(registrarNode);
    for (int i = 0; i < kIpFree; ++i) {
        std::string serviceId = "ip-free-service-" + std::to_string(i);
        LOGOS_ASSERT_TRUE(fillerNode->discoStartAdvertising(serviceId, "", "").success);
    }

    // fillerNode also registers its first ad with itself.
    pollUntil([&] {
        return confirmedCount(registrarNode) >= confirmedBaselineCount + kIpFree + 1;
    }, 5000);
    return fillerNode;
}

// Stop every advertiser first, so that only registrarNode's cache can answer the lookup.
static std::set<std::string> cachedAdvertisers(Libp2pModuleImpl& registrarNode, const std::string& serviceId) {
    auto res = registrarNode.discoLookup(serviceId);
    LOGOS_ASSERT_TRUE(res.success);

    std::set<std::string> peerIds;
    for (const auto& record : res.value) {
        auto decoded = registrarNode.decodeXpr(record.get<std::string>());
        LOGOS_ASSERT_TRUE(decoded.success);
        peerIds.insert(decoded.value["peerId"].get<std::string>());
    }
    return peerIds;
}

LOGOS_TEST(disco_registrations_run_between_start_and_stop) {
    auto registrarNode = startDiscoPeer();
    auto [registrarPeerId, registrarAddrs] = getPeerInfoPair(*registrarNode);

    auto advertiserNode = startDiscoPeer(registrarPeerId, registrarAddrs);

    // discovererNode runs as a client, so it admits no REGISTER and keeps no copy of the ad.
    Libp2pModuleOptions discovererOpts = discoOptions();
    discovererOpts.serviceDiscoveryMode = SERVICE_DISCOVERY_MODE_CLIENT;
    discovererOpts.serviceDiscoveryFLookup = 1;
    discovererOpts.serviceDiscoveryLookupBucketWaitMs = 100;
    auto discovererNode = startDiscoPeer(registrarPeerId, registrarAddrs, discovererOpts);

    std::string serviceId = "lifecycle-service";
    int64_t baselineCount = confirmedCount(*advertiserNode);

    LOGOS_ASSERT_TRUE(advertiserNode->discoStartAdvertising(serviceId, "", "").success);

    pollUntil([&] {
        auto res = discovererNode->discoLookup(serviceId, "", 5000);
        LOGOS_ASSERT_TRUE(res.success);
        return !res.value.empty();
    }, 2000);

    // registrarNode admits the ad, and advertiserNode also registers it with itself.
    pollUntil([&] {
        return confirmedCount(*advertiserNode) == baselineCount + 2;
    }, 2000);

    LOGOS_ASSERT_TRUE(pendingActionsCount(*advertiserNode) > 0);
    LOGOS_ASSERT_TRUE(advertiserNode->discoStop().success);
    LOGOS_ASSERT_EQ(pendingActionsCount(*advertiserNode), 0);

    LOGOS_ASSERT_TRUE(discovererNode->stop().success);
    LOGOS_ASSERT_TRUE(advertiserNode->stop().success);
    LOGOS_ASSERT_TRUE(registrarNode->stop().success);
}

LOGOS_TEST(disco_start_advertising_succeeds_after_resume_for_service_advertised_before_stop) {
    Libp2pModuleImpl node(discoOptions());
    LOGOS_ASSERT_TRUE(node.start().success);

    std::string serviceId = "resumed-service";

    LOGOS_ASSERT_TRUE(node.discoStartAdvertising(serviceId, "", "").success);
    LOGOS_ASSERT_TRUE(node.discoStop().success);
    LOGOS_ASSERT_TRUE(node.discoStart().success);
    LOGOS_ASSERT_TRUE(node.discoStartAdvertising(serviceId, "", "").success);

    LOGOS_ASSERT_TRUE(node.discoStopAdvertising(serviceId).success);

    LOGOS_ASSERT_TRUE(node.stop().success);
}

LOGOS_TEST(disco_lookup_returns_only_its_service_ads_with_dialable_addrs) {
    auto registrarNode = startDiscoPeer();
    auto [registrarPeerId, registrarAddrs] = getPeerInfoPair(*registrarNode);

    auto advertiserNode = startDiscoPeer(registrarPeerId, registrarAddrs);
    std::string advertiserPeerId = getPeerInfoPair(*advertiserNode).first;

    // discovererNode runs as a client, so it admits no REGISTER and keeps no copy of the ad.
    Libp2pModuleOptions discovererOpts = discoOptions();
    discovererOpts.serviceDiscoveryMode = SERVICE_DISCOVERY_MODE_CLIENT;
    auto discovererNode = startDiscoPeer(registrarPeerId, registrarAddrs, discovererOpts);

    std::string serviceId = "lookup-service";
    int64_t confirmedBaselineCount = confirmedCount(*advertiserNode);

    LOGOS_ASSERT_TRUE(advertiserNode->discoStartAdvertising(serviceId, "", "").success);

    // registrarNode admits the ad, and advertiserNode also registers it with itself.
    pollUntil([&] {
        return confirmedCount(*advertiserNode) == confirmedBaselineCount + 2;
    }, 2000);

    auto res = discovererNode->discoLookup(serviceId);
    LOGOS_ASSERT_TRUE(res.success);
    LOGOS_ASSERT_EQ(res.value.size(), size_t(1));
    auto decoded = discovererNode->decodeXpr(res.value[0].get<std::string>());
    LOGOS_ASSERT_TRUE(decoded.success);
    LOGOS_ASSERT_EQ(decoded.value["peerId"].get<std::string>(), advertiserPeerId);

    Libp2pModuleImpl dialerNode;
    LOGOS_ASSERT_TRUE(dialerNode.start().success);
    LOGOS_ASSERT_TRUE(dialerNode.connectPeer(
        advertiserPeerId, decoded.value["addrs"].get<std::vector<std::string>>(), 5000).success);

    // discovererNode then fails to dial the stopped advertiserNode and counts no GET_ADS to it.
    LOGOS_ASSERT_TRUE(discovererNode->disconnectPeer(advertiserPeerId).success);
    LOGOS_ASSERT_TRUE(advertiserNode->stop().success);

    int64_t getAdsBaselineCount = getAdsSentCount(*discovererNode);
    res = discovererNode->discoLookup("other-service");
    LOGOS_ASSERT_TRUE(res.success);
    LOGOS_ASSERT_TRUE(res.value.empty());
    // discovererNode and registrarNode both add the one GET_ADS to the shared counter.
    LOGOS_ASSERT_EQ(getAdsSentCount(*discovererNode), getAdsBaselineCount + 2);

    LOGOS_ASSERT_TRUE(dialerNode.stop().success);
    LOGOS_ASSERT_TRUE(discovererNode->stop().success);
    LOGOS_ASSERT_TRUE(registrarNode->stop().success);
}

LOGOS_TEST(disco_lookup_returns_at_most_f_lookup_ads) {
    // With E = 10 s, advertiserNodeB's waiting time rounds to 0 s.
    Libp2pModuleOptions registrarOpts = discoOptions();
    registrarOpts.addrs = {"/ip4/127.0.0.1/tcp/0", "/ip6/::1/tcp/0"};
    registrarOpts.serviceDiscoveryAdvertExpiryMs = 10000;
    auto registrarNode = startDiscoPeer(registrarOpts);
    auto [registrarPeerId, registrarAddrs] = getPeerInfoPair(*registrarNode);

    // advertiserNodeA connects from 127.0.0.1.
    auto advertiserNodeA = startDiscoPeer(registrarPeerId, {registrarAddrs[0]});

    std::string serviceId = "bounded-service";
    int64_t confirmedBaselineCount = confirmedCount(*advertiserNodeA);

    LOGOS_ASSERT_TRUE(advertiserNodeA->discoStartAdvertising(serviceId, "", "").success);

    // registrarNode admits the ad, and advertiserNodeA also registers it with itself.
    pollUntil([&] {
        return confirmedCount(*advertiserNodeA) == confirmedBaselineCount + 2;
    }, 2000);
    // Each advertiser stops before the next one starts, so no advertiser registers with another.
    LOGOS_ASSERT_TRUE(advertiserNodeA->stop().success);

    // advertiserNodeB connects from /ip6/::1, an IP that no cached ad uses.
    auto advertiserNodeB = startDiscoPeer(registrarPeerId, {registrarAddrs[1]});
    confirmedBaselineCount = confirmedCount(*advertiserNodeB);

    LOGOS_ASSERT_TRUE(advertiserNodeB->discoStartAdvertising(serviceId, "", "").success);

    pollUntil([&] {
        return confirmedCount(*advertiserNodeB) == confirmedBaselineCount + 2;
    }, 2000);
    LOGOS_ASSERT_TRUE(advertiserNodeB->stop().success);

    // Only registrarNode's cache holds the ads once both advertisers stop.
    auto discovererNodeA = startDiscoPeer(registrarPeerId, registrarAddrs);
    Libp2pModuleOptions discovererOpts = discoOptions();
    discovererOpts.serviceDiscoveryFLookup = 1;
    auto discovererNodeB = startDiscoPeer(registrarPeerId, registrarAddrs, discovererOpts);

    auto res = discovererNodeA->discoLookup(serviceId);
    LOGOS_ASSERT_TRUE(res.success);
    LOGOS_ASSERT_EQ(res.value.size(), size_t(2));

    // registrarNode's reply carries both ads, so only F_lookup cuts the result to one.
    res = discovererNodeB->discoLookup(serviceId);
    LOGOS_ASSERT_TRUE(res.success);
    LOGOS_ASSERT_EQ(res.value.size(), size_t(1));

    LOGOS_ASSERT_TRUE(discovererNodeB->stop().success);
    LOGOS_ASSERT_TRUE(discovererNodeA->stop().success);
    LOGOS_ASSERT_TRUE(registrarNode->stop().success);
}

LOGOS_TEST(disco_lookup_finds_ad_at_registrar_learned_from_closer_peers) {
    auto registrarNode = startDiscoPeer();
    auto [registrarPeerId, registrarAddrs] = getPeerInfoPair(*registrarNode);

    // From here on, a REGISTER from 127.0.0.1 waits about E = 900 s. fillerNode stops, so no FIND_NODE names it.
    LOGOS_ASSERT_TRUE(fillIpFree(*registrarNode, registrarAddrs)->stop().success);

    // discovererNode runs as a client, so it admits no REGISTER and keeps no copy of the ad.
    Libp2pModuleOptions discovererOpts = discoOptions();
    discovererOpts.serviceDiscoveryMode = SERVICE_DISCOVERY_MODE_CLIENT;
    auto discovererNode = startDiscoPeer(registrarPeerId, registrarAddrs, discovererOpts);

    std::string serviceId = "learned-service";

    // discovererNode builds its search table before a FIND_NODE reply could name advertiserNode.
    LOGOS_ASSERT_EQ(discovererNode->discoRegisterInterest(serviceId).value, true);

    auto advertiserNode = startDiscoPeer(registrarPeerId, registrarAddrs);
    std::string advertiserPeerId = getPeerInfoPair(*advertiserNode).first;
    int64_t confirmedBaselineCount = confirmedCount(*advertiserNode);

    LOGOS_ASSERT_TRUE(advertiserNode->discoStartAdvertising(serviceId, "", "").success);

    // advertiserNode registers the ad with itself.
    pollUntil([&] {
        return confirmedCount(*advertiserNode) == confirmedBaselineCount + 1;
    }, 2000);

    auto res = discovererNode->peerstoreGetPeerInfo(advertiserPeerId);
    LOGOS_ASSERT_TRUE(res.success);
    LOGOS_ASSERT_TRUE(res.value["addrs"].empty());

    pollUntil([&] {
        res = discovererNode->discoLookup(serviceId, "", 5000);
        LOGOS_ASSERT_TRUE(res.success);
        return !res.value.empty();
    }, 2000);

    // registrarNode admitted no copy, so only advertiserNode could answer the lookup.
    LOGOS_ASSERT_EQ(confirmedCount(*advertiserNode), confirmedBaselineCount + 1);

    LOGOS_ASSERT_TRUE(discovererNode->stop().success);
    LOGOS_ASSERT_TRUE(advertiserNode->stop().success);
    LOGOS_ASSERT_TRUE(registrarNode->stop().success);
}

LOGOS_TEST(disco_service_data_changes_only_advertisers_own_record) {
    // registrarNode keeps ads for E = 10 s, so advertiserNodeB's waiting time rounds to 0 s.
    Libp2pModuleOptions registrarOpts = discoOptions();
    registrarOpts.addrs = {"/ip4/127.0.0.1/tcp/0", "/ip6/::1/tcp/0"};
    registrarOpts.serviceDiscoveryAdvertExpiryMs = 10000;
    auto registrarNode = startDiscoPeer(registrarOpts);
    auto [registrarPeerId, registrarAddrs] = getPeerInfoPair(*registrarNode);

    // advertiserNodeA connects from 127.0.0.1.
    auto advertiserNodeA = startDiscoPeer(registrarPeerId, {registrarAddrs[0]});
    std::string advertiserPeerIdA = getPeerInfoPair(*advertiserNodeA).first;

    // advertiserNodeB connects from /ip6/::1, an IP that no cached ad uses.
    auto advertiserNodeB = startDiscoPeer(registrarPeerId, {registrarAddrs[1]});

    // discovererNode runs as a client, so it admits no REGISTER and keeps no copy of the ad.
    Libp2pModuleOptions discovererOpts = discoOptions();
    discovererOpts.serviceDiscoveryMode = SERVICE_DISCOVERY_MODE_CLIENT;
    auto discovererNode = startDiscoPeer(registrarPeerId, registrarAddrs, discovererOpts);

    std::string serviceId = "data-service";
    // 0x00 ends a C string.
    std::string serviceData = "version=2" + std::string(1, '\0') + "proto=test";

    LOGOS_ASSERT_TRUE(advertiserNodeA->discoStartAdvertising(serviceId, serviceData, "").success);

    StdLogosResult res;
    // discoLookup does not filter ads by serviceData.
    pollUntil([&] {
        res = discovererNode->discoLookup(serviceId, "version=9");
        LOGOS_ASSERT_TRUE(res.success);
        return !res.value.empty();
    }, 2000);

    LOGOS_ASSERT_EQ(res.value.size(), size_t(1));
    auto decoded = discovererNode->decodeXpr(res.value[0].get<std::string>());
    LOGOS_ASSERT_TRUE(decoded.success);
    LOGOS_ASSERT_EQ(decoded.value["peerId"].get<std::string>(), advertiserPeerIdA);
    LOGOS_ASSERT_EQ(base64Decode(decoded.value["services"][0]["data"].get<std::string>()),
                    serviceData);

    auto xpr = advertiserNodeB->createXpr({}, {{serviceId, toBytes("version=3")}}, 0);
    LOGOS_ASSERT_TRUE(xpr.success);
    std::string advertisement = xpr.value.get<std::string>();

    LOGOS_ASSERT_TRUE(
        advertiserNodeB->discoStartAdvertising(serviceId, "version=4", advertisement).success);

    pollUntil([&] {
        res = discovererNode->discoLookup(serviceId);
        LOGOS_ASSERT_TRUE(res.success);
        return res.value.size() == 2;
    }, 2000);

    // discoLookup returns the ads in no fixed order.
    LOGOS_ASSERT_TRUE(res.value[0].get<std::string>() == advertisement ||
                      res.value[1].get<std::string>() == advertisement);

    LOGOS_ASSERT_TRUE(discovererNode->stop().success);
    LOGOS_ASSERT_TRUE(advertiserNodeB->stop().success);
    LOGOS_ASSERT_TRUE(advertiserNodeA->stop().success);
    LOGOS_ASSERT_TRUE(registrarNode->stop().success);
}

LOGOS_TEST(disco_lookup_deadline_returns_success) {
    auto registrarNode = startDiscoPeer();
    auto [registrarPeerId, registrarAddrs] = getPeerInfoPair(*registrarNode);

    auto discovererNode = startDiscoPeer(registrarPeerId, registrarAddrs);

    auto res = discovererNode->discoLookup("no-such-service", "", 1);
    LOGOS_ASSERT_TRUE(res.success);
    LOGOS_ASSERT_TRUE(res.value.is_array());

    LOGOS_ASSERT_TRUE(discovererNode->stop().success);
    LOGOS_ASSERT_TRUE(registrarNode->stop().success);
}

LOGOS_TEST(disco_advertise_foreign_xpr) {
    auto registrarNode = startDiscoPeer();
    auto [registrarPeerId, registrarAddrs] = getPeerInfoPair(*registrarNode);

    auto advertiserNode = startDiscoPeer(registrarPeerId, registrarAddrs);
    auto discovererNode = startDiscoPeer(registrarPeerId, registrarAddrs);

    // The consuming module's own switch: it mounts no service discovery, so only
    // the record it hands over can carry it into the DHT.
    Libp2pModuleImpl providerNode(Libp2pModuleOptions{ .mountServiceDiscovery = false });
    LOGOS_ASSERT_TRUE(providerNode.start().success);
    auto [providerPeerId, providerAddrs] = getPeerInfoPair(providerNode);

    std::string serviceId = "foreign-service";
    std::string serviceData = "version=3";
    std::map<std::string, std::vector<uint8_t>> services = {
        {serviceId, std::vector<uint8_t>(serviceData.begin(), serviceData.end())},
    };

    auto xpr = providerNode.createXpr(providerAddrs, services, 0);
    LOGOS_ASSERT_TRUE(xpr.success);
    std::string advertisement = xpr.value.get<std::string>();

    LOGOS_ASSERT_TRUE(
        advertiserNode->discoStartAdvertising(serviceId, serviceData, advertisement).success);
    LOGOS_ASSERT_TRUE(discovererNode->discoRegisterInterest(serviceId).success);

    StdLogosResult res;
    pollUntil([&] {
        res = discovererNode->discoLookup(serviceId);
        LOGOS_ASSERT_TRUE(res.success);
        return !res.value.empty();
    }, 5000);

    auto records = res.value;

    // The advertiser published someone else's record, so the discoverer reaches
    // the service switch and not the advertiser.
    LOGOS_ASSERT_TRUE(records[0].is_string());
    auto decoded = discovererNode->decodeXpr(records[0].get<std::string>());
    LOGOS_ASSERT_TRUE(decoded.success);
    LOGOS_ASSERT_EQ(decoded.value["peerId"].get<std::string>(), providerPeerId);
    LOGOS_ASSERT_FALSE(decoded.value["addrs"].empty());
    LOGOS_ASSERT_EQ(decoded.value["addrs"][0].get<std::string>(), providerAddrs[0]);
    LOGOS_ASSERT_TRUE(
        discovererNode->discoStartAdvertising(serviceId, records[0].get<std::string>()).success);

    LOGOS_ASSERT_TRUE(advertiserNode->discoStop().success);
    LOGOS_ASSERT_TRUE(discovererNode->discoStop().success);
    LOGOS_ASSERT_TRUE(registrarNode->discoStop().success);

    LOGOS_ASSERT_TRUE(advertiserNode->stop().success);
    LOGOS_ASSERT_TRUE(discovererNode->stop().success);
    LOGOS_ASSERT_TRUE(registrarNode->stop().success);
    LOGOS_ASSERT_TRUE(providerNode.stop().success);
}

LOGOS_TEST(disco_advertise_rejects_bad_xpr) {
    Libp2pModuleImpl node(discoOptions());
    LOGOS_ASSERT_TRUE(node.start().success);

    std::string serviceId = "checked-service";

    LOGOS_ASSERT_TRUE(node.discoStartAdvertising(serviceId, "", "not base64!").error.find(
        "discoStartAdvertising: invalid base64") != std::string::npos);

    auto other = node.createXpr({}, {{"other-service", {}}}, 0);
    LOGOS_ASSERT_TRUE(other.success);
    LOGOS_ASSERT_FALSE(
        node.discoStartAdvertising(serviceId, "", other.value.get<std::string>()).success);

    auto signedXpr = node.createXpr({}, {{serviceId, {}}}, 0);
    LOGOS_ASSERT_TRUE(signedXpr.success);
    std::string rawBytes = base64Decode(signedXpr.value.get<std::string>());
    rawBytes[rawBytes.size() / 2] ^= 0xff;
    std::string tampered = base64Encode(
        std::vector<uint8_t>(rawBytes.begin(), rawBytes.end()));
    LOGOS_ASSERT_FALSE(node.discoStartAdvertising(serviceId, "", tampered).success);

    LOGOS_ASSERT_TRUE(node.stop().success);
}

LOGOS_TEST(disco_signed_ad_for_two_services_found_unchanged) {
    auto registrarNode = startDiscoPeer();
    auto [registrarPeerId, registrarAddrs] = getPeerInfoPair(*registrarNode);

    auto advertiserNode = startDiscoPeer(registrarPeerId, registrarAddrs);

    // discovererNode runs as a client, so it admits no REGISTER and keeps no copy of the ad.
    Libp2pModuleOptions discovererOpts = discoOptions();
    discovererOpts.serviceDiscoveryMode = SERVICE_DISCOVERY_MODE_CLIENT;
    auto discovererNode = startDiscoPeer(registrarPeerId, registrarAddrs, discovererOpts);

    std::string serviceId = "signed-service";

    auto xpr = advertiserNode->createXpr(
        {}, {{serviceId, {0x01, 0x00, 0xff}}, {"other-service", {}}}, 0);
    LOGOS_ASSERT_TRUE(xpr.success);
    std::string advertisement = xpr.value.get<std::string>();
    int64_t confirmedBaselineCount = confirmedCount(*advertiserNode);

    LOGOS_ASSERT_TRUE(advertiserNode->discoStartAdvertising(serviceId, advertisement).success);

    // registrarNode admits the ad, and advertiserNode also registers it with itself.
    pollUntil([&] {
        return confirmedCount(*advertiserNode) == confirmedBaselineCount + 2;
    }, 2000);

    auto res = discovererNode->discoLookup(serviceId);
    LOGOS_ASSERT_TRUE(res.success);
    LOGOS_ASSERT_EQ(res.value.size(), size_t(1));
    LOGOS_ASSERT_EQ(res.value[0].get<std::string>(), advertisement);

    LOGOS_ASSERT_TRUE(discovererNode->stop().success);
    LOGOS_ASSERT_TRUE(advertiserNode->stop().success);
    LOGOS_ASSERT_TRUE(registrarNode->stop().success);
}

LOGOS_TEST(disco_client_mode_node_acts_only_as_discoverer) {
    auto registrarNode = startDiscoPeer();
    auto [registrarPeerId, registrarAddrs] = getPeerInfoPair(*registrarNode);

    auto advertiserNodeA = startDiscoPeer(registrarPeerId, registrarAddrs);

    Libp2pModuleOptions clientOpts = discoOptions();
    clientOpts.serviceDiscoveryMode = SERVICE_DISCOVERY_MODE_CLIENT;
    auto clientNode = startDiscoPeer(registrarPeerId, registrarAddrs, clientOpts);
    auto [clientPeerId, clientAddrs] = getPeerInfoPair(*clientNode);

    std::string serviceId = "client-service";

    LOGOS_ASSERT_TRUE(clientNode->discoStartAdvertising(serviceId, "", "").error.find(
        "cannot advertise in client mode") != std::string::npos);

    int64_t confirmedBaselineCount = confirmedCount(*advertiserNodeA);

    LOGOS_ASSERT_TRUE(advertiserNodeA->discoStartAdvertising(serviceId, "", "").success);

    // registrarNode admits the ad, and advertiserNodeA also registers it with itself.
    pollUntil([&] {
        return confirmedCount(*advertiserNodeA) == confirmedBaselineCount + 2;
    }, 2000);

    auto res = clientNode->discoLookup(serviceId);
    LOGOS_ASSERT_TRUE(res.success);
    LOGOS_ASSERT_EQ(res.value.size(), size_t(1));

    // advertiserNodeB and discovererNode know only clientNode, so they send their requests there.
    auto advertiserNodeB = startDiscoPeer(clientPeerId, clientAddrs);
    auto discovererNode = startDiscoPeer(clientPeerId, clientAddrs);

    int64_t evictionBaselineCount = resetEvictionCount(*advertiserNodeB);

    LOGOS_ASSERT_TRUE(advertiserNodeB->discoStartAdvertising("other-service", "", "").success);

    // advertiserNodeB evicts clientNode when clientNode resets the REGISTER stream.
    pollUntil([&] {
        return resetEvictionCount(*advertiserNodeB) > evictionBaselineCount;
    }, 2000);

    evictionBaselineCount = resetEvictionCount(*discovererNode);

    res = discovererNode->discoLookup(serviceId);
    LOGOS_ASSERT_TRUE(res.success);
    LOGOS_ASSERT_TRUE(res.value.empty());
    LOGOS_ASSERT_TRUE(resetEvictionCount(*discovererNode) > evictionBaselineCount);

    LOGOS_ASSERT_TRUE(discovererNode->stop().success);
    LOGOS_ASSERT_TRUE(advertiserNodeB->stop().success);
    LOGOS_ASSERT_TRUE(clientNode->stop().success);
    LOGOS_ASSERT_TRUE(advertiserNodeA->stop().success);
    LOGOS_ASSERT_TRUE(registrarNode->stop().success);
}

LOGOS_TEST(disco_stopped_ad_stays_out_of_lookups_after_e) {
    // registrarNode keeps an ad for E = 2 s.
    Libp2pModuleOptions registrarOpts = discoOptions();
    registrarOpts.serviceDiscoveryAdvertExpiryMs = 2000;
    auto registrarNode = startDiscoPeer(registrarOpts);
    auto [registrarPeerId, registrarAddrs] = getPeerInfoPair(*registrarNode);

    // advertiserNode uses the same E, because it also registers the ad with itself.
    auto advertiserNode = startDiscoPeer(registrarPeerId, registrarAddrs, registrarOpts);
    auto [advertiserPeerId, advertiserAddrs] = getPeerInfoPair(*advertiserNode);

    // discovererNode runs as a client, so it admits no REGISTER and keeps no copy of the ad.
    Libp2pModuleOptions discovererOpts = discoOptions();
    discovererOpts.serviceDiscoveryMode = SERVICE_DISCOVERY_MODE_CLIENT;
    discovererOpts.serviceDiscoveryFLookup = 1;
    discovererOpts.serviceDiscoveryLookupBucketWaitMs = 100;
    // discovererNode also queries advertiserNode, whose own registrar holds the ad too.
    discovererOpts.bootstrapNodes.push_back({advertiserPeerId, advertiserAddrs});
    auto discovererNode = startDiscoPeer(registrarPeerId, registrarAddrs, discovererOpts);

    std::string serviceId = "expiry-service";

    auto xpr = advertiserNode->createXpr(advertiserAddrs, {{serviceId, {}}}, 0);
    LOGOS_ASSERT_TRUE(xpr.success);
    std::string advertisement = xpr.value.get<std::string>();
    int64_t baselineCount = registerSentCount(*advertiserNode);

    auto advertiseTime = std::chrono::steady_clock::now();
    LOGOS_ASSERT_TRUE(advertiserNode->discoStartAdvertising(serviceId, advertisement).success);

    // discovererNode finds the ad within E.
    StdLogosResult res;
    pollUntil([&] {
        res = discovererNode->discoLookup(serviceId, "", 5000);
        LOGOS_ASSERT_TRUE(res.success);
        return !res.value.empty();
    }, 2000);

    LOGOS_ASSERT_EQ(res.value[0].get<std::string>(), advertisement);

    // registrarNode answers the first REGISTER with Wait, and both ends count each REGISTER.
    pollUntil([&] {
        return registerSentCount(*advertiserNode) == baselineCount + 4;
    }, 2000);
    auto admitTime = std::chrono::steady_clock::now();

    // advertiserNode stops advertising; registrars still hold the ad until E.
    LOGOS_ASSERT_TRUE(advertiserNode->discoStopAdvertising(serviceId).success);

    pollUntil([&] {
        res = discovererNode->discoLookup(serviceId, "", 5000);
        LOGOS_ASSERT_TRUE(res.success);
        return res.value.empty();
    }, 2 * registrarOpts.serviceDiscoveryAdvertExpiryMs);

    // A registrar keeps the ad for E after its admission.
    auto advertExpiry = std::chrono::milliseconds(registrarOpts.serviceDiscoveryAdvertExpiryMs);
    LOGOS_ASSERT_TRUE(std::chrono::steady_clock::now() >= advertiseTime + advertExpiry);
    // The loop must start before a renewal could put the ad back.
    LOGOS_ASSERT_TRUE(std::chrono::steady_clock::now() < admitTime + 2 * advertExpiry);

    // A renewal by advertiserNode would put the ad back in its own registrar at about 2E after admission.
    while (std::chrono::steady_clock::now() <
           admitTime + 2 * advertExpiry + std::chrono::seconds(1)) {
        res = discovererNode->discoLookup(serviceId, "", 5000);
        LOGOS_ASSERT_TRUE(res.success);
        LOGOS_ASSERT_TRUE(res.value.empty());
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

    LOGOS_ASSERT_TRUE(discovererNode->stop().success);
    LOGOS_ASSERT_TRUE(advertiserNode->stop().success);
    LOGOS_ASSERT_TRUE(registrarNode->stop().success);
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

    std::vector<std::unique_ptr<Libp2pModuleImpl>> registrarNodes;
    Libp2pModuleOptions advertiserOpts = discoOptions();
    advertiserOpts.serviceDiscoveryKRegister = 2;
    advertiserOpts.serviceDiscoveryBucketsCount = 2;
    for (const auto& key : registrarKeys) {
        Libp2pModuleOptions registrarOpts = discoOptions();
        registrarOpts.privKey = decodeHex(key);
        registrarNodes.push_back(startDiscoPeer(registrarOpts));
        advertiserOpts.bootstrapNodes.push_back(getPeerInfoPair(*registrarNodes.back()));
    }

    Libp2pModuleImpl advertiserNode(advertiserOpts);
    LOGOS_ASSERT_TRUE(advertiserNode.start().success);
    LOGOS_ASSERT_TRUE(advertiserNode.discoStart().success);
    auto [registrarPeerId, registrarAddrs] = advertiserOpts.bootstrapNodes.front();
    LOGOS_ASSERT_TRUE(advertiserNode.connectPeer(registrarPeerId, registrarAddrs, 5000).success);

    std::string serviceId = "spread-service";
    int64_t baselineCount = confirmedCount(advertiserNode);

    LOGOS_ASSERT_TRUE(advertiserNode.discoStartAdvertising(serviceId, "", "").success);
    // Two registration tasks per bucket, so the third registrar in each bucket gets no REGISTER.
    LOGOS_ASSERT_EQ(pendingActionsCount(advertiserNode), 4);

    // Two registrars from each of the 2 buckets, plus the advertiser's own registration.
    pollUntil([&] {
        return confirmedCount(advertiserNode) == baselineCount + 5;
    }, 5000);

    LOGOS_ASSERT_TRUE(advertiserNode.stop().success);
    for (auto& node : registrarNodes) LOGOS_ASSERT_TRUE(node->stop().success);
}

LOGOS_TEST(disco_same_ip_advertiser_waits_then_is_admitted) {
    // With E = 2 s, fillerNode's ads expire, so the wait of a same-IP advertiser comes to an end.
    Libp2pModuleOptions registrarOpts = discoOptions();
    registrarOpts.serviceDiscoveryAdvertExpiryMs = 2000;
    auto registrarNode = startDiscoPeer(registrarOpts);
    auto [registrarPeerId, registrarAddrs] = getPeerInfoPair(*registrarNode);

    LOGOS_ASSERT_TRUE(fillIpFree(*registrarNode, registrarAddrs)->stop().success);

    // advertiserNode connects from 127.0.0.1, the IP of fillerNode's ads.
    auto advertiserNode = startDiscoPeer(registrarPeerId, registrarAddrs);
    int64_t waitBaselineCount = waitCount(*advertiserNode);
    int64_t confirmedBaselineCount = confirmedCount(*advertiserNode);

    LOGOS_ASSERT_TRUE(advertiserNode->discoStartAdvertising("same-ip-service", "", "").success);

    // registrarNode and advertiserNode's own registrar each answer Wait first, then admit the ad.
    pollUntil([&] {
        return waitCount(*advertiserNode) >= waitBaselineCount + 2;
    }, 10000);
    pollUntil([&] {
        return confirmedCount(*advertiserNode) >= confirmedBaselineCount + 2;
    }, 10000);

    LOGOS_ASSERT_TRUE(advertiserNode->stop().success);
    LOGOS_ASSERT_TRUE(registrarNode->stop().success);
}

LOGOS_TEST(disco_ipv6_advertiser_admitted_while_same_ip_advertiser_waits) {
    // With the default E = 900 s, an advertiser that takes the full IP wait stays out for the whole test.
    // advertiserNodeA's IP wait stays in the IP bound, so it does not delay the service from another IP.
    Libp2pModuleOptions registrarOpts = discoOptions();
    registrarOpts.addrs = {"/ip4/127.0.0.1/tcp/0", "/ip6/::1/tcp/0"};
    auto registrarNode = startDiscoPeer(registrarOpts);
    auto [registrarPeerId, registrarAddrs] = getPeerInfoPair(*registrarNode);

    LOGOS_ASSERT_TRUE(fillIpFree(*registrarNode, {registrarAddrs[0]})->stop().success);

    std::string serviceId = "subnet-service";

    // advertiserNodeA connects from 127.0.0.1, the IP of fillerNode's ads.
    auto advertiserNodeA = startDiscoPeer(registrarPeerId, {registrarAddrs[0]});
    std::string peerIdA = getPeerInfoPair(*advertiserNodeA).first;
    int64_t waitBaselineCount = waitCount(*advertiserNodeA);

    LOGOS_ASSERT_TRUE(advertiserNodeA->discoStartAdvertising(serviceId, "", "").success);

    // registrarNode and advertiserNodeA's own registrar each answer Wait.
    pollUntil([&] {
        return waitCount(*advertiserNodeA) >= waitBaselineCount + 2;
    }, 10000);
    // Each advertiser stops before the next one starts, so no advertiser registers with another.
    LOGOS_ASSERT_TRUE(advertiserNodeA->stop().success);

    // advertiserNodeB connects from /ip6/::1, an IP that no cached ad uses.
    auto advertiserNodeB = startDiscoPeer(registrarPeerId, {registrarAddrs[1]});
    std::string peerIdB = getPeerInfoPair(*advertiserNodeB).first;
    int64_t confirmedBaselineCount = confirmedCount(*advertiserNodeB);

    LOGOS_ASSERT_TRUE(advertiserNodeB->discoStartAdvertising(serviceId, "", "").success);

    // registrarNode and advertiserNodeB's own registrar both admit the ad.
    pollUntil([&] {
        return confirmedCount(*advertiserNodeB) >= confirmedBaselineCount + 2;
    }, 10000);
    LOGOS_ASSERT_TRUE(advertiserNodeB->stop().success);

    auto cached = cachedAdvertisers(*registrarNode, serviceId);
    LOGOS_ASSERT_EQ(cached.count(peerIdB), size_t(1));
    LOGOS_ASSERT_EQ(cached.count(peerIdA), size_t(0));

    LOGOS_ASSERT_TRUE(registrarNode->stop().success);
}

LOGOS_TEST(disco_full_registrar_keeps_cached_ad_and_makes_advertiser_wait) {
    Libp2pModuleOptions registrarOpts = discoOptions();
    registrarOpts.addrs = {"/ip4/127.0.0.1/tcp/0", "/ip6/::1/tcp/0"};
    registrarOpts.serviceDiscoveryAdvertCacheCap = 1;
    auto registrarNode = startDiscoPeer(registrarOpts);
    auto [registrarPeerId, registrarAddrs] = getPeerInfoPair(*registrarNode);

    // advertiserNodeA connects from 127.0.0.1.
    auto advertiserNodeA = startDiscoPeer(registrarPeerId, {registrarAddrs[0]});

    std::string serviceId = "cached-service";
    int64_t confirmedBaselineCount = confirmedCount(*advertiserNodeA);

    LOGOS_ASSERT_TRUE(advertiserNodeA->discoStartAdvertising(serviceId, "", "").success);

    // registrarNode admits the ad, and advertiserNodeA also registers it with itself.
    pollUntil([&] {
        return confirmedCount(*advertiserNodeA) == confirmedBaselineCount + 2;
    }, 2000);
    LOGOS_ASSERT_TRUE(advertiserNodeA->stop().success);

    // Only registrarNode's cache holds the ad once advertiserNodeA stops.
    auto res = registrarNode->discoLookup(serviceId);
    LOGOS_ASSERT_TRUE(res.success);
    LOGOS_ASSERT_FALSE(res.value.empty());

    // advertiserNodeB has a new IP and service, so only the full cache can make it wait.
    auto advertiserNodeB = startDiscoPeer(registrarPeerId, {registrarAddrs[1]});
    int64_t waitBaselineCount = waitCount(*advertiserNodeB);

    LOGOS_ASSERT_TRUE(advertiserNodeB->discoStartAdvertising("newcomer-service", "", "").success);

    // registrarNode and advertiserNodeB's own registrar both answer the first REGISTER with Wait.
    pollUntil([&] {
        return waitCount(*advertiserNodeB) == waitBaselineCount + 2;
    }, 2000);

    // registrarNode never evicts a live ad to admit another.
    res = registrarNode->discoLookup(serviceId);
    LOGOS_ASSERT_TRUE(res.success);
    LOGOS_ASSERT_FALSE(res.value.empty());

    LOGOS_ASSERT_TRUE(advertiserNodeB->stop().success);
    LOGOS_ASSERT_TRUE(registrarNode->stop().success);
}

LOGOS_TEST(disco_register_interest_sends_no_get_ads_until_lookup) {
    auto registrarNode = startDiscoPeer();
    auto [registrarPeerId, registrarAddrs] = getPeerInfoPair(*registrarNode);

    auto discovererNode = startDiscoPeer(registrarPeerId, registrarAddrs);

    std::string serviceId = "discovered-service";

    int64_t baselineCount = getAdsSentCount(*discovererNode);
    LOGOS_ASSERT_EQ(discovererNode->discoRegisterInterest(serviceId).value, true);

    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    LOGOS_ASSERT_EQ(getAdsSentCount(*discovererNode), baselineCount);

    LOGOS_ASSERT_TRUE(discovererNode->discoLookup(serviceId, "", 5000).success);
    // discovererNode and registrarNode both add the one GET_ADS to the shared counter.
    LOGOS_ASSERT_EQ(getAdsSentCount(*discovererNode), baselineCount + 2);

    LOGOS_ASSERT_TRUE(discovererNode->stop().success);
    LOGOS_ASSERT_TRUE(registrarNode->stop().success);
}

LOGOS_TEST(disco_start_advertising_succeeds_when_service_already_advertised) {
    Libp2pModuleImpl node(discoOptions());
    LOGOS_ASSERT_TRUE(node.start().success);
    LOGOS_ASSERT_TRUE(node.discoStart().success);

    std::string serviceId = "repeated-service";

    auto xpr = node.createXpr({}, {{serviceId, {}}}, 0);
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

    LOGOS_ASSERT_TRUE(node.discoStartAdvertising(serviceId, "", "").success);

    LOGOS_ASSERT_TRUE(node.discoStopAdvertising(serviceId).success);
    LOGOS_ASSERT_TRUE(node.discoStopAdvertising(serviceId).success);
    LOGOS_ASSERT_TRUE(node.discoStopAdvertising("other-service").success);

    LOGOS_ASSERT_TRUE(node.stop().success);
}

LOGOS_TEST(disco_register_interest_returns_false_when_interest_already_registered) {
    Libp2pModuleImpl node(discoOptions());
    LOGOS_ASSERT_TRUE(node.start().success);
    LOGOS_ASSERT_TRUE(node.discoStart().success);

    std::string serviceId = "interest-service";

    LOGOS_ASSERT_EQ(node.discoRegisterInterest(serviceId).value, true);
    LOGOS_ASSERT_EQ(node.discoRegisterInterest(serviceId).value, false);

    LOGOS_ASSERT_TRUE(node.stop().success);
}

LOGOS_TEST(disco_calls_reject_nul_bytes) {
    Libp2pModuleImpl node(discoOptions());
    LOGOS_ASSERT_TRUE(node.start().success);

    std::string serviceId = "nul-service" + std::string(1, '\0') + "tail";
    std::string nulError = "must not contain NUL bytes";

    LOGOS_ASSERT_TRUE(
        node.discoStartAdvertising(serviceId, "", "").error.find(nulError) != std::string::npos);
    LOGOS_ASSERT_TRUE(node.discoStopAdvertising(serviceId).error.find(nulError) != std::string::npos);
    LOGOS_ASSERT_TRUE(node.discoRegisterInterest(serviceId).error.find(nulError) != std::string::npos);
    LOGOS_ASSERT_TRUE(
        node.discoUnregisterInterest(serviceId).error.find(nulError) != std::string::npos);
    LOGOS_ASSERT_TRUE(node.discoLookup(serviceId).error.find(nulError) != std::string::npos);
    LOGOS_ASSERT_TRUE(node.createXpr({serviceId}, {}, 0).error.find(nulError) != std::string::npos);
    LOGOS_ASSERT_TRUE(
        node.createXpr({}, {{serviceId, {}}}, 0).error.find(nulError) != std::string::npos);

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

LOGOS_TEST(disco_calls_fail_after_disco_stop) {
    auto registrarNode = startDiscoPeer();
    auto [registrarPeerId, registrarAddrs] = getPeerInfoPair(*registrarNode);

    auto advertiserNode = startDiscoPeer(registrarPeerId, registrarAddrs);

    std::string serviceId = "paused-service";
    std::string stoppedError = "service discovery stopped";

    LOGOS_ASSERT_TRUE(advertiserNode->discoStartAdvertising(serviceId, "", "").success);
    LOGOS_ASSERT_TRUE(advertiserNode->discoRegisterInterest(serviceId).success);

    LOGOS_ASSERT_TRUE(advertiserNode->discoStop().success);
    LOGOS_ASSERT_TRUE(advertiserNode->discoStop().success);

    LOGOS_ASSERT_TRUE(
        advertiserNode->discoUnregisterInterest(serviceId).error.find(stoppedError) != std::string::npos);
    LOGOS_ASSERT_TRUE(
        advertiserNode->discoRegisterInterest(serviceId).error.find(stoppedError) != std::string::npos);
    LOGOS_ASSERT_TRUE(
        advertiserNode->discoLookup(serviceId, "", 5000).error.find(stoppedError) != std::string::npos);
    LOGOS_ASSERT_TRUE(advertiserNode->discoRandomLookup().error.find(stoppedError) != std::string::npos);
    LOGOS_ASSERT_TRUE(advertiserNode->discoStartAdvertising("other-service", "", "").error.find(
        stoppedError) != std::string::npos);
    LOGOS_ASSERT_TRUE(
        advertiserNode->discoStopAdvertising(serviceId).error.find(stoppedError) != std::string::npos);

    int64_t serverModeBaselineCount = serverModeCount(*advertiserNode);
    LOGOS_ASSERT_TRUE(advertiserNode->discoStart().success);
    LOGOS_ASSERT_EQ(serverModeCount(*advertiserNode), serverModeBaselineCount + 1);

    int64_t getAdsBaselineCount = getAdsSentCount(*advertiserNode);
    LOGOS_ASSERT_TRUE(advertiserNode->discoLookup(serviceId, "", 5000).success);
    // advertiserNode and registrarNode both add the one GET_ADS to the shared counter.
    LOGOS_ASSERT_EQ(getAdsSentCount(*advertiserNode), getAdsBaselineCount + 2);

    LOGOS_ASSERT_TRUE(advertiserNode->stop().success);
    LOGOS_ASSERT_TRUE(registrarNode->stop().success);
}

LOGOS_TEST(disco_calls_fail_when_service_discovery_not_mounted) {
    Libp2pModuleImpl node(Libp2pModuleOptions{ .mountServiceDiscovery = false });
    LOGOS_ASSERT_TRUE(node.start().success);

    std::string serviceId = "not-mounted-service";
    std::string notMountedError = "service discovery not mounted";

    LOGOS_ASSERT_TRUE(node.discoStart().error.find(notMountedError) != std::string::npos);
    LOGOS_ASSERT_TRUE(node.discoStop().error.find(notMountedError) != std::string::npos);
    LOGOS_ASSERT_TRUE(
        node.discoStartAdvertising(serviceId, "", "").error.find(notMountedError) != std::string::npos);
    LOGOS_ASSERT_TRUE(
        node.discoStopAdvertising(serviceId).error.find(notMountedError) != std::string::npos);
    LOGOS_ASSERT_TRUE(
        node.discoRegisterInterest(serviceId).error.find(notMountedError) != std::string::npos);
    LOGOS_ASSERT_TRUE(
        node.discoUnregisterInterest(serviceId).error.find(notMountedError) != std::string::npos);
    LOGOS_ASSERT_TRUE(node.discoLookup(serviceId).error.find(notMountedError) != std::string::npos);
    LOGOS_ASSERT_TRUE(node.discoRandomLookup().error.find(notMountedError) != std::string::npos);

    LOGOS_ASSERT_TRUE(node.stop().success);
}

LOGOS_TEST(disco_calls_fail_before_node_start) {
    Libp2pModuleImpl node(discoOptions());

    std::string serviceId = "unstarted-service";
    std::string noContextError = "No libp2p context";

    LOGOS_ASSERT_TRUE(node.discoStart().error.find(noContextError) != std::string::npos);
    LOGOS_ASSERT_TRUE(node.discoStop().error.find(noContextError) != std::string::npos);
    LOGOS_ASSERT_TRUE(
        node.discoStartAdvertising(serviceId, "", "").error.find(noContextError) != std::string::npos);
    LOGOS_ASSERT_TRUE(
        node.discoStopAdvertising(serviceId).error.find(noContextError) != std::string::npos);
    LOGOS_ASSERT_TRUE(
        node.discoRegisterInterest(serviceId).error.find(noContextError) != std::string::npos);
    LOGOS_ASSERT_TRUE(
        node.discoUnregisterInterest(serviceId).error.find(noContextError) != std::string::npos);
    LOGOS_ASSERT_TRUE(node.discoLookup(serviceId).error.find(noContextError) != std::string::npos);
    LOGOS_ASSERT_TRUE(node.discoRandomLookup().error.find(noContextError) != std::string::npos);
}

LOGOS_TEST(disco_calls_fail_after_node_stop) {
    Libp2pModuleImpl node(discoOptions());
    LOGOS_ASSERT_TRUE(node.start().success);
    LOGOS_ASSERT_TRUE(node.stop().success);

    std::string serviceId = "stopped-node-service";
    std::string notStartedError = "switch not started";

    LOGOS_ASSERT_TRUE(node.discoStart().error.find(notStartedError) != std::string::npos);
    LOGOS_ASSERT_TRUE(node.discoStop().error.find(notStartedError) != std::string::npos);
    LOGOS_ASSERT_TRUE(
        node.discoStartAdvertising(serviceId, "", "").error.find(notStartedError) != std::string::npos);
    LOGOS_ASSERT_TRUE(
        node.discoStopAdvertising(serviceId).error.find(notStartedError) != std::string::npos);
    LOGOS_ASSERT_TRUE(
        node.discoRegisterInterest(serviceId).error.find(notStartedError) != std::string::npos);
    LOGOS_ASSERT_TRUE(
        node.discoUnregisterInterest(serviceId).error.find(notStartedError) != std::string::npos);
    LOGOS_ASSERT_TRUE(node.discoLookup(serviceId).error.find(notStartedError) != std::string::npos);
    LOGOS_ASSERT_TRUE(node.discoRandomLookup().error.find(notStartedError) != std::string::npos);
}

LOGOS_TEST(disco_random_lookup_returns_unsigned_records) {
    Libp2pModuleImpl discovererNode(discoOptions());
    LOGOS_ASSERT_TRUE(discovererNode.start().success);
    auto [discovererPeerId, discovererAddrs] = getPeerInfoPair(discovererNode);

    auto advertiserNode = startDiscoPeer(discovererPeerId, discovererAddrs);

    std::string serviceId = "random-service";

    auto xpr = advertiserNode->createXpr({}, {{serviceId, {}}}, 0);
    LOGOS_ASSERT_TRUE(xpr.success);
    std::string advertisement = xpr.value.get<std::string>();

    // The module publishes no node's own XPR, so a walk finds only advertised XPRs.
    LOGOS_ASSERT_TRUE(advertiserNode->discoStartAdvertising(serviceId, advertisement).success);

    StdLogosResult res;
    pollUntil([&] {
        res = discovererNode.discoRandomLookup();
        LOGOS_ASSERT_TRUE(res.success);
        return !res.value.empty();
    }, 5000);

    LOGOS_ASSERT_EQ(res.value.size(), size_t(1));
    LOGOS_ASSERT_EQ(res.value[0], discovererNode.decodeXpr(advertisement).value);

    LOGOS_ASSERT_TRUE(advertiserNode->stop().success);
    LOGOS_ASSERT_TRUE(discovererNode.stop().success);
}

LOGOS_TEST(create_xpr) {
    Libp2pModuleImpl node(discoOptions());
    LOGOS_ASSERT_TRUE(node.start().success);

    std::string hostPortAddr = "127.0.0.1:4001";
    LOGOS_ASSERT_TRUE(node.createXpr({hostPortAddr}, {}, 42).error.find(
        "invalid multiaddress '" + hostPortAddr + "'") != std::string::npos);

    uint64_t startTimestamp = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    auto resDefaults = node.createXpr({}, {}, 0);
    uint64_t endTimestamp = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    LOGOS_ASSERT_TRUE(resDefaults.success);
    auto decoded = node.decodeXpr(resDefaults.value.get<std::string>());
    LOGOS_ASSERT_TRUE(decoded.success);
    LOGOS_ASSERT_EQ(decoded.value["addrs"], nlohmann::json(getPeerInfoPair(node).second));
    LOGOS_ASSERT_GE(decoded.value["seqNo"].get<uint64_t>(), startTimestamp);
    LOGOS_ASSERT_LE(decoded.value["seqNo"].get<uint64_t>(), endTimestamp);

    LOGOS_ASSERT_TRUE(node.stop().success);
}

LOGOS_TEST(decode_xpr) {
    Libp2pModuleImpl node(discoOptions());
    LOGOS_ASSERT_TRUE(node.start().success);

    std::string peerId = getPeerInfoPair(node).first;
    std::vector<std::string> addrs = {"/ip4/203.0.113.7/tcp/4001", "/ip4/198.51.100.7/tcp/4002"};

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
    LOGOS_ASSERT_EQ(decoded.value["addrs"], nlohmann::json(addrs));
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

    std::string rawBytes = base64Decode(signedXpr);
    rawBytes[rawBytes.size() / 2] ^= 0xff;
    std::string tampered = base64Encode(
        std::vector<uint8_t>(rawBytes.begin(), rawBytes.end()));
    LOGOS_ASSERT_TRUE(node.decodeXpr(tampered).error.find(
        "EnvelopeInvalidSignature") != std::string::npos);

    LOGOS_ASSERT_TRUE(node.decodeXpr("").error.find(
        "decodeXpr: empty XPR") != std::string::npos);
    LOGOS_ASSERT_TRUE(node.decodeXpr("not base64!").error.find(
        "decodeXpr: invalid base64: base64Decode: length is not a multiple of 4") != std::string::npos);
    LOGOS_ASSERT_TRUE(node.decodeXpr(base64Encode(std::vector<uint8_t>(32, 0))).error.find(
        "failed to decode signed extended peer record") != std::string::npos);

    LOGOS_ASSERT_TRUE(node.stop().success);
}
