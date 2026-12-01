#!/bin/bash
set -e
PI=gamze@10.42.0.74
BIN=~/stm32-freertos-motor-monitor/firmware/stm32-freertos-motor-monitor/Debug/stm32-freertos-motor-monitor.bin
CLIENT=~/stm32-uds-bootloader-fix/host/update_client.py

# Pi'de can0 kapaliysa baslamadan uyar
ssh "$PI" "ip link show can0 | grep -q 'state UP'" || { echo "HATA: Pi'de can0 kapali. Kapatip yeniden ac: sudo ip link set can0 down && sudo ip link set can0 up type can bitrate 500000 restart-ms 100"; exit 1; }

# Guncelleme betigini ve yazilimi Pi'ye kopyala, sonra guncellemeyi baslat
scp "$CLIENT" "$PI":~/update_client.py
scp "$BIN" "$PI":~/safety_ecu.bin
ssh "$PI" "python3 ~/update_client.py ~/safety_ecu.bin"
