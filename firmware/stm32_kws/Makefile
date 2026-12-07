# ==============================================================================
# Makefile for Voice Keyword Spotting (KWS) on STM32 B-U585I-IOT02A Discovery Kit
# Targets:
#   make host       - Builds native x86_64 shared library (libkws_pipeline.so)
#   make arm_lib    - Builds ARM Cortex-M33 static library (libkws_pipeline_m33.a)
#   make firmware   - Builds full STM32U585 turnkey binary (kws_stm32u585.elf / .bin)
#   make flash      - Programs the board via ST-LINK/V3E (SWD)
# ==============================================================================

# Toolchain paths
STM32CUBE_DIR ?= /home/juliusli/STM32Cube/Repository/STM32Cube_FW_U5_V1.8.0
ARM_TOOLCHAIN_PATH ?= /opt/st/stm32cubeide_2.0.0/plugins/com.st.stm32cube.ide.mcu.externaltools.gnu-tools-for-stm32.13.3.rel1.linux64_1.0.100.202509120712/tools/bin
PROG_CLI ?= /opt/st/stm32cubeide_2.0.0/plugins/com.st.stm32cube.ide.mcu.externaltools.cubeprogrammer.linux64_2.2.300.202508131133/tools/bin/STM32_Programmer_CLI

CC_HOST ?= gcc
CFLAGS_HOST = -O3 -fPIC -Wall -Wextra -std=c99
LDFLAGS_HOST = -shared -lm

CC_ARM = $(ARM_TOOLCHAIN_PATH)/arm-none-eabi-gcc
AR_ARM = $(ARM_TOOLCHAIN_PATH)/arm-none-eabi-ar
OBJCOPY_ARM = $(ARM_TOOLCHAIN_PATH)/arm-none-eabi-objcopy
SIZE_ARM = $(ARM_TOOLCHAIN_PATH)/arm-none-eabi-size

# Architecture Flags for ARM Cortex-M33
ARCH_FLAGS = -mcpu=cortex-m33 -mfpu=fpv5-sp-d16 -mfloat-abi=hard -mthumb

# Includes
INCLUDES = \
  -I. \
  -I$(STM32CUBE_DIR)/Drivers/CMSIS/Include \
  -I$(STM32CUBE_DIR)/Drivers/CMSIS/Device/ST/STM32U5xx/Include \
  -I$(STM32CUBE_DIR)/Drivers/STM32U5xx_HAL_Driver/Inc \
  -I$(STM32CUBE_DIR)/Drivers/BSP/B-U585I-IOT02A \
  -I$(STM32CUBE_DIR)/Drivers/BSP/Components/Common

# Preprocessor Defines
DEFINES = -DSTM32U585xx -DUSE_HAL_DRIVER -DUSE_B_U585I_IOT02A

# Compiler Flags
CFLAGS_ARM = $(ARCH_FLAGS) $(INCLUDES) $(DEFINES) -O2 -Wall -Wextra -Wno-unused-parameter -std=c99 -ffunction-sections -fdata-sections

# Linker Flags
LDSCRIPT = STM32U585AIIX_FLASH.ld
LDFLAGS_ARM = $(ARCH_FLAGS) -T$(LDSCRIPT) -Wl,--gc-sections --specs=nano.specs --specs=nosys.specs -lc -lm -lnosys

# Core KWS Algorithmic Sources
KWS_SRCS = kws_mfcc.c scim_coprocessor.c kws_pipeline.c

# Firmware Board Support & Drivers Sources
FW_C_SRCS = \
  main.c \
  stm32u5xx_it.c \
  system_stm32u5xx.c \
  syscalls.c \
  scim_hw_spi1.c \
  $(KWS_SRCS) \
  $(STM32CUBE_DIR)/Drivers/BSP/B-U585I-IOT02A/b_u585i_iot02a.c \
  $(STM32CUBE_DIR)/Drivers/BSP/B-U585I-IOT02A/b_u585i_iot02a_audio.c \
  $(STM32CUBE_DIR)/Drivers/STM32U5xx_HAL_Driver/Src/stm32u5xx_hal.c \
  $(STM32CUBE_DIR)/Drivers/STM32U5xx_HAL_Driver/Src/stm32u5xx_hal_cortex.c \
  $(STM32CUBE_DIR)/Drivers/STM32U5xx_HAL_Driver/Src/stm32u5xx_hal_rcc.c \
  $(STM32CUBE_DIR)/Drivers/STM32U5xx_HAL_Driver/Src/stm32u5xx_hal_rcc_ex.c \
  $(STM32CUBE_DIR)/Drivers/STM32U5xx_HAL_Driver/Src/stm32u5xx_hal_pwr.c \
  $(STM32CUBE_DIR)/Drivers/STM32U5xx_HAL_Driver/Src/stm32u5xx_hal_pwr_ex.c \
  $(STM32CUBE_DIR)/Drivers/STM32U5xx_HAL_Driver/Src/stm32u5xx_hal_gpio.c \
  $(STM32CUBE_DIR)/Drivers/STM32U5xx_HAL_Driver/Src/stm32u5xx_hal_dma.c \
  $(STM32CUBE_DIR)/Drivers/STM32U5xx_HAL_Driver/Src/stm32u5xx_hal_dma_ex.c \
  $(STM32CUBE_DIR)/Drivers/STM32U5xx_HAL_Driver/Src/stm32u5xx_hal_uart.c \
  $(STM32CUBE_DIR)/Drivers/STM32U5xx_HAL_Driver/Src/stm32u5xx_hal_uart_ex.c \
  $(STM32CUBE_DIR)/Drivers/STM32U5xx_HAL_Driver/Src/stm32u5xx_hal_mdf.c \
  $(STM32CUBE_DIR)/Drivers/STM32U5xx_HAL_Driver/Src/stm32u5xx_hal_spi.c \
  $(STM32CUBE_DIR)/Drivers/STM32U5xx_HAL_Driver/Src/stm32u5xx_hal_spi_ex.c \
  $(STM32CUBE_DIR)/Drivers/STM32U5xx_HAL_Driver/Src/stm32u5xx_hal_icache.c \
  $(STM32CUBE_DIR)/Drivers/STM32U5xx_HAL_Driver/Src/stm32u5xx_hal_exti.c

