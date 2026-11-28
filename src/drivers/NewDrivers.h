#pragma once

// The brands added in Smart Home Tools v2 (Govee, LIFX, Twinkly, Shelly,
// Tasmota, Yeelight). The plugin calls addNewDrivers() once at start.

#include "../sh/Driver.h"

#include <map>
#include <memory>
#include <string>

namespace sh {

void addNewDrivers(std::map<std::string, std::unique_ptr<Driver>>& drivers);

}  // namespace sh
