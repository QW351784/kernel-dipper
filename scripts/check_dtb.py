#!/usr/bin/env python3
"""校验小米8 (dipper) 7.4 内核 DTB 里的关键驱动节点。

用法: python3 scripts/check_dtb.py arch/arm64/boot/dts/qcom/sdm845-xiaomi-mi8-dipper.dtb

背景：以前在反编译出来的 DTS 文本里 grep 标签名（如 spmi_haptics、
pm8941_resin、mss-pil）永远查不到——DTB 里只有节点名和 compatible 字符串，
label 不会进 DTB。这个脚本直接解析 DTB 二进制，按节点路径/compatible/属性
逐项断言，避免再出现“节点明明在、报告却写 0”的误判。
"""
import struct
import sys

FDT_MAGIC = 0xD00DFEED
FDT_BEGIN_NODE = 0x1
FDT_END_NODE = 0x2
FDT_PROP = 0x3
FDT_NOP = 0x4
FDT_END = 0x9


def parse_fdt(path):
    data = open(path, "rb").read()
    (magic, totalsize, off_struct, off_strings, off_rsv, version,
     last_comp, bootcpu, size_strings, size_struct) = struct.unpack(
        ">10I", data[:40])
    if magic != FDT_MAGIC:
        raise SystemExit(f"{path}: bad FDT magic {magic:#x}")

    strings = data[off_strings:off_strings + size_strings]
    pos = off_struct
    end = off_struct + size_struct
    stack = []
    nodes = []
    cur = None

    while pos < end:
        tok, = struct.unpack(">I", data[pos:pos + 4])
        pos += 4
        if tok == FDT_BEGIN_NODE:
            nul = data.index(b"\0", pos)
            name = data[pos:nul].decode("utf-8", "replace")
            pos = (nul + 4) & ~3
            parent = stack[-1]["path"] if stack else ""
            node = {"path": parent + "/" + name, "props": {}}
            nodes.append(node)
            stack.append(node)
            cur = node
        elif tok == FDT_END_NODE:
            if stack:
                stack.pop()
            cur = stack[-1] if stack else None
        elif tok == FDT_PROP:
            plen, nameoff = struct.unpack(">II", data[pos:pos + 8])
            pos += 8
            snul = strings.index(b"\0", nameoff)
            pname = strings[nameoff:snul].decode("utf-8", "replace")
            val = data[pos:pos + plen]
            pos = (pos + plen + 3) & ~3
            if cur is not None:
                cur["props"][pname] = val
        elif tok == FDT_NOP:
            continue
        elif tok == FDT_END:
            break
    return nodes


def sval(node, prop):
    """字符串属性 -> str；字符串列表属性用 \0 分隔，取第一个非空串。"""
    v = node["props"].get(prop)
    if v is None:
        return None
    return v.rstrip(b"\0").split(b"\0")[0].decode("utf-8", "replace")


def slist(node, prop):
    v = node["props"].get(prop)
    if v is None:
        return []
    return [x.decode("utf-8", "replace") for x in v.rstrip(b"\0").split(b"\0") if x]


def u32s(node, prop):
    v = node["props"].get(prop)
    if v is None:
        return []
    n = len(v) // 4
    return list(struct.unpack(">%dI" % n, v[:n * 4]))


def status(node):
    return sval(node, "status") or "okay"


