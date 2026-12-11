#!/bin/sh
# SPDX-License-Identifier: MIT
# Installs the AIY Vision Bonnet drivers with DKMS, the overlays, the udev rule,
# the modprobe options and the systemd units. Run as root from the repository root.
# Needs the packages dkms, device-tree-compiler and the headers of the running kernel.
# FW_DIR=<dir> copies the Google firmware files from <dir> into /lib/firmware.
set -eu
[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 1; }
cd "$(dirname "$0")"
NAME=aiy-bonnet
VER=$(sed -n 's/^PACKAGE_VERSION="\(.*\)"$/\1/p' driver/dkms.conf)
OVERLAYS="aiy-visionbonnet aiy-io-vision aiy-leds-vision aiy-patterns aiy-buzzer"
FIRMWARE="myriad_fw.mvcmd aiy_mcu_fw_vision_pvt_0.5.bin aiy_mcu_fw_vision_pvt2_0.5.bin"
CONFIG=/boot/firmware/config.txt

for pkg in dkms device-tree-compiler; do
	dpkg -s "$pkg" >/dev/null 2>&1 || apt-get install -y "$pkg"
done

# DKMS rebuilds the modules for each kernel that apt installs.
if dkms status "$NAME/$VER" | grep -q .; then
	dkms remove "$NAME/$VER" --all
fi
rm -rf "/usr/src/$NAME-$VER"
install -d "/usr/src/$NAME-$VER"
install -m 644 driver/*.c driver/*.h driver/Kbuild driver/dkms.conf "/usr/src/$NAME-$VER/"
# Modules that were built by hand would shadow the DKMS modules.
rm -rf "/lib/modules/$(uname -r)/extra/aiy"
dkms install "$NAME/$VER"

make -C driver dtbos
for o in $OVERLAYS; do
	install -m 644 "overlays/$o.dtbo" "/boot/firmware/overlays/$o.dtbo"
	grep -qx "dtoverlay=$o" "$CONFIG" || echo "dtoverlay=$o" >> "$CONFIG"
done

install -m 644 driver/90-aiy.rules /etc/udev/rules.d/90-aiy.rules
udevadm control --reload
install -m 644 systemd/aiy-bonnet.conf /etc/modprobe.d/aiy-bonnet.conf
install -m 755 systemd/aiy-leds-pattern /usr/local/sbin/aiy-leds-pattern
install -m 644 systemd/aiy-leds-boot.service systemd/aiy-leds-shutdown.service \
	systemd/aiy-leds-ready.service systemd/aiy-leds-stage@.service /etc/systemd/system/
systemctl daemon-reload
systemctl enable aiy-leds-boot.service aiy-leds-shutdown.service aiy-leds-ready.service
for target in local-fs sysinit basic network-online multi-user; do
	systemctl add-wants "$target.target" "aiy-leds-stage@$target.service"
done

missing=
for f in $FIRMWARE; do
	if [ ! -e "/lib/firmware/$f" ] && [ -e "${FW_DIR:-/nonexistent}/$f" ]; then
		install -m 644 "$FW_DIR/$f" "/lib/firmware/$f"
	fi
	[ -e "/lib/firmware/$f" ] || missing="$missing $f"
done
if [ -n "$missing" ]; then
	echo "WARNING: firmware missing in /lib/firmware:$missing" >&2
	echo "See docs/install.md, section Firmware. aiy-vision and the MCU update need it." >&2
fi
echo "installed; reboot to apply the overlays"
