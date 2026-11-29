PORT ?= /dev/cu.usbmodem1101
TARGET ?= viktor
FQBN ?= esp32:esp32:esp32c6:CDCOnBoot=cdc,FlashSize=16M,CPUFreq=160

ifeq ($(TARGET),velkoz)
  TARGET_DEFINE := -DEYE_TARGET_VELKOZ=1
  BUILD_DIR ?= /tmp/eyeshow-build-velkoz
else
  TARGET_DEFINE := -DEYE_TARGET_VIKTOR=1
  BUILD_DIR ?= /tmp/eyeshow-build-viktor
endif

EXTRA_FLAGS := --build-property "compiler.cpp.extra_flags=$(TARGET_DEFINE)" --build-property "compiler.c.extra_flags=$(TARGET_DEFINE)"

.PHONY: build flash flash-all build-viktor flash-viktor build-velkoz flash-velkoz monitor clean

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

monitor:
	arduino-cli monitor --port $(PORT) --config baudrate=115200

clean:
	rm -rf /tmp/eyeshow-build /tmp/eyeshow-build-viktor /tmp/eyeshow-build-velkoz
