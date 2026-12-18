#include "plugin.h"

using json = nlohmann::json;

StdLogosResult Libp2pModuleImpl::discoStart() {
    return callSync("Failed to start discovery", [&](LibP2PCtx* ctx, SyncPromise* p) {
        return libp2p_ctx_service_disco_start(ctx, &Libp2pModuleImpl::cbBool, p);
    });
}

StdLogosResult Libp2pModuleImpl::discoStop() {
    return callSync("Failed to stop discovery", [&](LibP2PCtx* ctx, SyncPromise* p) {
        return libp2p_ctx_service_disco_stop(ctx, &Libp2pModuleImpl::cbBool, p);
    });
}

/// A non-empty `advertisement` is the base64 signed XPR createXpr returns, and it
/// is published verbatim, so a service reachable on another switch is advertised
/// with that switch's peer id and addresses. libp2p rejects one that fails to
/// decode, exceeds the record size limit, or omits `serviceId`.
StdLogosResult Libp2pModuleImpl::discoStartAdvertising(
    const std::string& serviceId,
    const std::string& serviceData,
    const std::string& advertisement)
{
    std::string advertBytes;
    if (!advertisement.empty()) {
        try {
            advertBytes = base64Decode(advertisement);
        } catch (const std::invalid_argument& e) {
            return {false, {},
                    std::string("discoStartAdvertising: invalid base64: ") + e.what()};
        }
    }

    return callSync("Failed to start advertising", [&](LibP2PCtx* ctx, SyncPromise* p) {
        StartAdvertisingRequest req{};
        req.serviceId = nimffiStr(serviceId);
        req.serviceData = nimffiBytes(serviceData);
        req.advertisement = nimffiBytes(advertBytes);
        return libp2p_ctx_service_disco_start_advertising(ctx, &req,
                                                          &Libp2pModuleImpl::cbBool, p);
    });
}

StdLogosResult Libp2pModuleImpl::discoStartAdvertising(
    const std::string& serviceId,
    const std::string& advertisement)
{
    return discoStartAdvertising(serviceId, "", advertisement);
}

StdLogosResult Libp2pModuleImpl::discoStopAdvertising(const std::string& serviceId) {
    return callSync("Failed to stop advertising", [&](LibP2PCtx* ctx, SyncPromise* p) {
        return libp2p_ctx_service_disco_stop_advertising(ctx, nimffiStr(serviceId),
                                                         &Libp2pModuleImpl::cbBool, p);
    });
}

/// Returns false when an interest in `serviceId` is already registered.
StdLogosResult Libp2pModuleImpl::discoRegisterInterest(const std::string& serviceId) {
    return callSyncWith("Failed to register interest",
        [&](LibP2PCtx* ctx, SyncPromise* p) {
            return libp2p_ctx_service_disco_register_interest(ctx, nimffiStr(serviceId),
                                                              &Libp2pModuleImpl::cbBool, p);
        },
        [](const SyncResult& r) { return jsonResult(r, false); });
}

StdLogosResult Libp2pModuleImpl::discoUnregisterInterest(const std::string& serviceId) {
    return callSync("Failed to unregister interest", [&](LibP2PCtx* ctx, SyncPromise* p) {
        return libp2p_ctx_service_disco_unregister_interest(ctx, nimffiStr(serviceId),
                                                            &Libp2pModuleImpl::cbBool, p);
    });
}

/// Returns an array of base64 signed XPRs, the form discoStartAdvertising takes.
/// When `timeoutMs` passes, the lookup returns the ads found so far.
StdLogosResult Libp2pModuleImpl::discoLookup(
    const std::string& serviceId,
    const std::string& serviceData,
    int64_t timeoutMs)
{
    const int64_t limitMs = nimTimeoutFor(timeoutMs);
    return callSyncWith("Failed to lookup",
        [&](LibP2PCtx* ctx, SyncPromise* p) {
            LookupRequest req{};
            req.serviceId = nimffiStr(serviceId);
            req.serviceData = nimffiBytes(serviceData);
            req.timeoutMs = limitMs;
            return libp2p_ctx_service_disco_lookup(ctx, &req, &Libp2pModuleImpl::cbAdvertisements, p);
        },
        [](const SyncResult& r) { return jsonResult(r, json::array()); },
        awaitTimeoutFor(limitMs));
}

