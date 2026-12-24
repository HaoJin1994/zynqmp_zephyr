# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.28.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(hello_world)

target_sources(app PRIVATE 
    src/main.c
    src/mmu_config.c
    #src/flash_rw.c
    #src/sha256.c
)

if(CONFIG_MODULE_NET)
target_sources(app PRIVATE
    src/shell_net_cmd.c
)
endif()
if(CONFIG_MODULE_AXIDMA)
target_sources(app PRIVATE
    src/shell_axidma_cmd.c
)
endif()
if(CONFIG_MODULE_SENSOR)
target_sources(app PRIVATE 
    src/shell_sensor_cmd.c
)
endif()
if(CONFIG_MODULE_PWM)
target_sources(app PRIVATE 
    src/shell_pwm_led_cmd.c
)
endif()
if(CONFIG_MODULE_LED)
target_sources(app PRIVATE 
    src/shell_led_cmd.c
)
endif()
if(CONFIG_MODULE_UART1)
target_sources(app PRIVATE
    src/shell_uart1_cmd.c
)
endif()
if(CONFIG_MODULE_EMMC)
target_sources(app PRIVATE
    src/emmc_shell_cmd.c
)
endif()
if(CONFIG_MODULE_SPI_FLASH)
target_sources(app PRIVATE
    src/shell_littlefs_cmd.c
)
endif()

target_include_directories(app PRIVATE
    include
)
