PORT ?= /dev/cu.usbmodem1101
TARGET ?= viktor
FQBN ?= esp32:esp32:esp32c6:CDCOnBoot=cdc,FlashSize=16M,PartitionScheme=custom,CPUFreq=160

ifeq ($(TARGET),velkoz)
  TARGET_DEFINE := -DEYE_TARGET_VELKOZ=1
  BUILD_DIR ?= /tmp/eyeshow-build-velkoz
else
  TARGET_DEFINE := -DEYE_TARGET_VIKTOR=1
  BUILD_DIR ?= /tmp/eyeshow-build-viktor
endif

EXTRA_FLAGS := --build-property "compiler.cpp.extra_flags=$(TARGET_DEFINE)" --build-property "compiler.c.extra_flags=$(TARGET_DEFINE)"

# Dedicated 13.5 MB LittleFS audio partition (matches partitions.csv: spiffs @ 0x310000, size 0xCE0000)
AUDIO_SRC_DIR   ?= audio_src/velkoz
AUDIO_STAGE_DIR ?= /tmp/eyeshow-velkoz-audio-fs
AUDIO_IMG       ?= /tmp/eyeshow-velkoz-audio.bin
AUDIO_OFFSET    ?= 0x310000
AUDIO_SIZE      ?= 0xCE0000
AUDIO_RATE      ?= 24000

MKLITTLEFS := $(firstword $(wildcard $(HOME)/Library/Arduino15/packages/esp32/tools/mklittlefs/*/mklittlefs))
ESPTOOL    := $(firstword $(wildcard $(HOME)/Library/Arduino15/packages/esp32/tools/esptool_py/*/esptool))

.PHONY: build flash flash-all build-viktor flash-viktor build-velkoz flash-velkoz build-velkoz-audio flash-velkoz-audio monitor clean

build:
	arduino-cli compile --fqbn $(FQBN) $(EXTRA_FLAGS) --build-path $(BUILD_DIR) .

flash: build
	arduino-cli upload --fqbn $(FQBN) --port $(PORT) --input-dir $(BUILD_DIR)

flash-all: build
	@for p in /dev/cu.usbmodem*; do \
		echo "=== Flashing $$p ($(TARGET)) ==="; \
		arduino-cli upload --fqbn $(FQBN) --port "$$p" --input-dir $(BUILD_DIR); \
	done

build-viktor:
	$(MAKE) build TARGET=viktor

flash-viktor:
	$(MAKE) flash TARGET=viktor PORT=$(PORT)

build-velkoz:
	$(MAKE) build TARGET=velkoz

flash-velkoz:
	$(MAKE) flash TARGET=velkoz PORT=$(PORT)

build-velkoz-audio:
	python3 tools/encode_adpcm.py $(AUDIO_SRC_DIR) $(AUDIO_STAGE_DIR) --rate $(AUDIO_RATE)
	$(MKLITTLEFS) -c $(AUDIO_STAGE_DIR) -b 4096 -p 256 -s $(AUDIO_SIZE) $(AUDIO_IMG)

flash-velkoz-audio: build-velkoz-audio
	$(ESPTOOL) --chip esp32c6 --port $(PORT) --baud 921600 write-flash $(AUDIO_OFFSET) $(AUDIO_IMG)

monitor:
	arduino-cli monitor --port $(PORT) --config baudrate=115200

clean:
	rm -rf /tmp/eyeshow-build /tmp/eyeshow-build-viktor /tmp/eyeshow-build-velkoz $(AUDIO_STAGE_DIR) $(AUDIO_IMG)
