#!/bin/bash
set -e

BASEDIR=$(dirname $0)
cd $BASEDIR
cd ..

# jsoncpp's headers ship with FPP; install them if this image lacks them.
if [ ! -f /usr/include/jsoncpp/json/json.h ] && [ ! -f /usr/include/json/json.h ]; then
    apt-get update
    apt-get install -y libjsoncpp-dev
fi

make
