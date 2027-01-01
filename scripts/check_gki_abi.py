#!/usr/bin/env python3
"""Validate Mi8 mainline-7.4 GKI-style module ABI infrastructure.

This does NOT claim official Android GKI/KMI certification. It verifies that
the 7.4 kernel keeps its mainline base while providing the GKI-style pieces:

  * MODVERSIONS + GENDWARFKSYMS export CRCs (vmlinux.symvers)
  * official android17-6.18 GKI base symbols (module_layout,
    __put_task_struct, utf8_data_table) are exported and visible in Image
  * MODULE_SIG + SHA-256 signed external probe module
  * module BTF / vermagic / __versions information in the probe .ko
  * probe __versions contains all GKI base symbols and every CRC matches
    vmlinux.symvers (module_layout, __put_task_struct, utf8_data_table)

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
import struct
import subprocess
import sys
import tempfile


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


def parse_elf_sections(path):
    """Return {section_name: bytes} for a little-endian ELF64 module."""
    data = open(path, "rb").read()
    if len(data) < 64 or data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
        return {}
    e_shoff = struct.unpack_from("<Q", data, 0x28)[0]
    e_shentsize, e_shnum, e_shstrndx = struct.unpack_from("<HHH", data, 0x3a)
    if not e_shoff or not e_shnum or e_shstrndx >= e_shnum:
        return {}
    headers = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        if off + 64 > len(data):
            return {}
        fields = struct.unpack_from("<IIQQQQIIQQ", data, off)
        headers.append(fields)
    str_off, str_size = headers[e_shstrndx][4], headers[e_shstrndx][5]
    shstr = data[str_off:str_off + str_size]
    sections = {}
    for fields in headers:
        name_idx, _type, _flags, _addr, sh_offset, sh_size = fields[:6]
        end = shstr.find(b"\0", name_idx)
        if end < 0:
            continue
        name = shstr[name_idx:end].decode("ascii", "replace")
        sections[name] = data[sh_offset:sh_offset + sh_size]
    return sections


def parse_modversions(section):
    """Parse struct modversion_info entries (u64 crc + char name[56])."""
    versions = {}
    ent = struct.Struct("<Q56s")
    for off in range(0, len(section) - ent.size + 1, ent.size):
        crc, raw = ent.unpack_from(section, off)
        name = raw.split(b"\0", 1)[0].decode("ascii", "replace")
        if name and crc:
            versions[name] = crc
    return versions


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", required=True)
    ap.add_argument("--symvers", required=True)
    ap.add_argument("--image", required=True)
    ap.add_argument("--module", required=True)
    ap.add_argument("--base", required=True)
    ap.add_argument("--db845c", default="")
    ap.add_argument("--pixel", default="")
    ap.add_argument("--signing-key", default="")
    ap.add_argument("--report", required=True)
    ap.add_argument("--kmi-out", default="")
    args = ap.parse_args()

    cfg = read_config(args.config)
    exports = parse_symvers(args.symvers)
    base_syms = parse_symbol_list(args.base)
    image = open(args.image, "rb").read()
    module = open(args.module, "rb").read()
    sections = readelf_sections(args.module)
    elf_sections = parse_elf_sections(args.module)
    modversions = parse_modversions(elf_sections.get("__versions", b""))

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
    sig_key = cfg.get("MODULE_SIG_KEY", "").strip('"')
    check(sig_key == "dipper-dev-signing.pem",
          "CONFIG_MODULE_SIG_KEY 使用固定可复现开发密钥", sig_key)
    check(b"dipper-builder@kernel-dipper" in image,
          "Image 含固定构建用户/主机串 dipper-builder@kernel-dipper")
    check(b"2027-01-01 00:00:00 UTC" in image,
          "Image 含固定 UTS 构建时间戳 2027-01-01 00:00:00 UTC")
    if args.signing_key:
        try:
            cert_der = subprocess.check_output(
                ["openssl", "x509", "-in", args.signing_key, "-outform", "DER"],
                stderr=subprocess.DEVNULL,
            )
        except (OSError, subprocess.CalledProcessError):
            cert_der = b""
        check(bool(cert_der) and cert_der in image,
              "Image 内嵌固定签名证书", os.path.basename(args.signing_key))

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
    section_btf = ".BTF" in sections
    section_modinfo = ".modinfo" in sections
    signed = b"~Module signature appended~\n" in module[-2048:]
    check(section_versions, "probe .ko 含 __versions 段")
    check(b"modversions" in module, "probe .ko vermagic 含 modversions")
    check(b"-MI8-7400" in module, "probe .ko vermagic 含 -MI8-7400")
    check(section_modinfo, "probe .ko 含 .modinfo 段")
    check(section_btf, "probe .ko 含 .BTF 段")
    check(".BTF.base" in sections, "probe .ko 含 .BTF.base 段")
    check(signed, "probe .ko 已追加模块签名")
    if signed and args.signing_key:
        marker = b"~Module signature appended~\n"
        trailer = module[-len(marker) - 12:-len(marker)]
        sig_len = struct.unpack(">I", trailer[8:12])[0]
        cms_ok = False
        detail = ""
        if 0 < sig_len < len(module) - len(marker) - 12:
            start = len(module) - len(marker) - 12 - sig_len
            cms_bytes = module[start:start + sig_len]
            content = module[:start]
            with tempfile.TemporaryDirectory() as td:
                cms_path = os.path.join(td, "sig.der")
                content_path = os.path.join(td, "content.bin")
                open(cms_path, "wb").write(cms_bytes)
                open(content_path, "wb").write(content)
                res = subprocess.run(
                    ["openssl", "cms", "-verify", "-binary", "-inform", "DER",
                     "-in", cms_path, "-content", content_path,
                     "-certfile", args.signing_key, "-noverify",
                     "-out", os.devnull],
                    stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                    text=True, check=False,
                )
                cms_ok = res.returncode == 0
                detail = res.stderr.strip().splitlines()[-1] if res.stderr.strip() else ""
        check(cms_ok, "probe CMS 签名使用固定证书验证通过",
              detail or os.path.basename(args.signing_key))
    report.append(
        f"probe __versions entries: {len(modversions)} "
        f"({', '.join(sorted(modversions))})"
    )
    for sym in base_syms:
        got = modversions.get(sym)
        want = exports.get(sym)
        check(got is not None and want is not None and got == want,
              f"probe __versions CRC 对齐 GKI base: {sym}",
              f"module={hex(got) if got is not None else 'missing'} "
              f"symvers={hex(want) if want is not None else 'missing'}")
    for name, crc in sorted(modversions.items()):
        want = exports.get(name)
        if want is not None:
            check(crc == want, f"probe __versions 全量 CRC 匹配: {name}",
                  f"module={hex(crc)} symvers={hex(want)}")
        else:
            check(False, f"probe __versions 符号在 vmlinux.symvers 中缺失: {name}")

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
