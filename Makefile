CC      := arm-none-eabi-gcc
OBJCOPY := arm-none-eabi-objcopy
OBJDUMP := arm-none-eabi-objdump
SIZE    := arm-none-eabi-size

BUILD   := build
TARGET  := $(BUILD)/comanche

CSRCS   := src/startup.c src/system.c src/lcd.c src/terrain_gen.c src/game.c src/cockpit.c src/main.c
ASRCS   := src/voxel_asm.S
OBJS    := $(patsubst src/%.c,$(BUILD)/%.o,$(CSRCS)) $(patsubst src/%.S,$(BUILD)/%.o,$(ASRCS))

CFLAGS  := -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard \
           -ffreestanding -Os -ffunction-sections -fdata-sections \
           -Wall -Wextra -Werror -std=gnu11

ASFLAGS := -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard

LDFLAGS := -Tstm32f411ce.ld -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard \
           -nostdlib -Wl,--gc-sections -Wl,-Map=$(TARGET).map -lgcc

.PHONY: all flash emu clean

all: $(TARGET).bin
	$(SIZE) $(TARGET).elf

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/%.o: src/%.c | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: src/%.S | $(BUILD)
	$(CC) $(ASFLAGS) -c $< -o $@

$(TARGET).elf: $(OBJS) stm32f411ce.ld
	$(CC) $(OBJS) $(LDFLAGS) -o $@

$(TARGET).bin: $(TARGET).elf
	$(OBJCOPY) -O binary $< $@
	@SZ=$$(wc -c < $@); if [ "$$SZ" -gt 32768 ]; then echo "ERROR: $@ is $$SZ bytes (> 32768, Sector 0+1 limit!)"; exit 1; fi; echo "ROM check OK: $$SZ / 32768 bytes"

flash: $(TARGET).bin
	dfu-util -a 0 -s 0x08000000:leave -D $<

emu: | $(BUILD)
	cc -O2 -Wall -Wextra -Isrc tools/emu_comanche.c src/terrain_gen.c src/game.c src/cockpit.c -o $(BUILD)/emu_comanche

clean:
	rm -rf $(BUILD)
