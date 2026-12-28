#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# 小米 8（dipper）Linux 7.4 运行时诊断收集脚本（只读，不修改系统状态）。
# 用法：sh scripts/collect-dipper-diag.sh [输出文件]
# 默认写到当前目录 dipper-diag.txt；刷机后在设备上运行并把文件回传即可。

OUT="$1"
if [ -z "$OUT" ]; then
	OUT="dipper-diag-$(date +%Y%m%d-%H%M%S).txt"
fi

printf 'collecting dipper diagnostics -> %s\n' "$OUT" >&2
exec >"$OUT" 2>&1

echo "===== Dipper diagnostics ====="
date 2>/dev/null || true

echo
echo "===== kernel / cmdline ====="
uname -a 2>/dev/null
cat /proc/version 2>/dev/null
echo "--- /proc/cmdline ---"
cat /proc/cmdline 2>/dev/null
echo "--- model ---"
for m in /proc/device-tree/model /sys/firmware/devicetree/base/model; do
	[ -r "$m" ] && tr '\0' '\n' < "$m"
done

echo
echo "===== dmesg (filtered) ====="
dmesg 2>/dev/null | grep -Ei \
	'dipper|eeprom|nvmem|camss|cci|imx363|s5k3|ov7251|bu63164|bu64753|ak7372|tas2557|wcd9340|tmd2725|ak09918|bmp2|icm20690|inv-mpu|thermal|pm8998|pmi8998|smb1355|ath10k|wcn3990|bluetooth|qcom-q6v5|remoteproc|modem|rmtfs|qrtr|ipa|dwc3|typec|ucsi|ucsi-pmic|usb|ufs|drm|panel|stmfts|fpc1020|goodix|nxp-nci|bcm4775|gps|adreno|msm|spmi|adc|zram|nf_tables|xtables|xfrm|ipsec' \
	2>/dev/null || true

echo
echo "===== remoteproc ====="
for r in /sys/class/remoteproc/remoteproc*; do
	[ -d "$r" ] || continue
	echo "--- $r ---"
	for f in name state firmware; do
		[ -r "$r/$f" ] && echo "$f: $(cat "$r/$f" 2>/dev/null)"
	done
done

