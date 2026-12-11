#!/bin/sh
# SPDX-License-Identifier: MIT
# Removes what install.sh installed. The firmware files in /lib/firmware stay.
set -eu
[ "$(id -u)" = 0 ] || { echo "run as root" >&2; exit 1; }
cd "$(dirname "$0")"
NAME=aiy-bonnet
VER=$(sed -n 's/^PACKAGE_VERSION="\(.*\)"$/\1/p' driver/dkms.conf)
CONFIG=/boot/firmware/config.txt

systemctl disable aiy-leds-boot.service aiy-leds-shutdown.service aiy-leds-ready.service || true
for target in local-fs sysinit basic network-online multi-user; do
	rm -f "/etc/systemd/system/$target.target.wants/aiy-leds-stage@$target.service"
done
rm -f /etc/systemd/system/aiy-leds-boot.service /etc/systemd/system/aiy-leds-shutdown.service \
	/etc/systemd/system/aiy-leds-ready.service /etc/systemd/system/aiy-leds-stage@.service \
	/usr/local/sbin/aiy-leds-pattern /etc/modprobe.d/aiy-bonnet.conf /etc/udev/rules.d/90-aiy.rules
systemctl daemon-reload
udevadm control --reload

for o in aiy-visionbonnet aiy-io-vision aiy-leds-vision aiy-patterns aiy-buzzer; do
	sed -i "/^dtoverlay=$o\$/d" "$CONFIG"
	rm -f "/boot/firmware/overlays/$o.dtbo"
done

if dkms status "$NAME/$VER" | grep -q .; then
	dkms remove "$NAME/$VER" --all
fi
rm -rf "/usr/src/$NAME-$VER"
echo "removed; reboot to unload the drivers"