StdLogosResult Libp2pModuleImpl::discoLookup(
    const std::string& serviceId,
    const std::string& serviceData)
{
    return discoLookup(serviceId, serviceData, 0);
}

StdLogosResult Libp2pModuleImpl::discoLookup(const std::string& serviceId) {
    return discoLookup(serviceId, "");
}

/// Returns an array of `{peerId, seqNo, addrs, services}` objects. Random-walk
/// records are unsigned, so they cannot be passed to discoStartAdvertising.
StdLogosResult Libp2pModuleImpl::discoRandomLookup() {
    return callSyncWith("Failed to random lookup",
        [&](LibP2PCtx* ctx, SyncPromise* p) {
            return libp2p_ctx_service_disco_random_lookup(ctx, &Libp2pModuleImpl::cbRecords, p);
        },
        [](const SyncResult& r) { return jsonResult(r, json::array()); });
}

/// Builds and signs the node's own Extended Peer Record, returning the signed
/// protobuf bytes as base64. Empty `addrs` uses the listen addresses; `seqNo` 0 uses now.
/// `services` maps a service id to its advertised payload, which is arbitrary
/// bytes: it is carried as `bstr` and reaches the record byte for byte, with no
/// UTF-8 round-trip in between.
StdLogosResult Libp2pModuleImpl::createXpr(
    const std::vector<std::string>& addrs,
    const std::map<std::string, std::vector<uint8_t>>& services,
    uint64_t seqNo)
{
    return callSyncWith("Failed to create XPR",
        [&](LibP2PCtx* ctx, SyncPromise* p) {
            auto addrsFfi = toNimFfiStrs(addrs);

            std::vector<ServiceInfoEntry> serviceEntries;
            serviceEntries.reserve(services.size());
            for (const auto& [id, data] : services) {
                ServiceInfoEntry entry{};
                entry.id = nimffiStr(id);
                entry.data = nimffiBytes(data);
                serviceEntries.push_back(entry);
            }

            CreateXprRequest req{};
            req.addrs = LibP2PSeq_Str{addrsFfi.data(), addrsFfi.size()};
            req.services = LibP2PSeq_ServiceInfoEntry{serviceEntries.data(), serviceEntries.size()};
            req.seqNo = seqNo;
            return libp2p_ctx_create_xpr(ctx, &req, &Libp2pModuleImpl::cbBytes, p);
        },
        bufferToResult);
}

/// Verifies a signed XPR's signature and returns the decoded record (peerId,
/// seqNo, addrs, services). `xpr` is the base64 string produced by createXpr and
/// is decoded back to the signed protobuf bytes here, so createXpr's output can
/// be passed straight in. A bad signature or malformed payload yields a failed
/// result. `services` comes back as `[{id, data}]` with each `data` base64-encoded,
/// since it is arbitrary bytes that may not be valid UTF-8 and this result is untyped JSON.
/// Feeding it back into createXpr means rebuilding the map and base64-decoding.
StdLogosResult Libp2pModuleImpl::decodeXpr(const std::string& xpr) {
    if (xpr.empty()) return {false, {}, "decodeXpr: empty XPR"};

    std::string bytes;
    try {
        bytes = base64Decode(xpr);
    } catch (const std::invalid_argument& e) {
        return {false, {}, std::string("decodeXpr: invalid base64: ") + e.what()};
    }

    DecodeXprRequest req{};
    req.encoded = nimffiBytes(bytes);

    return callStaticWith("Failed to decode XPR",
        [&](SyncPromise* p) {
            return libp2p_static_decode_xpr(&req, &Libp2pModuleImpl::cbRecord, p);
        },
        [](const SyncResult& r) -> StdLogosResult {
            if (!r.data.is_object()) {
                return {false, {}, "decodeXpr: no record decoded"};
            }
            return {true, r.data, ""};
        });
}