echo
echo "===== nvmem / camera EEPROM ====="
ls -l /sys/bus/nvmem/devices/ 2>/dev/null || true
for d in /sys/bus/nvmem/devices/*; do
	[ -d "$d" ] || continue
	name="$(cat "$d/name" 2>/dev/null)"
	size="$(cat "$d/size" 2>/dev/null)"
	echo "--- $d name=${name:-?} size=${size:-?} ---"
	if [ -r "$d/nvmem" ]; then
		if command -v timeout >/dev/null 2>&1; then
			timeout 2 head -c 16 "$d/nvmem" 2>/dev/null | od -An -tx1 2>/dev/null
		else
			head -c 16 "$d/nvmem" 2>/dev/null | od -An -tx1 2>/dev/null
		fi
	fi
done

echo
echo "===== media / video nodes ====="
ls -l /dev/media* /dev/video* 2>/dev/null || true
for v in /sys/class/video4linux/video*; do
	[ -d "$v" ] || continue
	echo "$v: $(cat "$v/name" 2>/dev/null)"
done
command -v media-ctl >/dev/null 2>&1 && media-ctl -p 2>/dev/null || true
command -v v4l2-ctl >/dev/null 2>&1 && v4l2-ctl --list-devices 2>/dev/null || true
for s in /sys/class/video4linux/v4l-subdev*; do
	[ -d "$s" ] || continue
	echo "$s: $(cat "$s/name" 2>/dev/null)"
done

echo
echo "===== i2c / spi devices ====="
ls -l /sys/bus/i2c/devices/ 2>/dev/null || true
for d in /sys/bus/i2c/devices/*; do
	[ -d "$d" ] || continue
	[ -r "$d/name" ] && echo "i2c $(basename "$d"): $(cat "$d/name" 2>/dev/null)"
done
ls -l /sys/bus/spi/devices/ 2>/dev/null || true
for d in /sys/bus/spi/devices/*; do
	[ -d "$d" ] || continue
	[ -r "$d/modalias" ] && echo "spi $(basename "$d"): $(cat "$d/modalias" 2>/dev/null)"
done
ls -l /dev/spidev* 2>/dev/null || true

echo
echo "===== IIO sensors ====="
for d in /sys/bus/iio/devices/iio:device*; do
	[ -d "$d" ] || continue
	echo "--- $d ---"
	for f in name sampling_frequency in_accel_x_raw in_anglvel_x_raw in_magn_x_raw in_pressure_input in_illuminance_input in_proximity_nearlevel buffer/enable; do
		[ -r "$d/$f" ] && echo "$f: $(cat "$d/$f" 2>/dev/null)"
	done
done
command -v iio_info >/dev/null 2>&1 && iio_info 2>/dev/null | head -n 120 || true

echo
echo "===== thermal ====="
for z in /sys/class/thermal/thermal_zone*; do
	[ -d "$z" ] || continue
	echo "$(basename "$z"): type=$(cat "$z/type" 2>/dev/null) temp=$(cat "$z/temp" 2>/dev/null)"
done
for c in /sys/class/thermal/cooling_device*; do
	[ -d "$c" ] || continue
	echo "$(basename "$c"): type=$(cat "$c/type" 2>/dev/null) cur=$(cat "$c/cur_state" 2>/dev/null) max=$(cat "$c/max_state" 2>/dev/null)"
done

echo
echo "===== power supply ====="
for p in /sys/class/power_supply/*; do
	[ -d "$p" ] || continue
	echo "--- $p ---"
	for f in type status health online present voltage_now current_now power_now capacity charge_full charge_full_design charge_behaviour constant_charge_current constant_charge_current_max constant_charge_voltage input_current_limit current_max temp usb_type; do
		[ -r "$p/$f" ] && echo "$f: $(cat "$p/$f" 2>/dev/null)"
	done
done

echo
echo "===== backlight / leds ====="
for b in /sys/class/backlight/*; do
	[ -d "$b" ] || continue
	echo "$(basename "$b"): brightness=$(cat "$b/brightness" 2>/dev/null) max=$(cat "$b/max_brightness" 2>/dev/null)"
done
for l in /sys/class/leds/*; do
	[ -d "$l" ] || continue
	echo "$(basename "$l"): trigger=$(cat "$l/trigger" 2>/dev/null) brightness=$(cat "$l/brightness" 2>/dev/null)"
done

echo
echo "===== Android userspace / storage ====="
if [ -r /sys/fs/selinux/enforce ]; then
	echo "selinux_enforce: $(cat /sys/fs/selinux/enforce 2>/dev/null)"
else
	echo "selinuxfs: unavailable"
fi
grep -E ' /(data|system|system_ext|vendor|product|odm|metadata|persist|cache)( |$)' /proc/mounts 2>/dev/null || true
ls -l /dev/block/mapper /dev/block/by-name 2>/dev/null || true
dmesg 2>/dev/null | grep -Ei 'dm-verity|dm-crypt|f2fs|overlay|selinux|avc' | tail -n 80 || true

echo
echo "===== Android memory / pressure / zram ====="
for f in /proc/pressure/cpu /proc/pressure/memory /proc/pressure/io; do
	[ -r "$f" ] && { echo "--- $f ---"; cat "$f" 2>/dev/null; }
done
cat /proc/swaps 2>/dev/null || true
for z in /sys/block/zram*; do
	[ -d "$z" ] || continue
	echo "--- $z ---"
	for f in disksize comp_algorithm mm_stat stat; do
		[ -r "$z/$f" ] && echo "$f: $(cat "$z/$f" 2>/dev/null)"
	done
done
command -v zramctl >/dev/null 2>&1 && zramctl 2>/dev/null || true

echo
echo "===== Android firewall / VPN / netns ====="
cat /proc/net/ip_tables_names /proc/net/ip6_tables_names /proc/net/arp_tables_names 2>/dev/null || true
cat /proc/net/xfrm_stat 2>/dev/null | head -n 40 || true
command -v nft >/dev/null 2>&1 && nft list ruleset 2>/dev/null | head -n 80 || true
command -v ip >/dev/null 2>&1 && {
	ip -br link 2>/dev/null || true
	ip -br addr 2>/dev/null || true
	ip route 2>/dev/null || true
}
dmesg 2>/dev/null | grep -Ei 'zram|zsmalloc|psi|nf_tables|xtables|xfrm|ipsec' | tail -n 60 || true

echo
echo "===== Android routing policy / suspend / BT LE ====="
command -v ip >/dev/null 2>&1 && {
	echo "--- ip rule ---"
	ip rule show 2>/dev/null || true
	echo "--- ip -6 rule ---"
	ip -6 rule show 2>/dev/null || true
}
for f in /sys/power/autosleep /sys/power/wakeup_count /sys/power/wake_lock /sys/power/wake_unlock; do
	[ -r "$f" ] && echo "$f: $(cat "$f" 2>/dev/null)"
done
command -v hciconfig >/dev/null 2>&1 && hciconfig -a 2>/dev/null || true
command -v btmgmt >/dev/null 2>&1 && btmgmt info 2>/dev/null || true
for h in /sys/class/bluetooth/hci*; do
	[ -d "$h" ] || continue
	echo "$(basename "$h"): address=$(cat "$h/address" 2>/dev/null) type=$(cat "$h/type" 2>/dev/null)"
done
dmesg 2>/dev/null | grep -Ei 'bluetooth|hci0|btqca|PM: suspend|tas2557|bu63164|bu64753|imx363|s5k3t1|tmd2725' | tail -n 80 || true

echo
echo "===== pstore / ramoops ====="
ls -l /sys/fs/pstore 2>/dev/null || true
for f in /sys/fs/pstore/*; do
	[ -f "$f" ] || continue
	echo "--- $f ---"
	wc -c "$f" 2>/dev/null || true
	tail -n 80 "$f" 2>/dev/null || true
done
dmesg 2>/dev/null | grep -Ei 'pstore|ramoops' || true

echo
echo "===== USB OTG / regulators ====="
for r in /sys/class/regulator/regulator*; do
	[ -d "$r" ] || continue
	name="$(cat "$r/name" 2>/dev/null)"
	case "$name" in
	*ext_5v_boost*|*usb_vbus*|*vbus*|*fp_vdd_vreg*|*vdd_ana*|*ldo14*)
		echo "$(basename "$r"): name=${name:-?} state=$(cat "$r/state" 2>/dev/null) users=$(cat "$r/num_users" 2>/dev/null) ua=$(cat "$r/microamps_requested" 2>/dev/null)"
		;;
	esac
done
ls -l /sys/class/typec /sys/class/usb_role 2>/dev/null || true
for u in /sys/class/usb_role/*; do
	[ -d "$u" ] || continue
	echo "$(basename "$u"): role=$(cat "$u/role" 2>/dev/null)"
done
for d in /sys/class/udc/*; do
	[ -d "$d" ] || continue
	echo "udc $(basename "$d"): state=$(cat "$d/state" 2>/dev/null) current_speed=$(cat "$d/current_speed" 2>/dev/null)"
done
for d in /sys/bus/usb/devices/*; do
	[ -r "$d/idVendor" ] || continue
	echo "usb $(basename "$d"): $(cat "$d/idVendor" 2>/dev/null):$(cat "$d/idProduct" 2>/dev/null) product=$(cat "$d/product" 2>/dev/null) speed=$(cat "$d/speed" 2>/dev/null)"
done
ls -l /sys/kernel/config/usb_gadget 2>/dev/null || true

echo
echo "===== audio ====="
cat /proc/asound/cards 2>/dev/null || true
cat /proc/asound/pcm 2>/dev/null || true
for c in /sys/class/sound/card*; do
	[ -d "$c" ] || continue
	echo "--- $c ---"
	ls -l "$c" 2>/dev/null | head -40
done
command -v amixer >/dev/null 2>&1 && amixer -c 0 controls 2>/dev/null | head -n 80 || true
dmesg 2>/dev/null | grep -Ei 'tas2557|wcd934|soundwire|slimbus|q6voice|q6afe|q6asm' | tail -n 80 || true

echo
echo "===== input / fingerprint ====="
grep -E 'Name=|Handlers=' /proc/bus/input/devices 2>/dev/null || true
ls -l /dev/input 2>/dev/null || true
ls -l /dev/fpc* /dev/goodix* /sys/class/fingerprint* 2>/dev/null || true

echo
echo "===== network / bluetooth ====="
for n in /sys/class/net/*; do
	[ -d "$n" ] || continue
	echo "$(basename "$n"): address=$(cat "$n/address" 2>/dev/null) operstate=$(cat "$n/operstate" 2>/dev/null)"
done
ls -l /sys/class/bluetooth 2>/dev/null || true

echo
echo "===== interrupts (soc buses) ====="
grep -Ei 'geni|qup|i2c|spi|cci|tlmm|thermal|cam|venus|adsp|cdsp|mss|ipa' /proc/interrupts 2>/dev/null | head -100 || true

echo
echo "===== done ====="
printf 'diagnostics saved to %s\n' "$OUT" >&2