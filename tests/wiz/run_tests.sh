#!/bin/bash
# Builds the core tests and runs them, and the PHP discovery tests, against
# fake_wiz.py on 127.0.0.1/127.0.0.2. Needs a C++17 compiler, jsoncpp
# (libjsoncpp-dev) and python3; the PHP tests also need php-cli.
set -e
cd "$(dirname "$0")"
PYTHON=${PYTHON:-python3}
PORT=${PORT:-38999}

JSON_FLAGS=$(pkg-config --cflags --libs jsoncpp 2>/dev/null || echo "-I/usr/include/jsoncpp -ljsoncpp")
c++ -std=c++17 -Wall -Wextra -O1 -o wiz_tests wiz_tests.cpp \
    ../../src/wiz/WizProtocol.cpp ../../src/wiz/WizSocket.cpp ../../src/wiz/WizSender.cpp ../../src/wiz/WizDevice.cpp \
    $JSON_FLAGS -lpthread

./wiz_tests

"$PYTHON" fake_wiz.py "$PORT" 127.0.0.1:ESP01_SHRGB1C_31:a8bb50000001 127.0.0.2:ESP10_SOCKET_06:a8bb50000002 &
SERVER=$!
trap 'kill $SERVER 2>/dev/null' EXIT
sleep 0.5

./wiz_tests "$PORT"

if command -v php >/dev/null; then
    php test_discovery.php "$PORT"
fi
