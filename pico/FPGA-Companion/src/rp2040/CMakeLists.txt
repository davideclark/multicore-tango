#
# CMakeLists.txt - FPGA Companion for rp2040
#
#
# to build for waveshare rp2040-zero do
#  cmake -DBOARD=WS2040ZERO ..
# to build for Pico2 or Pico2-W do
#  cmake -DBOARD=PICO2 ..
#
# You might need to delete CMakeCache.txt when changing the BOARD

cmake_minimum_required(VERSION 3.13)

set(PROJECT fpga_companion)

message(" __  __ _ ____ _____ _")
message(" |  \\/  (_) ___|_   _| | ___")
message(" | |\\/| | \\___ \\ | | | |/ o_)")
message(" |_|  |_|_|____/ |_| |_|\\___|")
message(" http://github.com/MiSTle-Dev")

message("==============================")
message("      Board is ${BOARD}")
message("==============================")

# workaround for VS Code extension for Raspberry Pi Pico development
set(PICO_BOARD pico_w CACHE STRING "Board type")

# The BOARD option selects which board to build for
# Regular Pico (W) by default
set(BOARD PICO CACHE STRING "Board type. Can be PICO, PICO2, WS2040ZERO, SH20KLITE, DEV20K, MSP20K, MSP2_20K, DEV25K")

set(BOARDS PICO PICO2 WS2040ZERO SH20KLITE DEV20K MSP20K MSP2_20K DEV25K)
if( NOT BOARD IN_LIST BOARDS)
    message(FATAL_ERROR "BOARD must be one of ${BOARDS}")
endif()

# This will also work for the the Pico-W and the regular Pico. The
# firmware detects it and acts accordingly
set(PICO2BOARDS PICO2 DEV25K MSP2_20K)
if( BOARD IN_LIST PICO2BOARDS)
   message("Building for RP2350")
   set(PICO_BOARD pico2_w)
   set(TARGET rp2350)
else()
   message("Building for RP2040")
   set(PICO_BOARD pico_w)
   set(TARGET rp2040)
endif()

# Pull in SDK (must be before project)
include(./pico_sdk_import.cmake)

