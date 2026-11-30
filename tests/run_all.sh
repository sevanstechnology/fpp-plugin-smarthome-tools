#!/bin/bash
# Runs the TP-Link tests and then the WiZ tests.
set -e
cd "$(dirname "$0")"
bash run_tapo_tests.sh
bash wiz/run_tests.sh
bash sh/run_sh_tests.sh
