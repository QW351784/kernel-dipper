#!/usr/bin/env python3
"""校验小米8 7.4 Image 内嵌配置与驱动字符串，并审计 DTB 启用节点的驱动覆盖。

用法:
  python3 scripts/check_image.py <Image> <dtb> <extracted.config>

CI 里先用 scripts/extract-ikconfig 从 Image 提取真实 .config，再运行本脚本。
之所以不只 grep .config：defconfig 里很多 SDM845 驱动默认 =m，而构建只
make Image 不打包模块，=m 等价于没有编进内核。这里同时校验最终内嵌
.config 的 =y 和 Image 二进制里的 compatible 字符串。
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from check_dtb import parse_fdt, slist, status

# 必须真正编进 Image (=y) 的关键驱动/公共依赖。
REQUIRED_CONFIGS = [
    # 总线 / 外设基础
    "I2C", "SPI", "QCOM_GENI_SE", "I2C_QCOM_GENI", "I2C_QCOM_CCI",
    "SPI_QCOM_GENI", "SPI_SPIDEV", "QCOM_GPI_DMA", "DMA_ENGINE",
    "PINCTRL_QCOM_SPMI_PMIC", "PINCTRL_SDM845", "PINCTRL_LPASS_LPI",
    # 时钟 / 互连 / 电源管理
    "SDM_CAMCC_845", "SDM_LPASSCC_845", "SDM_GPUCC_845",
    "SDM_VIDEOCC_845", "SDM_DISPCC_845", "QCOM_CLK_RPMH",
    "INTERCONNECT_QCOM_SDM845", "INTERCONNECT_QCOM_OSM_L3", "QCOM_ICC_BWMON",
    "QCOM_CPR", "QCOM_TSENS", "QCOM_WDT", "QCOM_LMH", "QCOM_STATS",
    "REGULATOR_QCOM_RPMH", "REGULATOR_QCOM_SPMI", "REGULATOR_QCOM_REFGEN",
    "RESET_QCOM_PDC", "POWER_RESET_QCOM_PON", "QCOM_COINCELL", "QCOM_SPM",
    "NVMEM_QCOM_QFPROM", "NVMEM_REBOOT_MODE",
    "NVMEM_LAYOUTS", "DIPPER_CAMERA_EEPROM",
    # PMIC / ADC / RTC / 随机数
    "QCOM_SPMI_ADC5", "QCOM_SPMI_ADC_TM5", "QCOM_SPMI_TEMP_ALARM",
    "QCOM_SPMI_VADC", "QCOM_VADC_COMMON", "QCOM_SPMI_RRADC",
    "RTC_DRV_PM8XXX", "HW_RANDOM_QCOM",
    # Android 用户态 / 存储（r34：此前 DM_VERITY 被 BLK_DEV_DM=m 限制成模块，未编进 Image）
    "BLK_DEV_DM", "DM_VERITY", "DM_CRYPT",
    "F2FS_FS", "F2FS_FS_XATTR", "F2FS_FS_POSIX_ACL", "F2FS_FS_SECURITY",
    "F2FS_FS_COMPRESSION", "F2FS_FS_LZO", "F2FS_FS_LZ4", "F2FS_FS_ZSTD",
    "FS_ENCRYPTION", "CRYPTO_XTS", "OVERLAY_FS",
    "EROFS_FS_ZIP_ZSTD", "EROFS_FS_ZIP_DEFLATE",
    "SECURITY_NETWORK", "SECURITY_SELINUX",
    "SECURITY_SELINUX_BOOTPARAM", "SECURITY_SELINUX_DEVELOP",
    # USB / UFS / PCIe / WiFi PHY
    "PHY_QCOM_QMP", "PHY_QCOM_QMP_PCIE", "PHY_QCOM_QMP_UFS",
    "PHY_QCOM_QMP_COMBO", "PHY_QCOM_QMP_USB", "PHY_QCOM_QUSB2",
    "USB_DWC3_QCOM", "TYPEC", "TYPEC_QCOM_PMIC", "TYPEC_TCPCI",
    "TYPEC_UCSI", "UCSI_PMIC_GLINK", "PCIE_QCOM", "ATH10K_PCI",
    "ATH10K_SNOC", "BT_QCA", "BT_HCIUART_QCA",
    # QRTR / GLINK / remoteproc / fastrpc
    "QRTR", "QRTR_SMD", "QCOM_PMIC_GLINK", "QCOM_PD_MAPPER",
    "QCOM_RMTFS_MEM", "QCOM_FASTRPC", "QCOM_SOCINFO", "QCOM_Q6V5_MSS",
    "QCOM_Q6V5_PAS", "QCOM_IPA", "QCOM_MDT_LOADER", "QCOM_SCM",
    "QCOM_SMEM", "QCOM_IOMMU", "ARM_SMMU",
    # 音频
    "SLIMBUS", "SLIM_QCOM_NGD_CTRL", "MFD_WCD934X", "SND_SOC_WCD934X",
    "SND_SOC_SDM845", "GPIO_WCD934X", "SOUNDWIRE", "SOUNDWIRE_QCOM",
    "SND_SOC_TAS2557",
    # 触摸 / NFC / 指纹 / 传感器 / 充电 / LED
    "TOUCHSCREEN_STMFTS", "TOUCHSCREEN_ATMEL_MXT",
    "NFC_NXP_NCI_I2C", "INPUT_FINGERPRINT", "FINGERPRINT_GOODIX_TA",
    "FINGERPRINT_FPC_TEE",
    "BCM_GPS_SPI_DRIVER", "SENSORS_SSC",
    "TMD2725", "AK8975", "BMP280", "BMP280_I2C",
    "INV_MPU6050_I2C", "INV_MPU6050_SPI", "INV_MPU6050_IIO",
    "CHARGER_QCOM_SMB2", "CHARGER_SMB1355", "BATTERY_PMI8998_FG",
    "INPUT_QCOM_SPMI_HAPTICS", "LEDS_LM3644",
    # 摄像头 / 显示 / 视频
    "VIDEO_QCOM_CAMSS", "V4L2_CCI_I2C", "VIDEO_IMX363", "VIDEO_BU63164",
    "VIDEO_BU64753",
    "VIDEO_S5K3M3", "VIDEO_S5K3T1", "VIDEO_OV7251", "VIDEO_AK7375",
    # OIS 固件内嵌（不再依赖目标系统 /lib/firmware）
    "FW_LOADER",
    "VIDEO_QCOM_VENUS", "VIDEOBUF2_DMA_CONTIG",
    "DRM_MSM",
    # Android Binder（7.4 主线已移除 C 实现，由仓库 overlay 回补，必须确认编译进 Image）
    "ANDROID_BINDER_IPC", "ANDROID_BINDERFS",
    # 杂项
    "PSTORE", "PSTORE_RAM", "PSTORE_CONSOLE", "PSTORE_PMSG",
    "IKCONFIG", "IKCONFIG_PROC",
]

# Image 二进制里必须能直接找到的驱动 compatible 字符串。
REQUIRED_COMPAT_STRINGS = [
    "qcom,geni-i2c", "qcom,geni-spi", "qcom,sdm845-gpi-dma",
    "qcom,sdm845-cci", "qcom,sdm845-camcc",
    "qcom,sdm845-qmp-pcie-phy", "qcom,sdm845-qmp-ufs-phy",
    "qcom,sdm845-qmp-usb3-dp-phy", "qcom,sdm845-qmp-usb3-uni-phy",
    "qcom,sdm845-qusb2-phy", "qcom,slim-ngd-v2.1.0",
    "qcom,sdm845-venus-v2", "qcom,spmi-adc-rev2", "qcom,spmi-temp-alarm",
    "qcom,pmi8998-rradc", "qcom,pm8941-rtc", "qcom,prng-ee",
    "qcom,sdm845-lmh", "qcom,sdm845-osm-l3", "qcom,sdm845-bwmon",
    "qcom,sdm845-llcc-bwmon", "qcom,sdm845-rpmh-stats",
    "qcom,sdm845-refgen-regulator", "qcom,sdm845-pdc-global",
    "qcom,pm8998-gpio", "qcom,pm8998-pon", "qcom,pm8998-rpmh-regulators",
    "qcom,pmi8998-rpmh-regulators", "qcom,pm8005-rpmh-regulators",
    "atmel,maxtouch", "rohm,dh2228fv", "nxp,nxp-nci-i2c",
    "ti,tas2557", "ti,lm3644", "st,stmfts5",
    "qcom,spmi-haptics", "qcom,pm8941-resin", "qcom,pmi8998-typec",
    "qcom,pm8150b-vbus-reg", "qcom,smb1355", "fpc,fpc1020",
    "amstaos,tmd2725", "asahi-kasei,ak09918", "bosch,bmp285",
    "invensense,icm20690", "rohm,bu63164", "rohm,bu64753",
    "xiaomi,dipper-rear-eeprom", "xiaomi,dipper-camera-eeprom",
    "xiaomi,dipper-shared-eeprom",
    "fixed-layout", "qcom,spmi-adc-tm-hc",
    "qcom,wcn3990-wifi", "qcom,wcn3990-bt",
]

# DTB 通用节点/架构伪 compatible：本来就没有同名驱动字符串。
COMPAT_ALLOWLIST = {
    "qcom,kryo385",              # CPU compatible，不进驱动 match
    "qcom,crypto-v5.4",          # QCE 在主线依赖 BROKEN，暂不启用
    "qcom,sdm845-dcc", "qcom,dcc",  # DCC 调试节点，非启动必需
    "slim217,250",               # SLIMbus 用设备 ID 表匹配，不用该字符串
    "usb-c-connector",           # Type-C class 由 typec 核心提供
    "qcom,pm8998", "qcom,pmi8998", "qcom,pm8005", "qcom,spmi-pmic",
}


def main():
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    image_path, dtb_path, config_path = sys.argv[1:4]
    image = open(image_path, "rb").read()
    config = open(config_path, errors="replace").read()

    failed = 0

    def check(cond, label, detail=""):
        nonlocal failed
        if cond:
            print(f"[PASS] {label}")
        else:
            failed += 1
            print(f"[FAIL] {label}" + (f" -- {detail}" if detail else ""))

    cfg = {}
    for line in config.splitlines():
        if line.startswith("CONFIG_") and "=" in line:
            k, v = line.split("=", 1)
            cfg[k[len("CONFIG_"):]] = v
    for sym in REQUIRED_CONFIGS:
        check(cfg.get(sym) == "y", f"CONFIG_{sym}=y", f"实际={cfg.get(sym, 'unset')}")
    check("selinux" in cfg.get("LSM", ""), "CONFIG_LSM 含 selinux",
          cfg.get("LSM", "unset"))

    for s in REQUIRED_COMPAT_STRINGS:
        check(s.encode() in image, f"Image 含兼容串 {s}")

    extra_fw = cfg.get("EXTRA_FIRMWARE", "").strip('"').split()
    for fw in ("dipper_ois.prog", "dipper_ois.coeff",
               "dipper_ois_liteon.prog", "dipper_ois_liteon.coeff",
               "board-2.bin", "firmware-5.bin",
               "crbtfw21.tlv", "crnv21.bin", "tas2557_uCDSP.bin",
               "a630_zap.mbn", "a630_sqe.fw", "a630_gmu.bin",
               "adsp.mbn", "cdsp.mbn", "ipa_fws.mbn", "venus.mbn"):
        check(fw in extra_fw, f"CONFIG_EXTRA_FIRMWARE 含 {fw}", str(extra_fw))
        check(fw.encode() in image, f"Image 内嵌固件 {fw}")

    nodes = parse_fdt(dtb_path)
    unmatched = []
    for n in nodes:
        if status(n) == "disabled":
            continue
        comp = slist(n, "compatible")
        if not comp:
            continue
        if any(c.encode() in image for c in comp):
            continue
        if any(c in COMPAT_ALLOWLIST for c in comp):
            continue
        if n["path"].startswith("/cpus/cpu@"):
            continue
        unmatched.append((n["path"], comp))
    for path, comp in unmatched:
        check(False, f"DTB 启用节点驱动未编入 Image: {path}", ",".join(comp))
    if not unmatched:
        print("[PASS] DTB 所有启用节点均能在 Image 找到对应驱动字符串")

    print(f"\nSCAN RESULT: required={len(REQUIRED_CONFIGS)} configs, "
          f"{len(REQUIRED_COMPAT_STRINGS)} compat strings, "
          f"{len(nodes)} dtb nodes, unmatched={len(unmatched)}, failed={failed}")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
