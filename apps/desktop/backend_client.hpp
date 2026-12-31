#pragma once

#include <rpc_client.hpp>

// Desktop-facing transport adapter. Business rules and storage stay in the
// separate backend process; transport and process ownership use the shared client.
class BackendClient final : public RpcClient {
public:
    explicit BackendClient(QObject *parent = nullptr) : RpcClient(parent) {}
    bool start(const QString &dataDirectory = {}) { return startOwned(dataDirectory); }
};
