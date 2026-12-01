#!/bin/bash
# Laptop'tan calistir: HIL test setini Pi'ye kopyalar ve orada pytest ile calistirir.
# Once deploy.sh calistirilmis olmali (Pi'de ~/update_client.py ve ~/safety_ecu.bin olsun).
set -e
PI=gamze@10.42.0.74
HERE="$(cd "$(dirname "$0")" && pwd)"

ssh "$PI" "ip link show can0 | grep -q 'state UP'" || { echo "HATA: Pi'de can0 kapali. Kapatip yeniden ac: sudo ip link set can0 down && sudo ip link set can0 up type can bitrate 500000 restart-ms 100"; exit 1; }

scp -q -r "$HERE/hil" "$PI":~/
ssh "$PI" "cd ~/hil && python3 -m pytest -v -s -p no:cacheprovider"
