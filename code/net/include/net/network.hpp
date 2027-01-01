// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstdint>
#include <string>

namespace nfsmw::net {

// Interface only; no transport implementation yet. The original
// game's LAN lobby (server.dll/server.cfg) is out of scope.
class INetworkSession {
   public:
    virtual ~INetworkSession() = default;
    virtual bool connect(const std::string& host, std::uint16_t port) = 0;
    virtual void disconnect() = 0;
    virtual bool connected() const = 0;
};

}  // namespace nfsmw::net
