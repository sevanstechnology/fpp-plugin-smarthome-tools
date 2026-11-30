#include "NewDrivers.h"

namespace sh {

void addNewDrivers(std::map<std::string, std::unique_ptr<Driver>>& drivers) {
    drivers["govee"] = std::make_unique<GoveeDriver>();
    drivers["lifx"] = std::make_unique<LifxDriver>();
    drivers["twinkly"] = std::make_unique<TwinklyDriver>();
    drivers["shelly"] = std::make_unique<ShellyDriver>();
    drivers["tasmota"] = std::make_unique<TasmotaDriver>();
    drivers["yeelight"] = std::make_unique<YeelightDriver>();
    drivers["hue"] = std::make_unique<HueDriver>();
    drivers["wled"] = std::make_unique<WledDriver>();
}

}  // namespace sh
