#!/bin/bash

# 读取模块配置

OVERLAYS=""
CONFIGS="prj.conf"

# axidma 模块
CONFIGS="${CONFIGS};modules/axidma/axidma.conf"
OVERLAYS="${OVERLAYS:+${OVERLAYS};}modules/axidma/axidma.overlay"

# ota 模块
CONFIGS="${CONFIGS};modules/ota/ota.conf"
OVERLAYS="${OVERLAYS:+${OVERLAYS};}modules/ota/ota.overlay"

# sensor 模块
#CONFIGS="${CONFIGS};modules/sensor/sensor.conf"
#OVERLAYS="${OVERLAYS};modules/sensor/sensor.overlay"

# led  模块
#OVERLAYS="${OVERLAYS};modules/led/led.overlay"
#CONFIGS="${CONFIGS};modules/led/led.conf"

# cdc_acm 模块
#OVERLAYS="${OVERLAYS};modules/cdc_acm/cdc_acm.overlay"
#CONFIGS="${CONFIGS};modules/cdc_acm/cdc_acm.conf"

# pwm led模块
#OVERLAYS="${OVERLAYS};modules/pwm/pwm.overlay"
#CONFIGS="${CONFIGS};modules/pwm/pwm.conf"

#spi_flash 模块
CONFIGS="${CONFIGS};modules/spi_flash/spi_flash.conf"
OVERLAYS="${OVERLAYS:+${OVERLAYS};}modules/spi_flash/spi_flash.overlay"

# i2c_eeprom 模块
#OVERLAYS="${OVERLAYS};modules/eeprom/eeprom.overlay"
#CONFIGS="${CONFIGS};modules/eeprom/eeprom.conf"

# adc 模块
#OVERLAYS="${OVERLAYS};modules/adc/adc.overlay"
#CONFIGS="${CONFIGS};modules/adc/adc.conf"

#dac 模块
#OVERLAYS="${OVERLAYS};modules/dac/dac.overlay"
#CONFIGS="${CONFIGS};modules/dac/dac.conf"

#net 模块
CONFIGS="${CONFIGS};modules/net/net.conf"
OVERLAYS="${OVERLAYS:+${OVERLAYS};}modules/net/net.overlay"

# uart1 模块
CONFIGS="${CONFIGS};modules/uart1/uart1.conf"
OVERLAYS="${OVERLAYS:+${OVERLAYS};}modules/uart1/uart1.overlay"

# emmc 模块 (ext4/ext2 filesystem + shell)
CONFIGS="${CONFIGS};modules/emmc/emmc.conf"
OVERLAYS="${OVERLAYS:+${OVERLAYS};}modules/emmc/emmc.overlay"

#OVERLAYS=${OVERLAYS#;}

echo "=== Build Configuration ==="
echo "Overlays: ${OVERLAYS}"
echo "Configs: ${CONFIGS}"
echo "=========================="

west build -b zynqmp_apu/zynqmp_apu/smp --sysbuild -p always -- \
  -DDTC_OVERLAY_FILE="${OVERLAYS}" \
  -DCONF_FILE="${CONFIGS}"
