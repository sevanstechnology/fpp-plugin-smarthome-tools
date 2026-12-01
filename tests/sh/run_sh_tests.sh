#!/bin/bash
# Builds the Smart Home core tests and runs them against the fake devices.
# The Kasa device classes log through FPP, so this builds against an FPP tree
# (/opt/fpp/src, as in the falconchristmas/fpp Docker image).
set -e
cd "$(dirname "$0")"
PYTHON=${PYTHON:-python3}
FPP=${FPP:-/opt/fpp/src}
S=../../src

c++ -std=gnu++23 -O1 -w -o sh_tests sh_tests.cpp \
    $S/sh/Sender.cpp $S/sh/Device.cpp $S/sh/Net.cpp $S/sh/Registry.cpp $S/sh/Live.cpp \
    $S/drivers/KasaDriver.cpp $S/drivers/WizDriver.cpp \
    $S/wiz/WizProtocol.cpp $S/wiz/WizSocket.cpp \
    $S/TPLinkItem.cpp $S/TPLinkLight.cpp $S/TPLinkSwitch.cpp $S/BaseItem.cpp $S/BaseSwitch.cpp $S/BaseLight.cpp \
    $S/GoveeLight.cpp $S/TasmotaLight.cpp $S/TasmotaSwitch.cpp $S/KasaKLAPItem.cpp $S/KasaKLAPLight.cpp \
    $S/KasaKLAPSwitch.cpp $S/core/KasaProtocol.cpp $S/core/KasaSocket.cpp $S/core/MiniJson.cpp \
    $S/core/RelaySender.cpp $S/core/Klap.cpp $S/core/TapoClient.cpp $S/core/Tpap.cpp \
    -I$FPP -I/usr/include/jsoncpp -L$FPP -lfpp -ljsoncpp -lcrypto -lcurl -lpthread -Wl,-rpath,$FPP

./sh_tests

"$PYTHON" ../fake_discovery.py 19999 20012 20013 18081 &
P1=$!
"$PYTHON" ../fake_tapo.py 18080 &
P2=$!
"$PYTHON" ../wiz/fake_wiz.py 38999 127.0.0.1:ESP01_SHRGB1C_31:a8bb50000001 127.0.0.2:ESP10_SOCKET_06:a8bb50000002 &
P3=$!
trap 'kill $P1 $P2 $P3 2>/dev/null' EXIT
sleep 1

./sh_tests 19999 20012 18080 38999 20013 18081

# The v2 brand drivers against their fakes.
c++ -std=gnu++23 -O1 -w -o drivers_tests drivers_tests.cpp \
    $S/sh/Device.cpp $S/sh/Net.cpp $S/drivers/GoveeDriver.cpp $S/drivers/LifxDriver.cpp $S/drivers/TwinklyDriver.cpp \
    $S/drivers/HttpDrivers.cpp $S/drivers/YeelightDriver.cpp $S/drivers/HueDriver.cpp $S/drivers/WledDriver.cpp $S/core/Klap.cpp \
    -I/usr/include/jsoncpp -ljsoncpp -lcrypto -lpthread
"$PYTHON" ../fakes/fake_brands.py &
P4=$!
trap 'kill $P1 $P2 $P3 $P4 2>/dev/null' EXIT
sleep 1
./drivers_tests
