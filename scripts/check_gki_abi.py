#!/usr/bin/env python3
"""Validate Mi8 mainline-7.4 GKI-style module ABI infrastructure.

This does NOT claim official Android GKI/KMI certification. It verifies that
the 7.4 kernel keeps its mainline base while providing the GKI-style pieces:

  * MODVERSIONS + GENDWARFKSYMS export CRCs (vmlinux.symvers)
  * official android17-6.18 GKI base symbols (module_layout,
    __put_task_struct, utf8_data_table) are exported and visible in Image
  * MODULE_SIG + SHA-256 signed external probe module
  * module BTF / vermagic / __versions information in the probe .ko

The official db845c/pixel symbol lists are used as informational KMI name
coverage references. Their CRCs/type graphs belong to android17-6.18 and are
not binary-compatible with this 7.4 kernel.

Usage:
  python3 scripts/check_gki_abi.py \
    --config /tmp/gki.config \
    --symvers kernel/vmlinux.symvers \
    --image kernel/arch/arm64/boot/Image \
    --module gki/probe/gki_probe.ko \
    --base gki/android17-6.18/aarch64/symbols/base \
    --db845c gki/android17-6.18/aarch64/symbols/db845c \
    --pixel gki/android17-6.18/aarch64/symbols/pixel \
    --report gki-abi-report.txt --kmi-out kmi-symbols.txt
"""
import argparse
import os
import subprocess
import sys


def read_config(path):
    cfg = {}
    with open(path, errors="replace") as f:
        for line in f:
            line = line.strip()
            if line.startswith("CONFIG_") and "=" in line:
                k, v = line.split("=", 1)
                cfg[k[len("CONFIG_"):]] = v
    return cfg


def parse_symbol_list(path):
    syms = []
    with open(path, errors="replace") as f:
        for line in f:
            s = line.strip()
            if not s or s.startswith("#") or s.startswith("["):
                continue
            syms.append(s)
    return syms


def parse_symvers(path):
    exports = {}
    with open(path, errors="replace") as f:
        for line in f:
            parts = line.split()
            if len(parts) < 2 or not parts[0].startswith("0x"):
                continue
            try:
                crc = int(parts[0], 16)
            except ValueError:
                continue
            exports[parts[1]] = crc
    return exports


def readelf_sections(module):
    try:
        out = subprocess.run(
            ["readelf", "-SW", module],
            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            text=True, check=False,
        ).stdout
        return out
    except OSError:
        return ""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", required=True)
    ap.add_argument("--symvers", required=True)
    ap.add_argument("--image", required=True)
    ap.add_argument("--module", required=True)
    ap.add_argument("--base", required=True)
    ap.add_argument("--db845c", default="")
    ap.add_argument("--pixel", default="")
    ap.add_argument("--report", required=True)
    ap.add_argument("--kmi-out", default="")
    args = ap.parse_args()

    cfg = read_config(args.config)
    exports = parse_symvers(args.symvers)
    base_syms = parse_symbol_list(args.base)
    image = open(args.image, "rb").read()
    module = open(args.module, "rb").read()
    sections = readelf_sections(args.module)

    failed = 0
    report = []

    def check(cond, label, detail=""):
        nonlocal failed
        line = ("[PASS] " if cond else "[FAIL] ") + label
        if detail:
            line += " -- " + detail
        report.append(line)
        print(line)
        if not cond:
            failed += 1

    report.append("Mi8 mainline-7.4 GKI-style module ABI report")
    report.append("scope: Linux 7.4 mainline kept; NOT official Android GKI certification")
    report.append("")

    required = {
        "MODULES": "y",
        "MODULE_UNLOAD": "y",
        "MODVERSIONS": "y",
        "GENDWARFKSYMS": "y",
        "MODULE_SIG": "y",
        "MODULE_SIG_ALL": "y",
        "MODULE_SIG_SHA256": "y",
        "DEBUG_INFO_BTF": "y",
        "DEBUG_INFO_BTF_MODULES": "y",
        "MODULE_ALLOW_BTF_MISMATCH": "y",
    }
    for k, want in required.items():
        got = cfg.get(k, "unset")
        check(got == want, f"CONFIG_{k}={want}", f"实际={got}")

    localver = cfg.get("LOCALVERSION", "").strip('"')
    check("MI8-7400" in localver, "CONFIG_LOCALVERSION 含 MI8-7400", localver)

    report.append("")
    report.append(f"exported symbols in vmlinux.symvers: {len(exports)}")
    check(len(exports) >= 1000, "vmlinux.symvers 导出符号数 >= 1000", str(len(exports)))

    base_ok = 0
    for sym in base_syms:
        present = sym in exports
        crc_ok = present and exports[sym] != 0
        in_image = sym.encode() in image
        check(present and crc_ok, f"GKI base 符号导出 CRC: {sym}",
              f"crc={hex(exports[sym]) if present else 'missing'}")
        check(in_image, f"Image 含 GKI base 符号名: {sym}")
        if present and crc_ok and in_image:
            base_ok += 1
    report.append(f"GKI base symbols complete: {base_ok}/{len(base_syms)}")

    report.append("")
    for label, path in (("db845c", args.db845c), ("pixel", args.pixel)):
        if not path:
            continue
        if not os.path.exists(path):
            report.append(f"{label}: reference list missing ({path})")
            continue
        ref = parse_symbol_list(path)
        covered = [s for s in ref if s in exports]
        missing = [s for s in ref if s not in exports]
        pct = (100.0 * len(covered) / len(ref)) if ref else 0.0
        report.append(
            f"{label} android17-6.18 symbol-name coverage: "
            f"{len(covered)}/{len(ref)} ({pct:.1f}%)"
        )
        if missing:
            report.append(
                f"{label} missing sample: " + ", ".join(missing[:25])
            )
        # Informational only: official android17-6.18 CRCs/type graph differ.
        report.append(f"[INFO] {label} 名称覆盖仅作对齐参考，不代表 ABI 二进制兼容")

    report.append("")
    # Probe module checks
    section_versions = "__versions" in sections
    section_btf = ".BTF" in sections or ".BTF.base" in sections
    section_modinfo = ".modinfo" in sections
    signed = b"~Module signature appended~\n" in module[-2048:]
    check(section_versions, "probe .ko 含 __versions 段")
    check(b"modversions" in module, "probe .ko vermagic 含 modversions")
    check(b"module_layout" in module, "probe .ko 含 module_layout 版本依赖")
    check(b"-MI8-7400" in module, "probe .ko vermagic 含 -MI8-7400")
    check(section_modinfo, "probe .ko 含 .modinfo 段")
    check(signed, "probe .ko 已追加模块签名")
    report.append(
        f"probe BTF section: {'yes' if section_btf else 'no'} "
        f"(CONFIG_DEBUG_INFO_BTF_MODULES={cfg.get('DEBUG_INFO_BTF_MODULES', 'unset')})"
    )

    if args.kmi_out:
        with open(args.kmi_out, "w") as f:
            for name in sorted(exports):
                f.write(name + "\n")
        report.append(f"KMI symbol list written: {args.kmi_out} ({len(exports)} symbols)")

    report.append("")
    report.append(f"RESULT: FAILED={failed}")
    text = "\n".join(report) + "\n"
    with open(args.report, "w") as f:
        f.write(text)
    print(text)
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
