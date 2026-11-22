CROSS ?= riscv64-unknown-elf-
CC := $(CROSS)gcc
OBJCOPY := $(CROSS)objcopy
OBJDUMP := $(CROSS)objdump
READELF := $(CROSS)readelf

ROOT := ..
BUILD := build
TARGET := $(BUILD)/coremark

CPPFLAGS := -I. -I$(ROOT) \
            -DPERFORMANCE_RUN=1 -DITERATIONS=10 -DTOTAL_DATA_SIZE=2000
CFLAGS := -O2 -g0 -std=c99 -ffreestanding -fno-builtin \
          -fno-stack-protector -fno-delete-null-pointer-checks \
          -fno-pic -fno-pie -ffunction-sections \
          -fdata-sections -march=rv64im -mabi=lp64 -mcmodel=medany \
          -mno-relax -msmall-data-limit=0 -Wall -Wextra
ASFLAGS := -march=rv64im -mabi=lp64 -mcmodel=medany -mno-relax
LDFLAGS := -nostdlib -nostartfiles -nodefaultlibs -static -no-pie \
           -march=rv64im -mabi=lp64 -mno-relax \
           -Wl,-T,link.ld,-Map,$(TARGET).map,--gc-sections,--build-id=none

CORE_NAMES := core_list_join core_main core_matrix core_state core_util
CORE_OBJECTS := $(addprefix $(BUILD)/,$(addsuffix .o,$(CORE_NAMES)))
PORT_OBJECTS := $(BUILD)/core_portme.o $(BUILD)/runtime.o $(BUILD)/start.o
OBJECTS := $(PORT_OBJECTS) $(CORE_OBJECTS)

.PHONY: all clean inspect check-isa

all: $(TARGET).bin $(TARGET).dump $(TARGET).readelf check-isa

$(BUILD):
	mkdir -p $@

$(BUILD)/%.o: $(ROOT)/%.c core_portme.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(BUILD)/core_portme.o: core_portme.c core_portme.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(BUILD)/runtime.o: runtime.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@

$(BUILD)/start.o: start.S | $(BUILD)
	$(CC) $(CPPFLAGS) $(ASFLAGS) -c $< -o $@

$(TARGET).elf: $(OBJECTS) link.ld
	$(CC) $(LDFLAGS) $(OBJECTS) -o $@

$(TARGET).bin: $(TARGET).elf
	$(OBJCOPY) -O binary $< $@

$(TARGET).dump: $(TARGET).elf
	$(OBJDUMP) -f -h -d -M no-aliases,numeric $< > $@

$(TARGET).readelf: $(TARGET).elf
	$(READELF) -h -l -A -s $< > $@

check-isa: $(TARGET).elf check_isa.py
	python3 check_isa.py $(OBJDUMP) $(TARGET).elf

inspect: $(TARGET).dump $(TARGET).readelf check-isa
	$(OBJDUMP) -f -h $(TARGET).elf
	$(READELF) -h -l -A $(TARGET).elf

clean:
	rm -rf $(BUILD)
