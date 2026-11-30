#pragma once

// plugin.smarthome.json: every device, the channel block each sequence-owned
// device gets, groups, and the plugin's settings. Not thread safe by itself;
// the plugin guards it with one mutex.
//
// {
//   "version": 2,
//   "channelBase": 10661,          first channel the allocator may hand out
//   "scanRanges": "10.10.13.0/24", remembered for discovery
//   "devices": [ DeviceRecord... ]
// }

#include "Device.h"

#include <string>
#include <vector>

namespace sh {

class Registry {
public:
    std::vector<DeviceRecord> devices;
    unsigned channelBase = 0;   // 0 = not chosen yet
    std::string scanRanges;
    // Pairings and other per-brand secrets, e.g. {"hue": {"AA:BB:..": "username"}}.
    Json::Value secrets{ Json::objectValue };

    bool load(std::string const& path);
    bool save(std::string const& path) const;   // writes a temp file and renames it
    Json::Value toJson() const;
    void fromJson(Json::Value const& v);

    // Builds the registry from the two files the separate TP-Link and WiZ
    // plugins used. Entries with a start channel stay sequence-owned on that
    // channel; the rest become External. Returns how many were taken over.
    int migrate(std::string const& tplinkJsonPath, std::string const& wizJsonPath);

    DeviceRecord* find(std::string const& id);
    DeviceRecord const* find(std::string const& id) const;
    // Adds or replaces by id. Returns the stored record.
    DeviceRecord& upsert(DeviceRecord d);
    bool remove(std::string const& id);

    // Gives every Sequence device without a channel block one, first fit at
    // or after channelBase. Existing blocks never move. Returns how many got
    // channels; false in `ok` if channelBase is 0 (nothing allocated).
    int allocate(bool* ok = nullptr);
    // Ids of devices whose blocks overlap another's.
    std::vector<std::string> overlaps() const;
    // One past the highest channel in use (or channelBase when none).
    unsigned endChannel() const;
};

}  // namespace sh
