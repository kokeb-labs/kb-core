# kb image demo: written by kb resolve from kb-image.yml (schema 2); do not edit.
# kb-core 0.1.0-rc.4 at aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa, board bsp-demo/demo.
set(KB_FIRMWARE_DIR "${CMAKE_CURRENT_LIST_DIR}/../..")
set(KB_BOARD_BSP "bsp-demo")
set(KB_BOARD_VARIANT "demo")
set(KB_RTOS "THREADX")
set(KB_CONFIG_COMPRESSOR_DRIVE "runtime-detect")
set(KB_CONFIG_SHIP "OFF")
set(KB_ENABLE_PCAL9555 ON)
set(KB_DRIVER_PCAL9555_DIR "${KB_FIRMWARE_DIR}/kb-core/components/drivers/driver-pcal9555")
set(KB_ENABLE_TMC9660 ON)
set(KB_DRIVER_TMC9660_DIR "${KB_FIRMWARE_DIR}/kb-core/components/drivers/driver-tmc9660")
