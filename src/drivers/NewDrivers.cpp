#include "NewDrivers.h"

#include "KasaDriver.h"

namespace sh {

void addNewDrivers(std::map<std::string, std::unique_ptr<Driver>>& drivers) {
    drivers["govee"] = std::make_unique<LegacyGoveeTasmota>("govee");
    drivers["tasmota"] = std::make_unique<LegacyGoveeTasmota>("tasmota");
}

}  // namespace sh
