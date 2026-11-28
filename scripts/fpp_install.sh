#!/bin/bash
set -e

BASEDIR=$(dirname $0)
cd $BASEDIR
cd ..

# Tapo devices are spoken to natively (KLAP over HTTP), which needs OpenSSL's
# libcrypto; the WiZ code uses jsoncpp. FPP images ship both sets of headers;
# install them if this one does not.
NEED=""
[ -f /usr/include/openssl/evp.h ] || NEED="$NEED libssl-dev"
[ -f /usr/include/jsoncpp/json/json.h ] || [ -f /usr/include/json/json.h ] || NEED="$NEED libjsoncpp-dev"
if [ -n "$NEED" ]; then
    apt-get update
    apt-get install -y $NEED
fi

make

# Earlier versions of the TP-Link plugin drove Tapo devices through python-kasa in a venv here.
rm -rf env
