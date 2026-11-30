#pragma once

// WiZ bulbs, strips and plugs (UDP 38899). Uses the protocol code in src/wiz.

#include "../sh/Driver.h"

namespace sh {

class WizDriver : public Driver {
public:
    // `port` is 38899 except in tests.
    explicit WizDriver(uint16_t port = 38899) : m_port(port) {}
    std::string brand() const override { return "wiz"; }
    std::string label() const override { return "WiZ"; }
    std::vector<Found> discover(DiscoverContext const& ctx) override;
    std::unique_ptr<Endpoint> open(DeviceRecord const& d) override;

private:
    uint16_t m_port;
};

}  // namespace sh
