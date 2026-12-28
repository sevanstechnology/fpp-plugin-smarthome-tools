#pragma once

// TP-Link Kasa and Tapo: legacy Kasa (UDP/TCP 9999), KLAP devices (Tapo,
// newer Kasa) and TPAP devices (TP-Link's newest login, e.g. the KP125M).
// Discovery is the About page's PHP discovery ported to C++:
// XOR get_sysinfo on UDP 9999, the TDP probe on 20002/20004, and a KLAP login
// to read the names TDP replies leave out. Control reuses the existing device
// classes (TPLinkSwitch, KasaKLAPSwitch ...).

#include "../core/TapoClient.h"
#include "../sh/Driver.h"

namespace sh {

class KasaDriver : public Driver {
public:
    struct Ports {
        uint16_t legacy = 9999;
        uint16_t tdp = 20002;
        uint16_t tdpAlt = 20004;
    };
    explicit KasaDriver(tplink::tapo::Credentials credentials) : m_credentials(std::move(credentials)) {}
    KasaDriver(tplink::tapo::Credentials credentials, Ports ports)
        : m_credentials(std::move(credentials)), m_ports(ports) {}

    std::string brand() const override { return "tplink"; }
    std::string label() const override { return "TP-Link Kasa / Tapo"; }
    std::vector<Found> discover(DiscoverContext const& ctx) override;
    std::unique_ptr<Endpoint> open(DeviceRecord const& d) override;

    // Fills in names and outlets of KLAP devices by logging in (KLAP over
    // HTTP on `httpPort`, 80 for real devices).
    void lookupNames(std::vector<Found>& found, std::atomic<bool> const* cancel = nullptr);

    void setCredentials(tplink::tapo::Credentials c) { m_credentials = std::move(c); }
    tplink::tapo::Credentials const& credentials() const { return m_credentials; }

    // The XOR "encryption" legacy Kasa devices use.
    static std::string xorEncrypt(std::string const& plain);
    static std::string xorDecrypt(std::string const& cipher);
    // The TDP discovery probe python-kasa sends (header + RSA public key).
    static std::string tdpProbe();

private:
    tplink::tapo::Credentials m_credentials;
    Ports m_ports;
};

// The plugin's Govee and Tasmota support until their own drivers replace
// them: wraps the existing GoveeLight / TasmotaLight / TasmotaSwitch classes.
class LegacyGoveeTasmota : public Driver {
public:
    explicit LegacyGoveeTasmota(std::string brand) : m_brand(std::move(brand)) {}
    std::string brand() const override { return m_brand; }
    std::string label() const override { return m_brand == "govee" ? "Govee" : "Tasmota"; }
    std::vector<Found> discover(DiscoverContext const&) override { return {}; }
    std::unique_ptr<Endpoint> open(DeviceRecord const& d) override;

private:
    std::string m_brand;
};

}  // namespace sh
