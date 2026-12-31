// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstdint>
#include <string>

namespace nfsmw::net {

// Placeholder interface only. The original game's LAN lobby
// (server.dll/server.cfg) is out of scope until multiplayer is
// scoped separately.
class INetworkSession {
   public:
    virtual ~INetworkSession() = default;
    virtual bool connect(const std::string& host, std::uint16_t port) = 0;
    virtual void disconnect() = 0;
    virtual bool connected() const = 0;
};

} // namespace nfsmw::net
