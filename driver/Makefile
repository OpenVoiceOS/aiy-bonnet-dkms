KDIR ?= /lib/modules/$(shell uname -r)/build
OVERLAYS := aiy-visionbonnet aiy-io-vision aiy-leds-vision aiy-patterns aiy-buzzer
DTBOS := $(addprefix ../overlays/,$(addsuffix .dtbo,$(OVERLAYS)))

all: modules dtbos

modules:
	$(MAKE) -C $(KDIR) M=$(CURDIR) modules

dtbos: $(DTBOS)

../overlays/%.dtbo: ../overlays/%-overlay.dts
	dtc -@ -q -I dts -O dtb -o $@ $<

clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) clean
	rm -f $(DTBOS)

.PHONY: all modules dtbos clean
