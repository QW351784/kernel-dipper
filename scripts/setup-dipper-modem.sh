#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
#
# 小米 8（dipper）modem / WLAN modem 固件平铺安装与检查脚本。
# 只复制文件、不做签名修改；默认从 Android 原厂 /vendor/firmware_mnt/image
# 读取。非原厂系统可传入含 mba.mbn / modem.mbn / wlanmdsp.mbn 的目录。
#
# 用法：
#   sudo scripts/setup-dipper-modem.sh [--source DIR] [--dest /lib/firmware]
#                                     [--single-modem] [--dry-run]
set -euo pipefail

SOURCE=/vendor/firmware_mnt/image
DEST=/lib/firmware
SINGLE_MODEM=0
DRY_RUN=0

usage() {
	cat <<'EOF'
Usage: setup-dipper-modem.sh [options]

Options:
  --source DIR      Firmware source directory (default: /vendor/firmware_mnt/image)
  --dest DIR        Destination firmware directory (default: /lib/firmware)
  --single-modem    Source has a single modem.mbn; install it as modem.mdt
  --dry-run         Print actions and validate files without copying
  -h, --help        Show this help

Required source files: mba.mbn, wlanmdsp.mbn, modemr.jsn, modemuw.jsn and
either modem.mdt + modem.b00..b28 (vendor split layout) or modem.mbn
(--single-modem). The script verifies sizes, copies files flat into --dest,
and prints the userspace services that still must run (qrtr-ns/rmtfs/tqftpserv).
EOF
}

while [ $# -gt 0 ]; do
	case "$1" in
	--source)
		[ $# -ge 2 ] || { echo "missing value for --source" >&2; exit 2; }
		SOURCE=$2
		shift 2
		;;
	--dest)
		[ $# -ge 2 ] || { echo "missing value for --dest" >&2; exit 2; }
		DEST=$2
		shift 2
		;;
	--single-modem)
		SINGLE_MODEM=1
		shift
		;;
	--dry-run)
		DRY_RUN=1
		shift
		;;
	-h|--help)
		usage
		exit 0
		;;
	*)
		echo "unknown option: $1" >&2
		usage >&2
		exit 2
		;;
	esac
done

die() {
	echo "ERROR: $*" >&2
	exit 1
}

[ -d "$SOURCE" ] || die "source directory not found: $SOURCE"
[ -r "$SOURCE/mba.mbn" ] || die "missing $SOURCE/mba.mbn"
[ -r "$SOURCE/wlanmdsp.mbn" ] || die "missing $SOURCE/wlanmdsp.mbn"

FILES=(mba.mbn wlanmdsp.mbn)
for f in modemr.jsn modemuw.jsn; do
	if [ -r "$SOURCE/$f" ]; then
		FILES+=("$f")
	else
		echo "WARN: optional firmware metadata $f not found" >&2
	fi
done

if [ "$SINGLE_MODEM" -eq 1 ]; then
	[ -r "$SOURCE/modem.mbn" ] || die "missing $SOURCE/modem.mbn"
	FILES+=(modem.mbn)
else
	[ -r "$SOURCE/modem.mdt" ] || die "missing $SOURCE/modem.mdt (use --single-modem for modem.mbn layout)"
	FILES+=(modem.mdt)
	found_split=0
	for i in $(seq -w 0 28); do
		f="modem.b$i"
		if [ -r "$SOURCE/$f" ]; then
			FILES+=("$f")
			found_split=1
		fi
	done
	[ "$found_split" -eq 1 ] || die "no modem.b00..b28 files found next to modem.mdt"
fi

# Size sanity checks seen on dipper vendor firmware.
check_min_size() {
	local file=$1 min=$2 size
	size=$(stat -c %s "$file" 2>/dev/null || stat -f %z "$file")
	[ "$size" -ge "$min" ] || die "$file is unexpectedly small ($size < $min bytes)"
}
check_min_size "$SOURCE/mba.mbn" 200000
check_min_size "$SOURCE/wlanmdsp.mbn" 3000000
if [ "$SINGLE_MODEM" -eq 1 ]; then
	check_min_size "$SOURCE/modem.mbn" 50000000
else
	check_min_size "$SOURCE/modem.mdt" 100000
fi

echo "source: $SOURCE"
echo "dest:   $DEST"
printf 'files:  %s\n' "${FILES[*]}"

if [ "$DRY_RUN" -eq 1 ]; then
	echo "dry-run: validation passed; nothing copied"
	exit 0
fi

install -d "$DEST"
for f in "${FILES[@]}"; do
	if [ "$SINGLE_MODEM" -eq 1 ] && [ "$f" = modem.mbn ]; then
		install -m 0644 "$SOURCE/$f" "$DEST/modem.mdt"
		echo "installed modem.mbn -> $DEST/modem.mdt"
		for i in $(seq -w 0 28); do
			rm -f "$DEST/modem.b$i"
		done
	else
		install -m 0644 "$SOURCE/$f" "$DEST/$f"
		echo "installed $f"
	fi
done

# Remove stale split images when switching from split to single layout is
# already handled above; when installing split layout remove an old single file
# only if it is not also the current modem.mdt (it is copied as modem.mdt).
if [ "$SINGLE_MODEM" -eq 0 ] && [ -f "$DEST/modem.mbn" ]; then
	rm -f "$DEST/modem.mbn"
fi

cat <<EOF

Firmware installed flat in $DEST.

Kernel side is already built in (MSS remoteproc, QRTR, RMTFS, ath10k WCN3990).
Userspace services still required so modem/WiFi can finish booting:
  - qrtr-ns      (QRTR name server)
  - rmtfs        (efs file service over /dev/rmtfs)
  - tqftpserv    (serves wlanmdsp.mbn to modem)

Check after reboot:
  for r in /sys/class/remoteproc/remoteproc*; do
    echo "\$r: \$(cat "\$r/name" 2>/dev/null) \$(cat "\$r/state" 2>/dev/null)"
  done
  dmesg | grep -Ei 'mss|q6v5|modem|rmtfs|qrtr|ipa|wcn3990|ath10k'
  ls -l /dev/qrtr* /dev/rmtfs* 2>/dev/null
EOF