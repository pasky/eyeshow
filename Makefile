PORT ?= /dev/cu.usbmodem1101
FQBN ?= esp32:esp32:esp32c6:CDCOnBoot=cdc,FlashSize=16M,CPUFreq=160
BUILD_DIR ?= /tmp/eyeshow-build

.PHONY: build flash flash-all monitor clean

build:
	arduino-cli compile --fqbn $(FQBN) --build-path $(BUILD_DIR) .

flash: build
	arduino-cli upload --fqbn $(FQBN) --port $(PORT) --input-dir $(BUILD_DIR)

flash-all: build
	@for p in /dev/cu.usbmodem*; do \
		echo "=== Flashing $$p ==="; \
		arduino-cli upload --fqbn $(FQBN) --port "$$p" --input-dir $(BUILD_DIR); \
	done

monitor:
	arduino-cli monitor --port $(PORT) --config baudrate=115200

clean:
	rm -rf $(BUILD_DIR)