FW_ASM_SRCS = startup_stm32u585xx.s

BUILD_DIR = build
FW_OBJS = $(patsubst %.c,$(BUILD_DIR)/%.o,$(notdir $(FW_C_SRCS))) $(BUILD_DIR)/startup_stm32u585xx.o

TARGET_HOST_LIB = libkws_pipeline.so
TARGET_ARM_LIB  = libkws_pipeline_m33.a
TARGET_FW_ELF   = kws_stm32u585.elf
TARGET_FW_BIN   = kws_stm32u585.bin

.PHONY: all host arm arm_lib firmware flash clean

all: host arm_lib firmware

# 1. Host Native Shared Library
host: $(TARGET_HOST_LIB)

$(TARGET_HOST_LIB): $(KWS_SRCS)
	$(CC_HOST) $(CFLAGS_HOST) $(LDFLAGS_HOST) -o $@ $^

# 2. ARM Cortex-M33 Static Library
arm: arm_lib
arm_lib: $(TARGET_ARM_LIB)

$(BUILD_DIR)/%.arm.o: %.c | $(BUILD_DIR)
	$(CC_ARM) $(CFLAGS_ARM) -c $< -o $@

$(TARGET_ARM_LIB): $(patsubst %.c,$(BUILD_DIR)/%.arm.o,$(KWS_SRCS))
	$(AR_ARM) rcs $@ $^

# 3. Full Standalone Firmware Build
firmware: $(TARGET_FW_BIN)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

# Compilation rules for C sources from different directories
$(BUILD_DIR)/syscalls.o: syscalls.c | $(BUILD_DIR)
	$(CC_ARM) $(CFLAGS_ARM) -c $< -o $@

$(BUILD_DIR)/main.o: main.c | $(BUILD_DIR)
	$(CC_ARM) $(CFLAGS_ARM) -c $< -o $@

$(BUILD_DIR)/scim_hw_spi1.o: scim_hw_spi1.c scim_hw_spi1.h | $(BUILD_DIR)
	$(CC_ARM) $(CFLAGS_ARM) -c $< -o $@

$(BUILD_DIR)/stm32u5xx_it.o: stm32u5xx_it.c | $(BUILD_DIR)
	$(CC_ARM) $(CFLAGS_ARM) -c $< -o $@

$(BUILD_DIR)/system_stm32u5xx.o: system_stm32u5xx.c \
  syscalls.c | $(BUILD_DIR)
	$(CC_ARM) $(CFLAGS_ARM) -c $< -o $@

$(BUILD_DIR)/kws_mfcc.o: kws_mfcc.c | $(BUILD_DIR)
	$(CC_ARM) $(CFLAGS_ARM) -c $< -o $@

$(BUILD_DIR)/scim_coprocessor.o: scim_coprocessor.c | $(BUILD_DIR)
	$(CC_ARM) $(CFLAGS_ARM) -c $< -o $@

$(BUILD_DIR)/kws_pipeline.o: kws_pipeline.c | $(BUILD_DIR)
	$(CC_ARM) $(CFLAGS_ARM) -c $< -o $@

$(BUILD_DIR)/b_u585i_iot02a.o: $(STM32CUBE_DIR)/Drivers/BSP/B-U585I-IOT02A/b_u585i_iot02a.c | $(BUILD_DIR)
	$(CC_ARM) $(CFLAGS_ARM) -c $< -o $@

$(BUILD_DIR)/b_u585i_iot02a_audio.o: $(STM32CUBE_DIR)/Drivers/BSP/B-U585I-IOT02A/b_u585i_iot02a_audio.c | $(BUILD_DIR)
	$(CC_ARM) $(CFLAGS_ARM) -c $< -o $@

$(BUILD_DIR)/%.o: $(STM32CUBE_DIR)/Drivers/STM32U5xx_HAL_Driver/Src/%.c | $(BUILD_DIR)
	$(CC_ARM) $(CFLAGS_ARM) -c $< -o $@

$(BUILD_DIR)/startup_stm32u585xx.o: startup_stm32u585xx.s | $(BUILD_DIR)
	$(CC_ARM) $(ARCH_FLAGS) -c $< -o $@

$(TARGET_FW_ELF): $(FW_OBJS)
	$(CC_ARM) $(FW_OBJS) $(LDFLAGS_ARM) -o $@
	$(SIZE_ARM) $@

$(TARGET_FW_BIN): $(TARGET_FW_ELF)
	$(OBJCOPY_ARM) -O binary $< $@
	@echo "=================================================================="
	@echo " Firmware Build Complete: $(TARGET_FW_BIN)"
	@echo " Ready for SWD Flashing to STM32 B-U585I-IOT02A @ 0x08000000"
	@echo "=================================================================="

# 4. Program flash via STM32_Programmer_CLI
flash: $(TARGET_FW_BIN)
	$(PROG_CLI) -c port=SWD -w $(TARGET_FW_BIN) 0x08000000 -v -rst

clean:
	rm -rf $(BUILD_DIR) *.o *.so *.a *.elf *.bin