class Checker:
    def __init__(self, nodes):
        self.nodes = nodes
        self.failed = 0
        self.passed = 0

    def find_path(self, suffix):
        hits = [n for n in self.nodes if n["path"].endswith(suffix)]
        return hits[-1] if hits else None

    def find_compat(self, compat):
        hits = [n for n in self.nodes if compat in slist(n, "compatible")]
        return hits[-1] if hits else None

    def ok(self, cond, label, detail=""):
        mark = "PASS" if cond else "FAIL"
        if cond:
            self.passed += 1
        else:
            self.failed += 1
        print(f"[{mark}] {label}" + (f" -- {detail}" if detail else ""))

    def expect_node(self, label, path=None, compat=None, want_okay=True):
        node = None
        if path:
            node = self.find_path(path)
        if node is None and compat:
            node = self.find_compat(compat)
        self.ok(node is not None, label + " 节点存在",
                node["path"] if node else "未找到")
        if node is not None and want_okay:
            self.ok(status(node) == "okay", label + " status=okay",
                    status(node))
        return node

    def expect_prop(self, node, prop, non_empty=True, label=None):
        label = label or prop
        if node is None:
            self.ok(False, label + " 属性存在", "节点不存在")
            return None
        self.ok(prop in node["props"] and (not non_empty or len(node["props"][prop]) > 0),
                label + " 属性存在", repr(sval(node, prop)) if prop in node["props"] else "缺失")
        return node["props"].get(prop)

    def expect_value(self, cond, label, detail=""):
        self.ok(cond, label, detail)


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    nodes = parse_fdt(sys.argv[1])
    ck = Checker(nodes)

    root = nodes[0]
    ck.ok("Dipper" in (sval(root, "model") or ""), "model 是小米8 (Dipper)",
          sval(root, "model"))
    ck.ok("xiaomi,dipper" in slist(root, "compatible"), "compatible 含 xiaomi,dipper",
          ",".join(slist(root, "compatible")))

    # 1. 震动：PMI8998 SPMI haptics
    n = ck.expect_node("haptics", compat="qcom,spmi-haptics")
    if n:
        ck.expect_value(u32s(n, "qcom,wave-play-rate-us") == [4878],
                        "haptics wave-play-rate-us=4878",
                        str(u32s(n, "qcom,wave-play-rate-us")))

    # 2. PM8941 resin（音量下键）
    n = ck.expect_node("resin", path="/pon@800/resin", compat="qcom,pm8941-resin")
    if n:
        ck.expect_value(u32s(n, "linux,code") == [114],
                        "resin linux,code=KEY_VOLUMEDOWN(114)",
                        str(u32s(n, "linux,code")))
    if n:
        ck.expect_value(sval(n, "label") == "volume_down", "resin label=volume_down",
                        sval(n, "label"))
    n = ck.expect_node("pwrkey", path="/pon@800/pwrkey", compat="qcom,pm8941-pwrkey")

    # 3. MSS：固件名（remoteproc@4080000）
    n = ck.expect_node("mss remoteproc", path="/remoteproc@4080000")
    if n:
        fw = slist(n, "firmware-name")
        ck.expect_value("mba.mbn" in fw and "modem.mdt" in fw,
                        "mss firmware-name = mba.mbn + modem.mdt", str(fw))
    ck.ok(ck.find_compat("qcom,sdm845-mss-pil") is not None,
          "mss-pil compatible 存在", "qcom,sdm845-mss-pil")

    # 3b. WCN3990 WiFi（SNOC）+ 蓝牙；Mi 8 没有 QCA6174，PCIe0 必须关闭
    wifi = ck.find_compat("qcom,wcn3990-wifi")
    ck.ok(wifi is not None and status(wifi) == "okay",
          "wifi qcom,wcn3990-wifi status=okay",
          f"{wifi['path']} status={status(wifi)}" if wifi else "未找到")
    if wifi:
        for prop in ("vdd-0.8-cx-mx-supply", "vdd-1.8-xo-supply",
                     "vdd-1.3-rfa-supply", "vdd-3.3-ch0-supply"):
            ck.expect_prop(wifi, prop)
        ck.ok("qcom,snoc-host-cap-skip-quirk" in wifi["props"],
              "wifi qcom,snoc-host-cap-skip-quirk 属性存在（布尔属性）",
              str("qcom,snoc-host-cap-skip-quirk" in wifi["props"]))
    bt = ck.find_compat("qcom,wcn3990-bt")
    ck.ok(bt is not None and status(bt) == "okay",
          "bluetooth qcom,wcn3990-bt status=okay",
          f"{bt['path']} status={status(bt)}" if bt else "未找到")
    if bt:
        for prop in ("vddio-supply", "vddxo-supply", "vddrf-supply",
                     "vddch0-supply", "max-speed"):
            ck.expect_prop(bt, prop)
    pcies = [n for n in nodes if "qcom,pcie-sdm845" in slist(n, "compatible")]
    ck.ok(len(pcies) >= 2 and all(status(n) == "disabled" for n in pcies),
          "所有 PCIe 控制器 disabled（Mi 8 走 WCN3990 SNOC，非 QCA6174 PCIe）",
          str([(n["path"], status(n)) for n in pcies]))
    pcie_phys = [n for n in nodes if "qcom,sdm845-qmp-pcie-phy" in slist(n, "compatible")]
    ck.ok(pcie_phys and all(status(n) == "disabled" for n in pcie_phys),
          "PCIe0 QMP PHY disabled",
          str([(n["path"], status(n)) for n in pcie_phys]))

    # 4. 音频：WCD9340 MBHC 阈值 + 路由
    n = ck.expect_node("wcd9340", compat="slim217,250")
    if n:
        hs = u32s(n, "qcom,mbhc-headset-vthreshold-microvolt")
        hp = u32s(n, "qcom,mbhc-headphone-vthreshold-microvolt")
        btn = u32s(n, "qcom,mbhc-buttons-vthreshold-microvolt")
        ck.ok(hs == [1700000], "wcd9340 mbhc-headset-vthreshold=1700000", str(hs))
        ck.ok(hp == [50000], "wcd9340 mbhc-headphone-vthreshold=50000", str(hp))
        ck.ok(len(btn) == 8 and btn[0] == 112000 and btn[1] == 220000 and btn[2] == 437000,
              "wcd9340 mbhc-buttons-vthreshold (8 项)", str(btn))
        ck.expect_value(slist(n, "pinctrl-names") == ["default"],
                        "wcd9340 pinctrl-names=default",
                        str(slist(n, "pinctrl-names")))
        ck.ok(len(u32s(n, "pinctrl-0")) == 2,
              "wcd9340 pinctrl-0 同时包含 IRQ(gpio54) 与 reset(gpio64)",
              str(u32s(n, "pinctrl-0")))
    snd = ck.find_path("/sound")
    routes = slist(snd, "audio-routing") if snd else []
    if snd:
        pairs = [(routes[i], routes[i + 1]) for i in range(0, len(routes) - 1, 2)]
        ck.ok(("AMIC1", "MIC BIAS4") in pairs and ("AMIC2", "MIC BIAS2") in pairs and
              ("AMIC3", "MIC BIAS1") in pairs,
              "audio-routing 小米8 mic bias 走线", f"{len(pairs)} 对")
        need = [(f"ADC{i}", "MCLK") for i in (1, 2, 3)] + \
               [(f"AMIC{i}", "MCLK") for i in (1, 2, 3)]
        ck.ok(all(p in pairs for p in need),
              "audio-routing 含 ADC1..3/AMIC1..3 MCLK",
              f"{sum(p in pairs for p in need)}/6")

    # 5. 触摸屏：FTS5
    n = ck.expect_node("touchscreen", path="/touchscreen@49")
    if n:
        comp = slist(n, "compatible")
        ck.ok("st,stmfts5" in comp, "touch compatible=st,stmfts5", ",".join(comp))
        ck.expect_prop(n, "reset-gpios")
        ck.ok(u32s(n, "touchscreen-size-x") == [1080] and
              u32s(n, "touchscreen-size-y") == [2248],
              "touch touchscreen-size 1080x2248",
              f"{u32s(n, 'touchscreen-size-x')}x{u32s(n, 'touchscreen-size-y')}")
        mask = n["props"].get("st,active-scan-mask")
        ck.expect_value(mask == b"\x01",
                        "touch active-scan-mask=0x01 (避免 Mi8 固件 0xff 锁死)",
                        repr(mask))
        ck.expect_value(slist(n, "pinctrl-names") == ["default", "sleep"],
                        "touch pinctrl-names = default/sleep",
                        str(slist(n, "pinctrl-names")))
        ck.expect_prop(n, "pinctrl-0")
        ck.expect_prop(n, "pinctrl-1")
    ck.ok(ck.find_path("/ts-active-state") is not None and
          ck.find_path("/ts-int-suspend-state") is not None and
          ck.find_path("/ts-reset-suspend-state") is not None,
          "touch pinctrl state 节点存在",
          "ts-active-state / ts-int-suspend-state / ts-reset-suspend-state")

    panel = ck.expect_node("display panel", compat="samsung,ea8074")
    if panel:
        ck.ok(status(panel) == "okay", "display panel status=okay", status(panel))
        prst = u32s(panel, "reset-gpios")
        ck.ok(len(prst) == 3 and prst[1] == 6,
              "display panel reset-gpios=TLMM6", str(prst))
        ck.expect_value(slist(panel, "pinctrl-names") == ["default"],
                        "display panel pinctrl-names=default",
                        str(slist(panel, "pinctrl-names")))
        esdg = u32s(panel, "esd-gpios")
        ck.ok(len(esdg) == 3 and esdg[1] == 52 and (esdg[2] & 1) == 1,
              "display panel esd-gpios=TLMM52 ACTIVE_LOW", str(esdg))
        ck.expect_value(len(u32s(panel, "pinctrl-0")) == 2,
                        "display panel pinctrl-0 同时包含 reset(gpio6) 与 ESD(gpio52)",
                        str(u32s(panel, "pinctrl-0")))
        ck.ok(ck.find_path("/panel-esd-default-state") is not None or
              any("panel-esd-default-state" in n["path"] for n in nodes),
              "display panel ESD pinctrl state 节点存在",
              "panel-esd-default-state")
        ck.expect_prop(panel, "pinctrl-0")
        ck.expect_prop(panel, "vci-supply")
        ck.ok("backlight" not in panel["props"],
              "display panel 无外部 backlight phandle（使用 DCS 亮度 0..1023）",
              str(slist(panel, "backlight")))
        wled = ck.find_compat("qcom,pmi8998-wled")
        ck.ok(wled is not None and status(wled) == "disabled",
              "pmi8998_wled status=disabled（本板无 WLED 灯串）",
              (wled["path"] + " " + status(wled)) if wled else "未找到")

    # 6. NFC：PN553
    n = ck.expect_node("nfc", compat="nxp,nxp-nci-i2c")
    if n:
        comp = slist(n, "compatible")
        ck.ok("nxp,pn553" in comp, "nfc compatible 含 nxp,pn553", ",".join(comp))
        ck.expect_prop(n, "enable-gpios")
        ck.expect_prop(n, "firmware-gpios")
        ck.expect_prop(n, "pinctrl-0")
        ck.expect_prop(n, "pinctrl-1")
    ck.ok(ck.find_path("/nfc-default-state") is not None and
          ck.find_path("/nfc-sleep-state") is not None,
          "nfc pinctrl state 节点存在", "nfc-default-state / nfc-sleep-state")

    # 7. 摄像头链路：四颗 sensor + VCM + csiphy
    for c in ["sony,imx363", "samsung,s5k3m3", "samsung,s5k3t1", "ovti,ov7251"]:
        ck.expect_node("camera " + c, compat=c)
    ak = [n for n in nodes if "asahi-kasei,ak7372" in slist(n, "compatible")]
    ck.ok(len(ak) >= 2, "VCM ak7372 节点数 >= 2", str(len(ak)))
    ois = ck.expect_node("OIS rohm,bu63164", compat="rohm,bu63164")
    if ois:
        ck.expect_value("/i2c-bus@0/" in ois["path"] and
                        u32s(ois, "reg") == [0x0e],
                        "BU63164 OIS 挂在 CCI0 地址 0x0e",
                        f"{ois['path']} reg={u32s(ois, 'reg')}")
        ck.expect_prop(ois, "vdd-supply")
        ck.expect_prop(ois, "clocks")
        ck.expect_value(u32s(ois, "clock-frequency") == [24000000],
                        "BU63164 OIS clock-frequency=24MHz",
                        str(u32s(ois, "clock-frequency")))
        ck.expect_prop(ois, "nvmem-cells")
        ck.expect_value(slist(ois, "nvmem-cell-names") == ["module-vendor"],
                        "BU63164 OIS nvmem-cell-names=module-vendor",
                        str(slist(ois, "nvmem-cell-names")))
        ck.expect_value("firmware-name" not in ois["props"],
                        "BU63164 OIS 未写死 firmware-name（按模组自动选择）",
                        sval(ois, "firmware-name") or "无")
    eeprom = ck.expect_node("rear camera EEPROM", compat="xiaomi,dipper-rear-eeprom")
    if eeprom:
        ck.expect_value("/i2c-bus@0/" in eeprom["path"] and
                        u32s(eeprom, "reg") == [0x50],
                        "主摄 EEPROM 挂在 CCI0 地址 0x50",
                        f"{eeprom['path']} reg={u32s(eeprom, 'reg')}")
        ck.expect_value("read-only" in eeprom["props"],
                        "主摄 EEPROM read-only", "read-only 缺失")
        ck.expect_prop(eeprom, "vcc-supply")
        ck.expect_value(u32s(eeprom, "size") == [8192],
                        "主摄 EEPROM size=8192",
                        str(u32s(eeprom, "size")))
        layout = ck.find_path("/nvmem-layout")
        ck.ok(layout is not None and
              sval(layout, "compatible") == "fixed-layout",
              "主摄 EEPROM nvmem-layout fixed-layout",
              layout["path"] if layout else "未找到")
        cal = ck.find_path("/nvmem-layout/calibration@1eb0")
        ck.ok(cal is not None and u32s(cal, "reg") == [0x1eb0, 0x3c],
              "BU64753 校准 cell = 0x1eb0 长度 60",
              str(u32s(cal, "reg")) if cal else "未找到")
        vendor = ck.find_path("/nvmem-layout/vendor-id@1")
        ck.ok(vendor is not None and u32s(vendor, "reg") == [1, 1],
              "相机模组 vendor-id cell = offset 1 长度 1",
              str(u32s(vendor, "reg")) if vendor else "未找到")
    vcm = ck.expect_node("VCM rohm,bu64753", compat="rohm,bu64753")
    if vcm:
        ck.expect_value("/i2c-bus@0/" in vcm["path"] and
                        u32s(vcm, "reg") == [0x76],
                        "BU64753 挂在 CCI0 地址 0x76",
                        f"{vcm['path']} reg={u32s(vcm, 'reg')}")
        ck.expect_prop(vcm, "vcc-supply")
        ck.expect_prop(vcm, "vio-supply")
        ck.expect_prop(vcm, "nvmem-cells")
        ck.expect_value(slist(vcm, "nvmem-cell-names") == ["calibration"],
                        "BU64753 nvmem-cell-names=calibration",
                        str(slist(vcm, "nvmem-cell-names")))
    camss = ck.find_path("/camss@acb3000")
    ck.ok(camss is not None and status(camss) == "okay", "camss status=okay",
          camss["path"] if camss else "未找到")
    ports = [n for n in nodes if "/camss@acb3000/ports/port@" in n["path"]]
    ck.ok(len(ports) >= 4, "camss ports 数 >= 4 (csiphy0..3)", str(len(ports)))
    for i in range(4):
        ep = ck.find_path(f"/camss@acb3000/ports/port@{i}/endpoint")
        ck.ok(ep is not None and u32s(ep, "bus-type") == [4],
              f"csiphy{i} endpoint bus-type=4 (CSI2 D-PHY)",
              str(u32s(ep, "bus-type")) if ep else "未找到")
    ep3 = ck.find_path("/camss@acb3000/ports/port@3/endpoint")
    ck.ok(ep3 is not None and u32s(ep3, "data-lanes") == [0],
          "csiphy3 data-lanes=[0]（OV7251 物理 D0）",
          str(u32s(ep3, "data-lanes")) if ep3 else "未找到")
    ov = ck.find_compat("ovti,ov7251")
    ov_gpios = u32s(ov, "enable-gpios") if ov else []
    ck.ok(ov is not None and len(ov_gpios) == 3 and ov_gpios[1] == 25 and
          ov_gpios[2] == 0 and "reset-gpios" not in ov["props"],
          "ov7251 enable-gpios=TLMM25 ACTIVE_HIGH 且无 reset-gpios",
          str(ov_gpios) if ov else "未找到")
    ck.ok(ov is not None and "/i2c-bus@1/" in ov["path"] and u32s(ov, "reg") == [0x60],
          "ov7251 挂在 CCI1 地址 0x60",
          f"{ov['path']} reg={u32s(ov, 'reg')}" if ov else "未找到")
    ov_ep = ck.find_path("/soc@0/cci@ac4a000/i2c-bus@1/camera@60/port/endpoint")
    ck.ok(ov_ep is not None and u32s(ov_ep, "data-lanes") == [0],
          "ov7251 sensor endpoint data-lanes=[0]",
          str(u32s(ov_ep, "data-lanes")) if ov_ep else "未找到")
    for prop in ("vdddo-supply", "vddd-supply", "vdda-supply"):
        ck.expect_prop(ov, prop)
    ck.ok(ov is not None and sval(ov, "clock-names") == "xclk" and
          u32s(ov, "assigned-clock-rates") == [24000000],
          "ov7251 xclk=24MHz",
          f"clock-names={sval(ov, 'clock-names') if ov else '-'} rates={u32s(ov, 'assigned-clock-rates') if ov else '-'}")
    lf = u32s(ov_ep, "link-frequencies") if ov_ep else []
    ck.ok(bool(lf) and lf[-1] == 240000000,
          "ov7251 link-frequencies 含 240MHz",
          str(lf) if ov_ep else "未找到")
    for compat, bus, addr in [("sony,imx363", 0, 0x1a),
                              ("samsung,s5k3t1", 0, 0x2d),
                              ("samsung,s5k3m3", 1, 0x10)]:
        n = ck.find_compat(compat)
        ck.ok(n is not None and f"/i2c-bus@{bus}/" in n["path"] and
              u32s(n, "reg") == [addr],
              f"{compat} 挂在 CCI{bus} 地址 {addr:#x}",
              f"{n['path']} reg={u32s(n, 'reg')}" if n else "未找到")
    for compat, want in [("sony,imx363", 1), ("samsung,s5k3m3", 1),
                         ("samsung,s5k3t1", 0), ("ovti,ov7251", 0)]:
        n = ck.find_compat(compat)
        ck.ok(n is not None and u32s(n, "orientation") == [want],
              f"{compat} orientation={want} ({'后摄' if want else '前摄'})",
              str(u32s(n, "orientation")) if n else "未找到")
    for compat, pin in [("sony,imx363", 119), ("samsung,s5k3m3", 43),
                        ("samsung,s5k3t1", 104)]:
        n = ck.find_compat(compat)
        rst = u32s(n, "reset-gpios") if n else []
        ck.ok(n is not None and len(rst) == 3 and rst[1] == pin,
              f"{compat} reset-gpios=TLMM{pin}", str(rst) if n else "未找到")
    # p0 / board 55 摄像头与显示/指纹供电引脚
    must_pinctrl = {
        "cam-iovdd-regulator", "cam0-vana-1p8-regulator",
        "camera-ois-regulator", "actuator-rear-regulator",
        "actuator-rear-aux-regulator", "disp-vddio-regulator",
        "disp-vci-regulator", "fp-vdd-regulator",
    }
    for node_name, pin in [
        ("camera-vdig-ldo-regulator", 99), ("cam-iovdd-regulator", 75),
        ("cam0-avdd-regulator", 40), ("cam0-dvdd-regulator", 11),
        ("cam0-vana-1p8-regulator", 12), ("cam1-avdd-regulator", 121),
        ("cam1-dvdd-regulator", 39), ("cam1-vio-regulator", 36),
        ("cam2-avdd-regulator", 80), ("cam2-dvdd-regulator", 9),
        ("ir-vana-regulator", 44), ("camera-ir-ldo-regulator", 22),
        ("camera-ois-regulator", 50), ("actuator-rear-regulator", 26),
        ("actuator-rear-aux-regulator", 21), ("disp-vddio-regulator", 23),
        ("disp-vci-regulator", 35), ("fp-vdd-regulator", 94),
    ]:
        n = ck.expect_node(node_name, path="/" + node_name)
        if n:
            g = u32s(n, "gpio")
            ck.ok(len(g) == 3 and g[1] == pin, f"{node_name} gpio={pin}", str(g))
            if node_name in must_pinctrl:
                ck.expect_prop(n, "pinctrl-0")
                ck.expect_value(slist(n, "pinctrl-names") == ["default"],
                                f"{node_name} pinctrl-names=default",
                                str(slist(n, "pinctrl-names")))
            if node_name == "disp-vci-regulator":
                ck.expect_value("regulator-always-on" not in n["props"],
                                "disp-vci-regulator 由面板驱动按需使能（非 always-on）",
                                "含 regulator-always-on" if "regulator-always-on" in n["props"] else "ok")
    for state_node, want_pins in [
        ("cam-iovdd-default-state/vio", {"gpio75"}),
        ("cam0-vana-default-state", {"gpio12"}),
        ("cam-act-default-state", {"gpio26", "gpio21", "gpio50"}),
        ("disp-vddio-default-state", {"gpio23"}),
        ("disp-vci-default-state", {"gpio35"}),
        ("fp-vdd-default-state", {"gpio94"}),
        ("panel-reset-default-state", {"gpio6"}),
        ("wcd9340-reset-default-state", {"gpio64"}),
        ("tas2557-default-state", {"gpio76"}),
        ("icm20690-default-state", {"gpio118"}),
    ]:
        st = ck.expect_node(state_node, path="/" + state_node)
        if st:
            pins = set(slist(st, "pins"))
            ck.ok(want_pins <= pins, f"{state_node} pins={','.join(sorted(want_pins))}",
                  str(sorted(pins)))
    tas = ck.find_compat("ti,tas2557")
    ck.ok(tas is not None, "TAS2557 外放节点存在",
          tas["path"] if tas else "未找到")
    lpg = ck.find_compat("qcom,pmi8998-lpg")
    ck.ok(lpg is not None, "LPG 通知灯节点存在",
          lpg["path"] if lpg else "未找到")
    if lpg:
        ck.ok(status(lpg) == "okay", "LPG 通知灯 status=okay", status(lpg))
        prefix = lpg["path"] + "/"
        leds = [n for n in nodes
                if n["path"].startswith(prefix) and
                n["path"].count("/") == lpg["path"].count("/") + 1]
        ck.ok(len(leds) == 1,
              "LPG 只启用一个通知灯通道节点（不要建 3/4/5 三色 RGB）",
              str([n["path"].rsplit("/", 1)[-1] for n in leds]))
        led = next((n for n in leds
                    if n["path"].endswith("/led@5")), None)
        ck.ok(led is not None, "白色通知灯使用 LPG 通道 5（官方 red_led -> pwm_5）",
              led["path"] if led else "未找到")
        if led:
            ck.ok(u32s(led, "reg") == [5], "LPG led@5 reg=5",
                  str(u32s(led, "reg")))
            ck.ok(u32s(led, "color") == [0],
                  "LPG led@5 color=LED_COLOR_ID_WHITE(0)",
                  str(u32s(led, "color")))
            ck.ok(sval(led, "function") == "status",
                  "LPG led@5 function=status", str(sval(led, "function")))
            ck.ok(sval(led, "label") is None,
                  "LPG led@5 不写 label，自动派生 white:status（避免与 flash 的 white 冲突）",
                  str(sval(led, "label")))
        ck.ok(ck.find_path(prefix + "led@3") is None and
              ck.find_path(prefix + "led@4") is None,
              "不存在误加的 LPG led@3/led@4 节点",
              "led@3/led@4")
    ramoops = ck.expect_node("ramoops pstore", compat="ramoops")
    if ramoops:
        ck.expect_value(u32s(ramoops, "reg") == [0, 0xb0000000, 0, 0x400000],
                        "ramoops reg=0xb0000000 size=4MB",
                        str(u32s(ramoops, "reg")))
        for prop, want in [("record-size", 0x40000), ("console-size", 0x40000),
                           ("ftrace-size", 0x40000), ("pmsg-size", 0x200000),
                           ("ecc-size", 0)]:
            ck.expect_value(u32s(ramoops, prop) == [want],
                            f"ramoops {prop}={want:#x}",
                            str(u32s(ramoops, prop)))
    ck.ok(ck.find_compat("qcom,pmi8998-flash-led") is not None, "PMI8998 flash LED 节点存在")
    ck.ok(ck.find_compat("qcom,pmi8998-fg") is not None, "PMI8998 电量计节点存在")
    ipa = ck.find_path("/ipa@1e40000")
    ck.ok(ipa is not None and status(ipa) == "okay", "IPA 节点 status=okay",
          ipa["path"] if ipa else "未找到")

    # 8. USB Type-C / PD：PMI8998 TCPM + VBUS regulator + dwc3 role-switch
    n = ck.expect_node("pmi8998_typec", compat="qcom,pmi8998-typec")
    if n:
        ck.expect_value(u32s(n, "reg") == [0x1300, 0x1700],
                        "typec reg 为两个地址 (0x1300, 0x1700)",
                        str(u32s(n, "reg")))
        ck.expect_prop(n, "vdd-vbus-supply")
        ck.expect_prop(n, "vdd-pdphy-supply")
        names = slist(n, "interrupt-names")
        ck.expect_value("type-c-change" in names and len(names) == 8,
                        "typec 中断 type-c-change + PDPHY 7 路", str(names))
        conn = ck.find_path("/connector")
        ck.ok(conn is not None and "usb-c-connector" in slist(conn, "compatible"),
              "usb-c-connector 子节点存在",
              conn["path"] if conn else "未找到")
        if conn:
            ck.ok(sval(conn, "power-role") == "dual" and sval(conn, "data-role") == "dual",
                  "connector power-role/data-role = dual",
                  f"{sval(conn, 'power-role')}/{sval(conn, 'data-role')}")
            ck.ok(len(u32s(conn, "source-pdos")) >= 1 and len(u32s(conn, "sink-pdos")) >= 1,
                  "connector source-pdos/sink-pdos 非空",
                  f"{len(u32s(conn, 'source-pdos'))}/{len(u32s(conn, 'sink-pdos'))}")
            ck.ok(len(u32s(conn, "sink-vdos")) >= 3, "connector sink-vdos 已配置",
                  str(len(u32s(conn, "sink-vdos"))))
            ck.ok(ck.find_path("/connector/ports/port@0/endpoint") is not None,
                  "connector port@0 endpoint 存在")
    n = ck.expect_node("pmi8998_vbus", compat="qcom,pm8150b-vbus-reg")
    if n:
        ck.expect_value(u32s(n, "regulator-min-microamp") == [500000] and
                        u32s(n, "regulator-max-microamp") == [1500000],
                        "vbus regulator 500mA..1.5A",
                        f"{u32s(n, 'regulator-min-microamp')}..{u32s(n, 'regulator-max-microamp')}")
        ck.expect_prop(n, "vin-supply")
    extv = ck.expect_node("ext_5v_boost OTG 5V regulator",
                          path="/ext-5v-boost-regulator")
    if extv:
        comp = slist(extv, "compatible")
        ck.ok("regulator-fixed" in comp,
              "ext-5v-boost-regulator compatible=regulator-fixed", ",".join(comp))
        ck.ok(sval(extv, "regulator-name") == "ext_5v_boost",
              "ext_5v_boost regulator-name 正确",
              str(sval(extv, "regulator-name")))
        g = u32s(extv, "gpio")
        ck.ok(len(g) == 3 and g[1] == 10 and g[2] == 0,
              "ext_5v_boost gpio=PMI8998 GPIO10 ACTIVE_HIGH", str(g))
        ck.ok("enable-active-high" in extv["props"],
              "ext_5v_boost enable-active-high", "")
        ck.ok(u32s(extv, "regulator-enable-ramp-delay") == [1600],
              "ext_5v_boost ramp-delay=1600us",
              str(u32s(extv, "regulator-enable-ramp-delay")))
        ck.expect_value(slist(extv, "pinctrl-names") == ["default"],
                        "ext_5v_boost pinctrl-names=default",
                        str(slist(extv, "pinctrl-names")))
        ck.expect_prop(extv, "pinctrl-0")
        ck.ok("regulator-boot-on" not in extv["props"] and
              "regulator-always-on" not in extv["props"],
              "ext_5v_boost 不常开（由 pmi8998_vbus vin-supply 按需联动）", "")
    ost = ck.expect_node("usb2-ext-5v-boost-default-state",
                         path="/usb2-ext-5v-boost-default-state")
    if ost:
        pins = slist(ost, "pins")
        ck.ok("gpio10" in pins, "ext_5v_boost pinctrl pins 含 gpio10", str(pins))
        ck.ok(sval(ost, "function") == "normal",
              "ext_5v_boost pinctrl function=normal",
              str(sval(ost, "function")))
        ck.ok("output-low" in ost["props"],
              "ext_5v_boost pinctrl 默认 output-low", "")
    dwc3 = ck.find_path("/usb@a600000")
    if dwc3 and "snps,dwc3" in slist(dwc3, "compatible"):
        ck.expect_value(sval(dwc3, "dr_mode") == "otg", "usb_1_dwc3 dr_mode=otg",
                        sval(dwc3, "dr_mode"))
        ck.expect_prop(dwc3, "usb-role-switch", non_empty=False)
        ck.expect_value(slist(dwc3, "phy-names") == ["usb2-phy"],
                        "usb_1_dwc3 只用 usb2-phy (high-speed)",
                        str(slist(dwc3, "phy-names")))
    else:
        ck.ok(False, "usb dwc3 节点存在", "未找到")
    usb2 = ck.find_path("/usb@a800000")
    ck.ok(usb2 is not None and status(usb2) == "disabled",
          "次级 USB 控制器 usb@a800000 disabled（Mi8 仅单 Type-C 口）",
          f"{usb2['path']} status={status(usb2)}" if usb2 else "未找到")

    # 9. 快充：i2c10 上的两颗 SMB1355/SMB1354 并联充电芯片
    i2c10 = ck.find_path("/i2c@a88000")
    ck.ok(i2c10 is not None and status(i2c10) == "okay",
          "i2c10 status=okay (SMB1355 总线)",
          i2c10["path"] if i2c10 else "未找到")
    for addr, node in [(0x08, "charger@8"), (0x0c, "charger@c")]:
        n = ck.expect_node(f"smb1355 {node}", path=f"/i2c@a88000/{node}",
                           compat="qcom,smb1355")
        if n:
            ck.expect_value(u32s(n, "reg") == [addr],
                            f"{node} I2C 地址 {addr:#x}", str(u32s(n, "reg")))
            ck.expect_value(u32s(n, "qcom,parallel-mode") == [3],
                            f"{node} qcom,parallel-mode=3 (USBMID-USBMID)",
                            str(u32s(n, "qcom,parallel-mode")))
            ck.expect_prop(n, "qcom,enable-ctm", non_empty=False)
            ck.expect_prop(n, "qcom,auto-parallel-charge", non_empty=False)
            ck.expect_prop(n, "monitored-battery")
            ck.expect_value(u32s(n, "qcom,fcc-max-ua") == [1000000],
                            f"{node} qcom,fcc-max-ua=1A (自动并联单颗上限)",
                            str(u32s(n, "qcom,fcc-max-ua")))
    bat = ck.find_path("/battery")
    ck.ok(bat is not None and
          u32s(bat, "constant-charge-voltage-max-microvolt") == [4400000],
          "battery constant-charge-voltage-max=4.4V（SMB1355 驱动读恒压上限）",
          str(u32s(bat, "constant-charge-voltage-max-microvolt")) if bat else "未找到")

    # 10. 闪光灯：i2c10 @0x63 的 TI LM3644（手电筒 LED class）
    lm = ck.expect_node("lm3644 led@63", path="/i2c@a88000/led@63",
                        compat="ti,lm3644")
    if lm:
        ck.expect_value(u32s(lm, "reg") == [0x63],
                        "lm3644 I2C 地址 0x63", str(u32s(lm, "reg")))
        for prop, pin in [("hwen-gpios", 93), ("torch-gpios", 96),
                          ("tx-gpios", 135)]:
            g = u32s(lm, prop)
            ck.ok(len(g) == 3 and g[1] == pin,
                  f"lm3644 {prop}=TLMM{pin} ACTIVE_HIGH",
                  str(g))
        ck.expect_value(slist(lm, "pinctrl-names") == ["default", "sleep"],
                        "lm3644 pinctrl-names = default/sleep",
                        str(slist(lm, "pinctrl-names")))
        ck.expect_prop(lm, "pinctrl-0")
        ck.expect_prop(lm, "pinctrl-1")
    ck.ok(ck.find_path("/lm3644-default-state") is not None and
          ck.find_path("/lm3644-sleep-state") is not None,
          "lm3644 pinctrl state 节点存在",
          "lm3644-default-state / lm3644-sleep-state")

    # 11. 传感器：按官方 sensor 配置，I2C 走 QUP1(i2c1)，ICM20690 走 QUP2(spi2)
    #     SLPI 主线无用户态 QMI 消费者，保持 disabled，避免和 AP 直连抢总线。
    slpi = ck.find_compat("qcom,sdm845-slpi-pas")
    ck.ok(slpi is not None and status(slpi) == "disabled",
          "SLPI remoteproc 保持 disabled（传感器走 i2c1/spi2 直连）",
          f"{slpi['path']} status={status(slpi)}" if slpi else "未找到")
    i2c1 = ck.find_path("/i2c@884000")
    ck.ok(i2c1 is not None and status(i2c1) == "okay",
          "i2c1 status=okay（TMD2725/AK09918/BMP285 直连总线）",
          i2c1["path"] if i2c1 else "未找到")
    i2c6 = ck.find_path("/i2c@898000")
    ck.ok(i2c6 is not None and status(i2c6) == "disabled",
          "i2c6 保持 disabled（GPIO45/46 是蓝牙 UART6，不与传感器抢引脚）",
          f"{i2c6['path']} status={status(i2c6)}" if i2c6 else "未找到")
    for compat, addr in [("amstaos,tmd2725", 0x39),
                         ("asahi-kasei,ak09918", 0x0c),
                         ("bosch,bmp285", 0x77)]:
        n = ck.find_compat(compat)
        ck.ok(n is not None and "/i2c@884000/" in n["path"] and
              u32s(n, "reg") == [addr],
              f"{compat} 挂在 i2c1 地址 {addr:#x}",
              f"{n['path']} reg={u32s(n, 'reg')}" if n else "未找到")
        if compat == "amstaos,tmd2725" and n:
            ck.ok(u32s(n, "proximity-near-level") == [80],
                  "TMD2725 proximity-near-level=80",
                  str(u32s(n, "proximity-near-level")))
    spi2 = ck.find_path("/spi@888000")
    ck.ok(spi2 is not None and status(spi2) == "okay",
          "spi2 status=okay（ICM20690 直连总线）",
          spi2["path"] if spi2 else "未找到")
    icm = ck.find_compat("invensense,icm20690")
    ck.ok(icm is not None and "/spi@888000/" in icm["path"] and
          u32s(icm, "reg") == [0],
          "ICM20690 挂在 spi2 CS0",
          f"{icm['path']} reg={u32s(icm, 'reg')}" if icm else "未找到")
    if icm:
        irq = u32s(icm, "interrupts")
        ck.ok(len(irq) >= 2 and irq[0] == 118,
              "ICM20690 interrupts=TLMM118", str(irq))
        ck.expect_value(slist(icm, "pinctrl-names") == ["default"],
                        "ICM20690 pinctrl-names=default",
                        str(slist(icm, "pinctrl-names")))
        ck.expect_prop(icm, "pinctrl-0")

    # 12. 指纹：默认 Goodix；FPC DTB 变体切换为 FPC1020（共享 GPIO79，互斥）
    fp_goodix = ck.find_path("/fingerprint_goodix")
    fp_fpc = ck.find_path("/fingerprint_fpc")
    ck.ok(fp_fpc is not None and "fpc,fpc1020" in slist(fp_fpc, "compatible"),
          "FPC1020 指纹节点存在", fp_fpc["path"] if fp_fpc else "未找到")
    if fp_fpc:
        ck.expect_prop(fp_fpc, "vdd_ana-supply")
        ck.expect_prop(fp_fpc, "fp_vdd_vreg-supply")
    fpc_variant = fp_fpc is not None and status(fp_fpc) == "okay"
    if fpc_variant:
        g = u32s(fp_fpc, "fpc,gpio-irq-gpios")
        ck.ok(len(g) == 3 and g[1] == 79,
              "FPC fingerprint fpc,gpio-irq-gpios=TLMM79", str(g))
        ck.expect_value(slist(fp_fpc, "pinctrl-names") ==
                        ["default", "fpc1020_reset_reset",
                         "fpc1020_reset_active"],
                        "FPC pinctrl-names 匹配驱动（含 IRQ default）",
                        str(slist(fp_fpc, "pinctrl-names")))
        ck.expect_prop(fp_fpc, "pinctrl-0")
        ck.expect_prop(fp_fpc, "pinctrl-1")
        ck.expect_prop(fp_fpc, "pinctrl-2")
        ck.ok(ck.find_path("/fpc-irq-default-state") is not None and
              "gpio79" in slist(ck.find_path("/fpc-irq-default-state"), "pins"),
              "FPC IRQ pinctrl 使用 gpio79",
              str(slist(ck.find_path("/fpc-irq-default-state"), "pins"))
              if ck.find_path("/fpc-irq-default-state") else "未找到")
        ck.ok(fp_goodix is not None and status(fp_goodix) == "disabled",
              "FPC 变体中 Goodix 指纹 disabled（避免抢 GPIO79）",
              f"{fp_goodix['path']} status={status(fp_goodix)}" if fp_goodix else "未找到")
        ck.ok(ck.find_path("/fpc-reset-reset-state") is not None and
              ck.find_path("/fpc-reset-active-state") is not None,
              "FPC reset pinctrl 状态节点存在", "fpc-reset-*-state")
    else:
        fp = ck.expect_node("fingerprint_goodix", path="/fingerprint_goodix",
                            compat="goodix,fingerprint")
        if fp:
            ck.expect_value(status(fp) == "okay", "fingerprint status=okay",
                            status(fp))
            for prop, pin in [("gooidx,gpio-reset-gpios", 37),
                              ("goodix,gpio-irq-gpios", 79),
                              ("fp-gpio-pwr-gpios", 94)]:
                g = u32s(fp, prop)
                ck.ok(len(g) == 3 and g[1] == pin,
                      f"fingerprint {prop}=TLMM{pin}", str(g))
            ck.expect_prop(fp, "vdd-supply")
            ck.expect_value(slist(fp, "pinctrl-names") == ["default"],
                            "fingerprint pinctrl-names = default",
                            str(slist(fp, "pinctrl-names")))
            ck.expect_prop(fp, "pinctrl-0")
        ck.ok(fp_fpc is not None and status(fp_fpc) == "disabled",
              "FPC 节点默认 disabled（Goodix 机型不抢 GPIO79）",
              f"{fp_fpc['path']} status={status(fp_fpc)}" if fp_fpc else "未找到")
    ck.ok(ck.find_path("/fp-default-state") is not None,
          "fingerprint pinctrl state 节点存在", "fp-default-state")
    fp_vreg = ck.find_path("/fp-vdd-regulator")
    ck.ok(fp_vreg is not None and "regulator-boot-on" in fp_vreg["props"] and
          "regulator-always-on" in fp_vreg["props"],
          "fp-vdd-regulator 存在且 regulator-boot-on + regulator-always-on",
          fp_vreg["path"] if fp_vreg else "未找到")

    # 13. 本轮补全：PMIC 兼容名、SPI8 指纹、NFC 时钟、TAS2557 GPIO、Atmel 触摸
    for pmic in ("/soc@0/spmi@c440000/pmic@0", "/soc@0/spmi@c440000/pmic@1"):
        n = ck.find_path(pmic)
        comp = slist(n, "compatible") if n else []
        ck.ok(n is not None and "qcom,pm8998" in comp and
              "qcom,pm845" not in comp,
              pmic + " compatible 为 pm8998（不再被 pm845 覆盖）",
              ",".join(comp) if n else "未找到")
    regs0 = ck.find_path("/soc@0/rsc@179c0000/regulators-0")
    comp0 = slist(regs0, "compatible") if regs0 else []
    ck.ok("qcom,pm8998-rpmh-regulators" in comp0,
          "regulators-0 compatible=qcom,pm8998-rpmh-regulators",
          ",".join(comp0) if regs0 else "未找到")
    ck.ok(ck.find_path("/nfc-clk-default-state") is not None and
          "gpio21" in slist(ck.find_path("/nfc-clk-default-state"), "pins"),
          "NFC ref_clk pinctrl 使用 PM8998 GPIO21",
          ck.find_path("/nfc-clk-default-state")["path"]
          if ck.find_path("/nfc-clk-default-state") else "未找到")
    nfc = ck.find_compat("nxp,nxp-nci-i2c")
    if nfc:
        ck.expect_value(slist(nfc, "clock-names") == ["ref_clk"],
                        "NFC clock-names=ref_clk",
                        str(slist(nfc, "clock-names")))
        ck.expect_prop(nfc, "clocks")
        ck.expect_value(len(u32s(nfc, "pinctrl-0")) >= 2,
                        "NFC pinctrl-0 同时包含引脚与 ref_clk 状态",
                        str(len(u32s(nfc, "pinctrl-0"))))
    nfc_en = ck.find_path("/nfc-default-state/enable-pins")
    ck.ok(nfc_en is not None and "gpio116" in slist(nfc_en, "pins"),
          "NFC 默认 pinctrl 包含 ESE gpio116",
          str(slist(nfc_en, "pins")) if nfc_en else "未找到")
    spi8 = ck.find_path("/soc@0/geniqup@ac0000/spi@a80000")
    ck.ok(spi8 is not None and status(spi8) == "okay",
          "spi8 status=okay（Goodix 指纹 SPI）",
          f"{spi8['path']} status={status(spi8)}" if spi8 else "未找到")
    sd = ck.find_path("/soc@0/geniqup@ac0000/spi@a80000/spidev@0")
    ck.ok(sd is not None and "rohm,dh2228fv" in slist(sd, "compatible"),
          "spi8 下 spidev@0 存在（生成 /dev/spidev8.0）",
          slist(sd, "compatible") if sd else "未找到")
    tas = ck.find_compat("ti,tas2557")
    if tas:
        rst = u32s(tas, "ti,cdc-reset-gpios")
        ck.ok(len(rst) == 3 and rst[1] == 76,
              "TAS2557 ti,cdc-reset-gpios=TLMM76", str(rst))
        ck.ok("ti,irq-gpios" not in tas["props"] and
              "interrupts-extended" not in tas["props"],
              "TAS2557 不占用 GPIO30（让给 SPI2 ICM20690）",
              f"irq props={[p for p in tas['props'] if 'irq' in p]}")
        ck.expect_value(slist(tas, "pinctrl-names") == ["default"],
                        "TAS2557 pinctrl-names=default",
                        str(slist(tas, "pinctrl-names")))
        ck.expect_prop(tas, "pinctrl-0")
    atmel = ck.find_compat("atmel,maxtouch")
    ck.ok(atmel is not None and status(atmel) == "disabled",
          "Atmel mXT640U 备用节点存在且默认 disabled（避免与 FTS5 抢 IRQ31）",
          f"{atmel['path']} status={status(atmel)}" if atmel else "未找到")
    ts49 = ck.find_path("/touchscreen@49")
    ck.ok(ts49 is not None and status(ts49) == "okay",
          "FTS5 touchscreen@49 默认保持 okay",
          ts49["path"] if ts49 else "未找到")
    snd = ck.find_path("/sound")
    ck.ok(snd is not None and len(u32s(snd, "pinctrl-0")) >= 3,
          "sound pinctrl-0 含 quat MI2S SD0+SD1",
          str(len(u32s(snd, "pinctrl-0"))) if snd else "未找到")

    # 14. r22：GPU zap/SQE/GMU、ADSP/CDSP/IPA/Venus 固件统一为平铺 built-in 名
    for compat, fw in [("qcom,sdm845-adsp-pas", "adsp.mbn"),
                       ("qcom,sdm845-cdsp-pas", "cdsp.mbn"),
                       ("qcom,sdm845-ipa", "ipa_fws.mbn"),
                       ("qcom,sdm845-venus-v2", "venus.mbn")]:
        n = ck.find_compat(compat)
        ck.ok(n is not None and status(n) == "okay",
              f"{compat} 节点存在且 status=okay",
              f"{n['path']} status={status(n)}" if n else "未找到")
        if n:
            ck.expect_value(slist(n, "firmware-name") == [fw],
                            f"{compat} firmware-name={fw}",
                            str(slist(n, "firmware-name")))
    gpu = ck.find_compat("qcom,adreno-630.2")
    ck.ok(gpu is not None and status(gpu) == "okay",
          "Adreno 630 GPU 节点存在且 status=okay",
          f"{gpu['path']} status={status(gpu)}" if gpu else "未找到")
    zap = ck.find_path("/zap-shader")
    ck.ok(zap is not None, "GPU zap-shader 子节点存在",
          zap["path"] if zap else "未找到")
    if zap:
        ck.expect_value(slist(zap, "firmware-name") == ["a630_zap.mbn"],
                        "zap-shader firmware-name=a630_zap.mbn",
                        str(slist(zap, "firmware-name")))
        ck.expect_prop(zap, "memory-region")
    slpi = ck.find_compat("qcom,sdm845-slpi-pas")
    ck.ok(slpi is not None and slist(slpi, "firmware-name") == ["slpi.mbn"],
          "SLPI firmware-name=slpi.mbn（节点保持 disabled 不编入）",
          str(slist(slpi, "firmware-name")) if slpi else "未找到")

    # 15. r23：PM8998 ADC/ADC_TM 热敏通道 + 板级热区，前摄/IR 相机 EEPROM
    for addr, label, regval in [("4c", "xo_therm", 0x4c),
                                ("4d", "cam_therm0", 0x4d),
                                ("4e", "cam_therm1", 0x4e),
                                ("4f", "pa_therm0", 0x4f),
                                ("50", "pa_therm1", 0x50),
                                ("51", "quiet_therm", 0x51),
                                ("83", "vph_pwr", 0x83)]:
        n = ck.find_path(f"/adc@3100/channel@{addr}")
        ck.ok(n is not None and sval(n, "label") == label and
              u32s(n, "reg") == [regval],
              f"pm8998_adc channel@{addr} label={label} reg={regval:#x}",
              f"{n['path']} label={sval(n, 'label')} reg={u32s(n, 'reg')}"
              if n else "未找到")
    for idx, name, ch in [(1, "xo-thermistor@1", "xo_therm"),
                          (2, "cam0-thermistor@2", "cam_therm0"),
                          (3, "cam1-thermistor@3", "cam_therm1"),
                          (4, "pa0-thermistor@4", "pa_therm0"),
                          (5, "pa1-thermistor@5", "pa_therm1"),
                          (6, "quiet-thermistor@6", "quiet_therm")]:
        n = ck.find_path(f"/adc-tm@3400/{name}")
        ck.ok(n is not None and u32s(n, "reg") == [idx] and
              len(u32s(n, "io-channels")) >= 2,
              f"pm8998_adc_tm {name} io-channels 指向 {ch}",
              f"{n['path']} reg={u32s(n, 'reg')} io={u32s(n, 'io-channels')}"
              if n else "未找到")
    for zone in ["/xo-thermal", "/cam0-thermal", "/cam1-thermal",
                 "/pa0-thermal", "/pa1-thermal", "/quiet-thermal"]:
        n = ck.find_path(zone)
        ck.ok(n is not None and len(u32s(n, "thermal-sensors")) >= 2,
              f"thermal-zones 含 {zone}",
              f"{n['path']} sensors={u32s(n, 'thermal-sensors')}"
              if n else "未找到")
        if n:
            ck.expect_value(u32s(n, "polling-delay-passive") == [250],
                            f"{zone} polling-delay-passive=250",
                            str(u32s(n, "polling-delay-passive")))
            cm = ck.find_path(n["path"] + "/cooling-maps/map0")
            ck.ok(cm is not None, f"{zone} 含 cooling-maps/map0",
                  cm["path"] if cm else n["path"])
            if cm:
                ck.expect_prop(cm, "trip")
                # 3 个 cooling-device 每个 3 个 cell（phandle/min/max）
                ck.expect_value(len(u32s(cm, "cooling-device")) >= 9,
                                f"{zone} map0 绑定 CPU0/CPU4/GPU cooling-device",
                                str(len(u32s(cm, "cooling-device"))))
    # 后摄主 EEPROM：独立 i2c_client（CCI0 0x50）；前摄/IR EEPROM 与 sensor
    # 同地址，改由 xiaomi,dipper-shared-eeprom 平台节点直连 CCI 适配器。
    i2c_ee_by_label = {}
    shared_ee_by_label = {}
    for n in ck.nodes:
        comp = slist(n, "compatible")
        if "xiaomi,dipper-camera-eeprom" in comp or \
           "xiaomi,dipper-rear-eeprom" in comp:
            i2c_ee_by_label[sval(n, "label")] = n
        if "xiaomi,dipper-shared-eeprom" in comp:
            shared_ee_by_label[sval(n, "label")] = n
    ck.expect_value(set(i2c_ee_by_label) == {"dipper_rear_eeprom"},
                    "i2c camera EEPROM 仅注册后摄主 EEPROM（0x50）",
                    str(sorted(i2c_ee_by_label)))
    n = i2c_ee_by_label.get("dipper_rear_eeprom")
    ck.ok(n is not None and u32s(n, "reg") == [0x50],
          "camera EEPROM dipper_rear_eeprom 存在且 reg=0x50",
          f"{n['path']} reg={u32s(n, 'reg')}" if n else "未找到")
    if n:
        ck.expect_prop(n, "vcc-supply")
        layout = ck.find_path(n["path"] + "/nvmem-layout")
        ck.ok(layout is not None,
              "camera EEPROM dipper_rear_eeprom 含 nvmem-layout 子节点",
              layout["path"] if layout else n["path"])
    ck.expect_value(set(shared_ee_by_label) ==
                    {"dipper_front_eeprom", "dipper_ir_eeprom"},
                    "shared camera EEPROM 注册前摄/IR 两个平台节点",
                    str(sorted(shared_ee_by_label)))
    for label, addr in [("dipper_front_eeprom", 0x2d),
                        ("dipper_ir_eeprom", 0x60)]:
        n = shared_ee_by_label.get(label)
        ck.ok(n is not None and u32s(n, "i2c-address") == [addr],
              f"shared EEPROM {label} i2c-address={addr:#x}",
              f"{n['path']} addr={u32s(n, 'i2c-address')}"
              if n else "未找到")
        if n:
            ck.expect_value(u32s(n, "size") == [8192],
                            f"shared EEPROM {label} size=8192",
                            str(u32s(n, "size")))
            ck.expect_value(len(u32s(n, "i2c-parent")) == 1 and
                            u32s(n, "i2c-parent")[0] != 0 and
                            len(u32s(n, "sensor")) == 1 and
                            u32s(n, "sensor")[0] != 0,
                            f"shared EEPROM {label} 绑定 i2c-parent 与 sensor",
                            f"i2c-parent={u32s(n, 'i2c-parent')} "
                            f"sensor={u32s(n, 'sensor')}")
            ck.expect_prop(n, "vcc-supply")
            ck.expect_value("i2c-bus@" not in n["path"],
                            f"shared EEPROM {label} 不挂在 i2c 总线下",
                            n["path"])
    ck.ok(ck.find_path("/i2c-bus@1/eeprom@2d") is None,
          "CCI1 上无冲突前摄 eeprom@2d 节点")
    ck.ok(ck.find_path("/i2c-bus@0/eeprom@60") is None,
          "CCI0 上无冲突 IR eeprom@60 节点")

    # 15. 全局 GPIO/pinctrl 覆盖审计：所有启用/禁用节点里通过 phandle
    #     引用 TLMM 或 PM8998 GPIO 的属性，其引脚必须出现在至少一个被
    #     pinctrl-N 引用的状态节点中（GPIO150 是 SDM845 专用 UFS_RESET，
    #     没有 mux/oe 位，不需要常规 pinctrl）。
    def prop_phandle(node):
        for k in ("phandle", "linux,phandle"):
            vals = u32s(node, k)
            if vals:
                return vals[0]
        return None

    phandle_map = {}
    for node in nodes:
        hp = prop_phandle(node)
        if hp is not None:
            phandle_map[hp] = node

    ctrl = {}
    for node in nodes:
        if "qcom,sdm845-pinctrl" in slist(node, "compatible"):
            ctrl[prop_phandle(node)] = ("tlmm", node["path"])
        elif node["path"].endswith(
                "/spmi@c440000/pmic@0/gpio@c000"):
            ctrl[prop_phandle(node)] = ("pm8998", node["path"])

    def collect_state_pins(state_node):
        """收集状态节点（含子节点）里 pins 属性声明的 gpioN。"""
        found = set()
        prefix = state_node["path"] + "/"
        for node in nodes:
            if node["path"] != state_node["path"] and \
               not node["path"].startswith(prefix):
                continue
            for item in slist(node, "pins"):
                for tok in item.split(","):
                    tok = tok.strip()
                    if tok.startswith("gpio") and tok[4:].isdigit():
                        found.add(int(tok[4:]))
        return found

    state_phandles = set()
    for node in nodes:
        for k in node["props"]:
            if k.startswith("pinctrl-") and k != "pinctrl-names":
                state_phandles.update(u32s(node, k))

    covered = {"tlmm": set(), "pm8998": set()}
    for hp in state_phandles:
        st = phandle_map.get(hp)
        if st is None:
            continue
        for kind, ctrl_path in ctrl.values():
            if st["path"].startswith(ctrl_path + "/"):
                covered[kind] |= collect_state_pins(st)

    ctrl_paths = {path for _, path in ctrl.values()}
    refs = {"tlmm": {}, "pm8998": {}}
    for node in nodes:
        if node["path"] in ctrl_paths:
            continue
        for k in node["props"]:
            if k.startswith("pinctrl-") or k in (
                    "phandle", "linux,phandle"):
                continue
            if not (k == "interrupts-extended" or k == "gpio" or
                    k == "gpios" or k.endswith("-gpio") or
                    k.endswith("-gpios")):
                continue
            cells = u32s(node, k)
            for i, cell in enumerate(cells[:-1]):
                if cell in ctrl:
                    kind = ctrl[cell][0]
                    pin = cells[i + 1]
                    refs[kind].setdefault(pin, []).append(
                        (node["path"], k))

    # boot-on/always-on 的固定稳压器会在消费者 probe 前直接拉高使能脚，
    # 必须在稳压器节点自身带 default pinctrl 且覆盖其使能 GPIO。
    early_regs = []
    for node in nodes:
        if "regulator-fixed" not in slist(node, "compatible"):
            continue
        if not ("regulator-boot-on" in node["props"] or
                "regulator-always-on" in node["props"]):
            continue
        g = u32s(node, "gpio")
        if len(g) < 2 or g[0] not in ctrl:
            continue
        kind, ctrl_path = ctrl[g[0]]
        pin = g[1]
        own = set()
        if slist(node, "pinctrl-names") == ["default"]:
            for hp in u32s(node, "pinctrl-0"):
                st = phandle_map.get(hp)
                if st is not None and \
                   st["path"].startswith(ctrl_path + "/"):
                    own |= collect_state_pins(st)
        early_regs.append((node["path"], kind, pin, pin in own,
                           slist(node, "pinctrl-names")))
    bad_early = [(p, k, pin, names) for p, k, pin, ok, names
                 in early_regs if not ok]
    detail = ", ".join(
        f"{p}({k} gpio{pin}, pinctrl-names={names})"
        for p, k, pin, names in bad_early[:6])
    ck.expect_value(
        not bad_early,
        f"boot-on/always-on 固定稳压器均自带 pinctrl"
        f"（{len(early_regs)} 个）",
        detail or ", ".join(
            f"{p.rsplit('/', 1)[-1]}:{k}gpio{pin}"
            for p, k, pin, _, _ in early_regs))

    # TLMM150 是 UFS_RESET 专用引脚，pinctrl-sdm845 中 mux_bit/oe_bit=-1。
    allowed_missing = {("tlmm", 150)}
    for kind, label in [("tlmm", "TLMM"), ("pm8998", "PM8998")]:
        missing = sorted(p for p in refs[kind]
                         if p not in covered[kind] and
                         (kind, p) not in allowed_missing)
        detail = ", ".join(
            f"gpio{p}@{refs[kind][p][0][0]}:{refs[kind][p][0][1]}"
            for p in missing[:6])
        ck.expect_value(not missing,
                        f"{label} GPIO 引用全部有 pinctrl 覆盖"
                        f"（{len(refs[kind])} 个引脚）",
                        detail or f"covered={len(covered[kind])}")

    print(f"\n结果: {ck.passed} 项通过, {ck.failed} 项失败")
    sys.exit(1 if ck.failed else 0)


if __name__ == "__main__":
    main()