# Host and optional Switch 2 builds.
# Host unit tests never count as Switch 2 hardware verification.

ROOT := $(abspath .)
BUILD ?= $(ROOT)/build
INCLUDES := -I$(ROOT)/include

CFLAGS ?= -std=c11 -Wall -Wextra -Werror -O2 -ffunction-sections
CPPFLAGS += $(INCLUDES) -D_POSIX_C_SOURCE=200809L

LIB_SRCS := src/telemetry.c src/telemetry_math.c src/overlay.c src/capture.c src/usb_proto.c src/video.c
LIB_OBJS := $(patsubst src/%.c,$(BUILD)/%.o,$(LIB_SRCS))
VK_OBJ := $(BUILD)/telemetry_vk.o $(BUILD)/capture_vk.o

HOST_CC ?= cc
HOST_AR ?= ar

.PHONY: all host test probe sdl-check nx2cap clean

all: host

host: $(BUILD)/libnx2telemetry.a $(BUILD)/test_telemetry_math $(BUILD)/test_overlay $(BUILD)/test_capture_pattern $(BUILD)/test_usb_proto $(BUILD)/test_video nx2cap

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/%.o: src/%.c | $(BUILD)
	$(HOST_CC) $(CFLAGS) $(CPPFLAGS) -c $< -o $@

$(BUILD)/telemetry_vk.o: src/telemetry_vk.c include/nx2/telemetry_vk.h include/nx2/telemetry.h | $(BUILD)
	$(HOST_CC) $(CFLAGS) $(CPPFLAGS) -c $< -o $@

$(BUILD)/capture_vk.o: src/capture_vk.c include/nx2/capture_vk.h include/nx2/capture.h | $(BUILD)
	$(HOST_CC) $(CFLAGS) $(CPPFLAGS) -c $< -o $@

$(BUILD)/libnx2telemetry.a: $(LIB_OBJS) $(VK_OBJ)
	$(HOST_AR) rcs $@ $(LIB_OBJS) $(VK_OBJ)

$(BUILD)/test_telemetry_math: tests/test_telemetry_math.c $(BUILD)/libnx2telemetry.a
	$(HOST_CC) $(CFLAGS) $(CPPFLAGS) $< -L$(BUILD) -lnx2telemetry -lm -o $@

$(BUILD)/test_overlay: tests/test_overlay.c $(BUILD)/libnx2telemetry.a include/nx2/overlay.h
	$(HOST_CC) $(CFLAGS) $(CPPFLAGS) $< -L$(BUILD) -lnx2telemetry -lm -o $@

$(BUILD)/test_capture_pattern: tests/test_capture_pattern.c $(BUILD)/libnx2telemetry.a include/nx2/capture.h
	$(HOST_CC) $(CFLAGS) $(CPPFLAGS) $< -L$(BUILD) -lnx2telemetry -lz -lm -o $@

$(BUILD)/test_usb_proto: tests/test_usb_proto.c $(BUILD)/libnx2telemetry.a include/nx2/usb_proto.h
	$(HOST_CC) $(CFLAGS) $(CPPFLAGS) $< -L$(BUILD) -lnx2telemetry -lm -ljpeg -o $@

$(BUILD)/test_video: tests/test_video.c $(BUILD)/libnx2telemetry.a include/nx2/video.h
	$(HOST_CC) $(CFLAGS) $(CPPFLAGS) $< -L$(BUILD) -lnx2telemetry -lm -ljpeg -o $@

$(BUILD)/test_capture_png: tests/test_capture_png.c $(BUILD)/libnx2telemetry.a include/nx2/capture.h
	$(HOST_CC) $(CFLAGS) $(CPPFLAGS) $< -L$(BUILD) -lnx2telemetry -lz -lm -o $@

NX2CAP_CFLAGS :=
NX2CAP_LIBS :=
ifneq ($(shell pkg-config --exists libusb-1.0 && echo yes),)
NX2CAP_CFLAGS += -DNX2CAP_HAVE_LIBUSB $(shell pkg-config --cflags libusb-1.0)
NX2CAP_LIBS += $(shell pkg-config --libs libusb-1.0)
endif

nx2cap: $(BUILD)/nx2cap

$(BUILD)/nx2cap: client/nx2cap.c src/usb_proto.c src/video.c include/nx2/usb_proto.h include/nx2/video.h | $(BUILD)
	$(HOST_CC) $(CFLAGS) $(CPPFLAGS) $(NX2CAP_CFLAGS) client/nx2cap.c src/usb_proto.c src/video.c $(NX2CAP_LIBS) -ljpeg -o $@

test: $(BUILD)/test_telemetry_math $(BUILD)/test_overlay $(BUILD)/test_capture_pattern $(BUILD)/test_usb_proto $(BUILD)/test_capture_png $(BUILD)/test_video $(BUILD)/nx2cap
	$(BUILD)/test_telemetry_math
	$(BUILD)/test_overlay
	$(BUILD)/test_capture_pattern
	$(BUILD)/test_usb_proto
	$(BUILD)/test_capture_png
	$(BUILD)/test_video
	@if lsusb -d 057e:4e58 >/dev/null 2>&1; then \
	  echo "nx2cap offline check skipped; 057e:4e58 is present"; \
	else \
	  for cmd in status "record start" "record stop" "clip save" stream logs; do \
	    out=$$($(BUILD)/nx2cap $$cmd 2>&1); rc=$$?; \
	    echo "$$out"; \
	    echo "$$out" | grep -q "NX2Capture USB device not found" || { echo "FAIL: offline error for $$cmd"; exit 1; }; \
	    test $$rc -eq 2 || { echo "FAIL: offline exit $$rc for $$cmd"; exit 1; }; \
	  done; \
	  echo "nx2cap offline check passed"; \
	fi

sdl-check: | $(BUILD)
	$(HOST_CC) $(CFLAGS) $(CPPFLAGS) $$(pkg-config --cflags sdl2) -c src/capture_sdl.c -o $(BUILD)/capture_sdl.o

probe:
	bash $(ROOT)/scripts/build.sh

clean:
	rm -rf $(BUILD) dist/deploy
	rm -f probe/vulkan/source/shaders_spv.h
