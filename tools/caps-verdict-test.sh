#!/bin/bash
# Host test of tools/caps-verdict.py (device capability profile -> lagfx support verdict). No device, no Vulkan.
cd "$(dirname "$0")/.." && python3 -I tests/py/test_caps_verdict.py && echo "CAPS VERDICT TEST OK" || { echo "CAPS VERDICT TEST FAILED"; exit 1; }