project(${PROJECT} C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

if (PICO_SDK_VERSION_STRING VERSION_LESS "2.2.0")
    message(FATAL_ERROR "Raspberry Pi Pico SDK version 2.2.0 (or later) required. Your version is ${PICO_SDK_VERSION_STRING}")
endif()

pico_sdk_init()

# Pull in FreeRTOS
include(./FreeRTOS_Kernel_import.cmake)

# u8g2
file(GLOB U8G2_SRC ../u8g2/csrc/*.c)
add_library(u8g2 ${U8G2_SRC})

add_executable(${PROJECT}
	../main.c
	mcu_hw.c
	bluetooth.c
	ble_link.c
	sysname.c
	../sysctrl.c
	../hidparser.c
	../hid.c
	../sdc.c
	../osd_u8g2.c
	../menu.c
	../inifile.c
	../at_wifi.c
	../puff.c
	../fatfs/source/ff.c
	../fatfs/source/ffunicode.c
	../u8g2/sys/bitmap/common/u8x8_d_bitmap.c
	../tusb_xinput/xinput_host.c
	../tusb_asix/asix_host.c
	../config.c
	../freertos_callbacks.c
	../xml.c
	../ps2helper.c
	../ftpd.c
	../telnetd.c
	../wifi_ctl.c
	../disks.c
	../padmap.c
	../favs.c
	../lib.c
	../whdlaunch.c
	hangwatch.c
	../hidkeys.c
)

family_add_pico_pio_usb(${PROJECT})

# git revision + build time for the telnet 'version' command, refreshed every build
find_package(Git QUIET)
add_custom_target(fw_version
    COMMAND ${CMAKE_COMMAND} -DGIT=${GIT_EXECUTABLE} -DOUT=${CMAKE_CURRENT_BINARY_DIR}/fw_version.h
            -P ${CMAKE_CURRENT_LIST_DIR}/fw_version.cmake
    BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/fw_version.h
    WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR})
add_dependencies(${PROJECT} fw_version)

target_compile_definitions(${PROJECT} PRIVATE
        PICO_FLASH_ASSUME_CORE1_SAFE=1
        PIO_USB_DP_PIN_DEFAULT=2
        PICO_DEFAULT_PIO_USB_DP_PIN=2
	# CFG_TUSB_DEBUG=2
)

if(${BOARD} STREQUAL PICO)
   add_compile_definitions(${PROJECT} PRIVATE MISTLE_BOARD=0 ENABLE_WIFI ENABLE_BLUETOOTH ENABLE_PPP_SERVER)
   target_sources(${PROJECT} PRIVATE ppp_port.c)
   add_custom_command(TARGET ${PROJECT} POST_BUILD COMMAND ${CMAKE_COMMAND} -E cmake_echo_color --cyan "Firmware has been built for Raspberry Pi Pico or Pico-W.")
elseif(${BOARD} STREQUAL PICO2)
   add_compile_definitions(${PROJECT} PRIVATE MISTLE_BOARD=1 ENABLE_WIFI ENABLE_BLUETOOTH ENABLE_PPP_SERVER)
   target_sources(${PROJECT} PRIVATE ppp_port.c)
   add_custom_command(TARGET ${PROJECT} POST_BUILD COMMAND ${CMAKE_COMMAND} -E cmake_echo_color --cyan "Firmware has been built for Raspberry Pi Pico2 or Pico2-W.")
elseif(${BOARD} STREQUAL WS2040ZERO)
   add_compile_definitions(${PROJECT} PRIVATE MISTLE_BOARD=2)
   target_sources(${PROJECT} PRIVATE ../jtag.c ../gowin.c usb_jtag.c)
   target_sources(${PROJECT} PRIVATE usb_descriptors.c)
   target_link_libraries(${PROJECT} PRIVATE tinyusb_device)
   add_custom_command(TARGET ${PROJECT} POST_BUILD COMMAND ${CMAKE_COMMAND} -E cmake_echo_color --cyan "Firmware has been built for Waveshare RP2040-Zero.")
elseif(${BOARD} STREQUAL SH20KLITE)
   add_compile_definitions(${PROJECT} PRIVATE MISTLE_BOARD=3)
   add_compile_definitions(${PROJECT} PICO_XOSC_STARTUP_DELAY_MULTIPLIER=64)
   add_custom_command(TARGET ${PROJECT} POST_BUILD COMMAND ${CMAKE_COMMAND} -E cmake_echo_color --cyan "Firmware has been built for MiSTeryShield20k-Lite.")
elseif(${BOARD} STREQUAL DEV20K)
   add_compile_definitions(${PROJECT} PRIVATE MISTLE_BOARD=4)
   add_compile_definitions(${PROJECT} PICO_XOSC_STARTUP_DELAY_MULTIPLIER=64)
   add_custom_command(TARGET ${PROJECT} POST_BUILD COMMAND ${CMAKE_COMMAND} -E cmake_echo_color --cyan "Firmware has been built for MiSTeryDev20k.")
   target_sources(${PROJECT} PRIVATE sdio.c ../jtag.c ../gowin.c usb_jtag.c)
   target_sources(${PROJECT} PRIVATE usb_descriptors.c)
   target_link_libraries(${PROJECT} PRIVATE tinyusb_device)
elseif(${BOARD} STREQUAL MSP20K)
   add_compile_definitions(${PROJECT} PRIVATE MISTLE_BOARD=5 ENABLE_WIFI ENABLE_BLUETOOTH ENABLE_PPP_SERVER)
   target_sources(${PROJECT} PRIVATE ppp_port.c)
   add_custom_command(TARGET ${PROJECT} POST_BUILD COMMAND ${CMAKE_COMMAND} -E cmake_echo_color --cyan "Firmware has been built for MiSTeryShieldPicoTN20k.")
   target_sources(${PROJECT} PRIVATE ../jtag.c ../gowin.c usb_jtag.c)
   target_sources(${PROJECT} PRIVATE usb_descriptors.c)
   target_link_libraries(${PROJECT} PRIVATE tinyusb_device)
elseif(${BOARD} STREQUAL DEV25K)
   add_compile_definitions(${PROJECT} PRIVATE MISTLE_BOARD=6)
   add_custom_command(TARGET ${PROJECT} POST_BUILD COMMAND ${CMAKE_COMMAND} -E cmake_echo_color --cyan "Firmware has been built for GW3A/GW5A Dev25k.")
   target_sources(${PROJECT} PRIVATE sdio.c ../jtag.c ../gowin.c usb_jtag.c)
   target_sources(${PROJECT} PRIVATE usb_descriptors.c)
   target_sources(${PROJECT} PRIVATE ../pio_jtag.c)
   target_link_libraries(${PROJECT} PRIVATE tinyusb_device)
   pico_generate_pio_header(${PROJECT} ${CMAKE_CURRENT_LIST_DIR}/jtag.pio)
elseif(${BOARD} STREQUAL MSP2_20K)
   add_compile_definitions(${PROJECT} PRIVATE MISTLE_BOARD=7 ENABLE_WIFI ENABLE_BLUETOOTH ENABLE_PPP_SERVER)
   target_sources(${PROJECT} PRIVATE ppp_port.c)
   add_custom_command(TARGET ${PROJECT} POST_BUILD COMMAND ${CMAKE_COMMAND} -E cmake_echo_color --cyan "Firmware has been built for MiSTeryShieldPico2_TN20k.")
   target_sources(${PROJECT} PRIVATE ../jtag.c ../gowin.c usb_jtag.c)
   target_sources(${PROJECT} PRIVATE usb_descriptors.c)
   target_sources(${PROJECT} PRIVATE ../pio_jtag.c)
   target_link_libraries(${PROJECT} PRIVATE tinyusb_device)
   pico_generate_pio_header(${PROJECT} ${CMAKE_CURRENT_LIST_DIR}/jtag.pio)
else()
   message(FATAL_ERROR "BOARD must be PICO, PICO2, WS2040ZERO, SH20KLITE, DEV20K, MSP20K, MSP2_20K or DEV25K")
endif()

target_include_directories(${PROJECT} PRIVATE
      ${CMAKE_CURRENT_LIST_DIR}
      ${CMAKE_CURRENT_BINARY_DIR}
      ${CMAKE_CURRENT_LIST_DIR}/../fatfs/source
      ${CMAKE_CURRENT_LIST_DIR}/../u8g2/csrc
      ${CMAKE_CURRENT_LIST_DIR}/../tusb_xinput
      ${CMAKE_CURRENT_LIST_DIR}/../tusb_asix
)

string(APPEND CMAKE_C_FLAGS " -Os -fdata-sections -ffunction-sections -Wno-error=incompatible-pointer-types" )

target_link_libraries(${PROJECT} PRIVATE pico_stdlib pico_multicore)
target_link_libraries(${PROJECT} PRIVATE FreeRTOS-Kernel FreeRTOS-Kernel-Heap4)
target_link_libraries(${PROJECT} PRIVATE hardware_pio hardware_dma hardware_spi hardware_adc)
target_link_libraries(${PROJECT} PRIVATE pico_cyw43_arch_lwip_sys_freertos)
# mDNS (<hostname>.local); only compiled in where lwipopts.h enables LWIP_MDNS_RESPONDER (Pico 2 W)
target_link_libraries(${PROJECT} PRIVATE pico_lwip_mdns)
target_link_libraries(${PROJECT} PRIVATE pico_btstack_cyw43 pico_btstack_classic)
# BLE link to the touchscreen. Off by default so the normal build is unchanged:
#   cmake -DBLE_LINK=ON ...
option(BLE_LINK "BLE peripheral for the touchscreen" OFF)
if(BLE_LINK)
   target_link_libraries(${PROJECT} PRIVATE pico_btstack_ble)
   target_compile_definitions(${PROJECT} PRIVATE ENABLE_BLE_LINK)
   # acorn-tango: the machine choice (its flash store sits next to BTstack's)
   target_sources(${PROJECT} PRIVATE acorn.c rescue.c usbstick.c update.c picohalf.c acorn_keys.c acorn_disks.c)
   target_compile_definitions(${PROJECT} PRIVATE ACORN_TANGO)
   pico_btstack_make_gatt_header(${PROJECT} PRIVATE ${CMAKE_CURRENT_LIST_DIR}/ble_profile.gatt ${PICO_SDK_PATH}/lib/btstack/src/ble/gatt-service)
   # encrypted pairing (LE Secure Connections) with the bundled micro-ecc
   option(BLE_SECURE "LE Secure Connections for the BLE link" OFF)
   if(BLE_SECURE)
      target_compile_definitions(${PROJECT} PRIVATE ENABLE_BLE_SECURE)
      target_sources(${PROJECT} PRIVATE ${PICO_SDK_PATH}/lib/btstack/3rd-party/micro-ecc/uECC.c)
   endif()
endif()
target_link_libraries(${PROJECT} PRIVATE tinyusb_host tinyusb_board u8g2)
target_link_libraries(${PROJECT} PRIVATE pico_lwip_sntp)

# the image's version number: a place for it, tools/build_pico.py fills it in (the chip starts the half with the higher one)
target_compile_definitions(${PROJECT} PRIVATE PICO_CRT0_VERSION_MAJOR=1 PICO_CRT0_VERSION_MINOR=1)
pico_add_extra_outputs(${PROJECT})
pico_enable_stdio_usb(${PROJECT} 0)
pico_enable_stdio_uart(${PROJECT} 1)

add_custom_target(flash
    COMMAND echo "Flashing ${PROJECT} ..."
    COMMAND openocd -f interface/cmsis-dap.cfg -f target/${TARGET}.cfg -c "adapter speed 5000" -c "program ${PROJECT}.elf verify reset exit"
    DEPENDS "${PROJECT}"
    COMMENT "Flash target using openocd"
)

target_link_options(${PROJECT} PRIVATE -Xlinker --print-memory-usage)
target_compile_options(${PROJECT} PRIVATE -Wall -Wextra)
	
add_custom_target(reset
    COMMAND echo "Reseting ${PROJECT} for ${TARGET} ..."
    COMMAND openocd -f interface/cmsis-dap.cfg -f target/${TARGET}.cfg -c init -c reset -c exit
    COMMENT "Reset target using openocd"
)

if(${BOARD} STREQUAL WS2040ZERO)
  add_custom_target(term COMMAND term.sh /dev/ttyACM0 460800)
else()
  add_custom_target(term COMMAND term.sh /dev/ttyACM0 921600)
endif()
