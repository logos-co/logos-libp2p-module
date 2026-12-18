#include "plugin.h"

using json = nlohmann::json;

StdLogosResult Libp2pModuleImpl::peerstoreGetPeers() {
    return callSyncWith("Failed to get peers",
        [&](LibP2PCtx* ctx, SyncPromise* p) {
            return libp2p_ctx_peerstore_get_peers(ctx, &Libp2pModuleImpl::cbPeers, p);
        },
        [](const SyncResult& r) { return jsonResult(r, json::array()); });
}

StdLogosResult Libp2pModuleImpl::peerstoreGetPeerInfo(const std::string& peerId) {
    return callSyncWith("Failed to get peer info",
        [&](LibP2PCtx* ctx, SyncPromise* p) {
            return libp2p_ctx_peerstore_get_peer_info(ctx, nimffiStr(peerId),
                                                      &Libp2pModuleImpl::cbPeerStoreEntry, p);
        },
        [](const SyncResult& r) { return jsonResult(r, json::object()); });
}

StdLogosResult Libp2pModuleImpl::peerstoreAddPeer(
    const std::string& peerId,
    const std::vector<std::string>& addrs,
    const std::vector<std::string>& protos)
{
    return callSync("Failed to add peer", [&](LibP2PCtx* ctx, SyncPromise* p) {
        auto addrsFfi = toNimFfiStrs(addrs);
        auto protosFfi = toNimFfiStrs(protos);

        AddPeerRequest req{};
        req.peerId = nimffiStr(peerId);
        req.addrs = LibP2PSeq_Str{addrsFfi.data(), addrsFfi.size()};
        req.protocols = LibP2PSeq_Str{protosFfi.data(), protosFfi.size()};

        return libp2p_ctx_peerstore_add_peer(ctx, &req, &Libp2pModuleImpl::cbBool, p);
    });
}

StdLogosResult Libp2pModuleImpl::peerstoreSetPeerAddresses(
    const std::string& peerId,
    const std::vector<std::string>& addrs)
{
    return callSync("Failed to set peer addresses", [&](LibP2PCtx* ctx, SyncPromise* p) {
        auto addrsFfi = toNimFfiStrs(addrs);

        SetAddressesRequest req{};
        req.peerId = nimffiStr(peerId);
        req.addrs = LibP2PSeq_Str{addrsFfi.data(), addrsFfi.size()};

        return libp2p_ctx_peerstore_set_peer_addresses(ctx, &req, &Libp2pModuleImpl::cbBool, p);
    });
}

StdLogosResult Libp2pModuleImpl::peerstoreSetPeerProtocols(
    const std::string& peerId,
    const std::vector<std::string>& protos)
{
    return callSync("Failed to set peer protocols", [&](LibP2PCtx* ctx, SyncPromise* p) {
        auto protosFfi = toNimFfiStrs(protos);

        SetProtocolsRequest req{};
        req.peerId = nimffiStr(peerId);
        req.protocols = LibP2PSeq_Str{protosFfi.data(), protosFfi.size()};

        return libp2p_ctx_peerstore_set_peer_protocols(ctx, &req, &Libp2pModuleImpl::cbBool, p);
    });
}

StdLogosResult Libp2pModuleImpl::peerstoreDeletePeer(const std::string& peerId) {
    return callSync("Failed to delete peer", [&](LibP2PCtx* ctx, SyncPromise* p) {
        return libp2p_ctx_peerstore_delete_peer(ctx, nimffiStr(peerId),
                                                &Libp2pModuleImpl::cbBool, p);
    });
}
