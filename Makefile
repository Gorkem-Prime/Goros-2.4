# GOROS 2.4 - x86_64 freestanding kernel
CC ?= x86_64-linux-gnu-gcc
LD ?= x86_64-linux-gnu-ld
OBJCOPY ?= objcopy

BUILD_DIR := build
TARGET := $(BUILD_DIR)/goros.elf

CFLAGS := -std=gnu11 -ffreestanding -fno-stack-protector -fno-pic -fno-pie \
          -mno-red-zone -mcmodel=kernel -m64 -Wall -Wextra -O2 -Iinclude
ASFLAGS := -ffreestanding -fno-pic -fno-pie -m64 -Iinclude
LDFLAGS := -nostdlib -T linker/linker.ld -z max-page-size=0x1000 -z noexecstack

C_SOURCES := $(shell find boot kernel lib drivers filesystem gui hal system apps net -name '*.c')
ASM_SOURCES := $(shell find boot kernel -name '*.S')
C_OBJECTS := $(patsubst %.c,$(BUILD_DIR)/c/%.o,$(C_SOURCES))
ASM_OBJECTS := $(patsubst %.S,$(BUILD_DIR)/asm/%.o,$(ASM_SOURCES))

WAV_OBJECT :=
ifneq ($(wildcard assets/gorosboot.wav),)
WAV_OBJECT := $(BUILD_DIR)/assets/gorosboot_wav.o
endif

all: $(TARGET)

$(TARGET): $(C_OBJECTS) $(ASM_OBJECTS) $(WAV_OBJECT) linker/linker.ld
	@mkdir -p $(dir $@)
	$(LD) $(LDFLAGS) -o $@ $(C_OBJECTS) $(ASM_OBJECTS) $(WAV_OBJECT)

$(BUILD_DIR)/c/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD_DIR)/asm/%.o: %.S
	@mkdir -p $(dir $@)
	$(CC) $(ASFLAGS) -c $< -o $@

$(BUILD_DIR)/assets/gorosboot_wav.o: assets/gorosboot.wav
	@mkdir -p $(dir $@)
	$(OBJCOPY) -I binary -O elf64-x86-64 -B i386:x86-64 \
	  --rename-section .data=.rodata,alloc,load,readonly,data,contents \
	  $< $@

run: $(TARGET)
	mkdir -p goros_data/Users/GOROS/Desktop goros_data/Users/GOROS/Documents
	qemu-system-x86_64 -name "GOROS 2.4" -machine pc,accel=tcg -rtc base=localtime -m 512M -smp 1 -display sdl -vga none -device ramfb \
	  -drive file=fat:rw:goros_data,if=ide,index=0 \
	  -netdev user,id=net0 -device rtl8139,netdev=net0 \
	  -audiodev wav,id=audio0 -device sb16,audiodev=audio0 \
	  -kernel $(TARGET) -serial stdio -monitor none -no-reboot -no-shutdown

clean:
	rm -rf $(BUILD_DIR)

.PHONY: all run clean
