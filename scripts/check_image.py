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
    # r40：UFS 内联加解密（Android FBE 元数据/用户数据加密）
    "SCSI_UFS_CRYPTO", "QCOM_INLINE_CRYPTO_ENGINE",
    "F2FS_FS", "F2FS_FS_XATTR", "F2FS_FS_POSIX_ACL", "F2FS_FS_SECURITY",
    "F2FS_FS_COMPRESSION", "F2FS_FS_LZO", "F2FS_FS_LZ4", "F2FS_FS_ZSTD",
    "FS_ENCRYPTION", "CRYPTO_XTS", "OVERLAY_FS",
    "EROFS_FS_ZIP_ZSTD", "EROFS_FS_ZIP_DEFLATE",
    "SECURITY_NETWORK", "SECURITY_SELINUX",
    "SECURITY_SELINUX_BOOTPARAM", "SECURITY_SELINUX_DEVELOP",
    # r35：Android 内存压缩、压力统计、防火墙/NAT/nftables、VPN/IPsec
    "ZRAM", "ZRAM_BACKEND_LZ4", "ZRAM_BACKEND_ZSTD", "ZRAM_BACKEND_LZO",
    "ZRAM_DEF_COMP_LZ4", "ZRAM_WRITEBACK", "ZRAM_MULTI_COMP", "PSI",
    "CRYPTO_ZSTD", "CRYPTO_LZ4", "CRYPTO_LZO", "CRYPTO_DEFLATE",
    "CRYPTO_AES_ARM64_NEON_BLK", "CRYPTO_AES_ARM64_BS",
    "PM_WAKELOCKS", "UCLAMP_TASK", "UCLAMP_TASK_GROUP", "CPU_IDLE_GOV_TEO",
    "XFRM_USER", "XFRM_INTERFACE", "NET_KEY",
    "INET_AH", "INET_ESP", "INET_IPCOMP",
    "INET6_AH", "INET6_ESP", "INET6_IPCOMP",
    "NETFILTER_XTABLES", "NETFILTER_XTABLES_LEGACY",
    "NF_CONNTRACK", "NF_CONNTRACK_EVENTS", "NF_CONNTRACK_TIMEOUT",
    "NF_CONNTRACK_LABELS", "NF_CONNTRACK_MARK",
    "NF_CT_NETLINK", "NF_CT_NETLINK_TIMEOUT", "NF_NAT",
    "NF_TABLES", "NF_TABLES_INET", "NF_TABLES_IPV4", "NF_TABLES_IPV6",
    "NF_TABLES_ARP", "NF_TABLES_NETDEV", "NF_TABLES_BRIDGE",
    "NFT_CT", "NFT_NAT", "NFT_MASQ", "NFT_REDIR", "NFT_REJECT", "NFT_LOG",
    "NFT_LIMIT", "NFT_CONNLIMIT", "NFT_COMPAT", "NFT_HASH",
    "NFT_FIB_IPV4", "NFT_FIB_IPV6", "NFT_FIB_INET",
    "NFT_BRIDGE_META", "NFT_BRIDGE_REJECT",
    "IP_NF_IPTABLES", "IP_NF_IPTABLES_LEGACY", "IP_NF_FILTER",
    "IP_NF_MANGLE", "IP_NF_NAT", "IP_NF_RAW",
    "IP_NF_TARGET_MASQUERADE", "IP_NF_TARGET_REDIRECT",
    "IP_NF_TARGET_REJECT", "IP_NF_TARGET_NETMAP", "IP_NF_SECURITY",
    "IP6_NF_IPTABLES", "IP6_NF_IPTABLES_LEGACY", "IP6_NF_FILTER",
    "IP6_NF_MANGLE", "IP6_NF_NAT", "IP6_NF_RAW",
    "IP6_NF_TARGET_MASQUERADE", "IP6_NF_TARGET_REJECT", "IP6_NF_SECURITY",
    "IP_NF_ARPTABLES", "IP_NF_ARPFILTER", "IP_NF_ARP_MANGLE",
    "NETFILTER_XT_MARK", "NETFILTER_XT_CONNMARK", "NETFILTER_XT_NAT",
    "NETFILTER_XT_MATCH_ADDRTYPE", "NETFILTER_XT_MATCH_CONNTRACK",
    "NETFILTER_XT_MATCH_COMMENT", "NETFILTER_XT_MATCH_MULTIPORT",
    "NETFILTER_XT_MATCH_MARK", "NETFILTER_XT_MATCH_STATE",
    "NETFILTER_XT_MATCH_OWNER", "NETFILTER_XT_MATCH_LIMIT",
    "NETFILTER_XT_MATCH_HASHLIMIT", "NETFILTER_XT_MATCH_POLICY",
    "NETFILTER_XT_MATCH_TCPMSS", "NETFILTER_XT_MATCH_STRING",
    "NETFILTER_XT_MATCH_U32",
    "NETFILTER_XT_TARGET_MARK", "NETFILTER_XT_TARGET_CONNMARK",
    "NETFILTER_XT_TARGET_MASQUERADE", "NETFILTER_XT_TARGET_REDIRECT",
    "NETFILTER_XT_TARGET_NETMAP", "NETFILTER_XT_TARGET_TCPMSS",
    "NETFILTER_XT_TARGET_NOTRACK", "NETFILTER_XT_TARGET_CT",
    "NETFILTER_XT_TARGET_IDLETIMER", "NETFILTER_XT_TARGET_LOG",
    "NETFILTER_XT_TARGET_NFLOG", "NETFILTER_XT_TARGET_NFQUEUE",
    "NETFILTER_NETLINK_QUEUE", "NETFILTER_NETLINK_LOG",
    "BRIDGE", "BRIDGE_NETFILTER", "VETH",
    "NET_SCH_HTB", "NET_SCH_INGRESS", "NET_SCH_FQ", "NET_SCH_FQ_CODEL",
    "NET_SCH_PRIO", "NET_SCH_SFQ", "NET_SCH_TBF", "NET_SCH_RED",
    "NET_CLS_U32", "NET_CLS_FW", "NET_CLS_BASIC", "NET_CLS_FLOWER",
    "NET_ACT_GACT", "NET_ACT_MIRRED",
    # r38：Android emulated storage FUSE / fs-verity / IPv6 SIT 与 NET_IP_TUNNEL
    "FUSE_FS", "FUSE_PASSTHROUGH",
    "FS_VERITY", "FS_VERITY_BUILTIN_SIGNATURES",
    "IPV6_SIT", "NET_IP_TUNNEL",
    # r37：Android 策略路由/诊断套接字/蓝牙 LE/PAN/HID/自动休眠/DM/安全加固
    "IP_ADVANCED_ROUTER", "IP_MULTIPLE_TABLES", "IPV6_MULTIPLE_TABLES",
    "INET_UDP_DIAG", "UNIX_DIAG", "NETLINK_DIAG", "PACKET_DIAG",
    "NETFILTER_XTABLES_COMPAT", "XFRM_STATISTICS", "NL80211_TESTMODE",
    "BT_LE", "BT_RFCOMM", "BT_RFCOMM_TTY", "BT_BNEP", "BT_BNEP_MC_FILTER",
    "BT_BNEP_PROTO_FILTER", "BT_HIDP",
    "PM_AUTOSLEEP", "PM_USERSPACE_AUTOSLEEP",
    "BRIDGE_NF_EBTABLES", "BRIDGE_NF_EBTABLES_LEGACY",
    "VLAN_8021Q", "QRTR_TUN",
    "DM_VERITY_FEC", "DM_VERITY_VERIFY_ROOTHASH_SIG",
    "ENCRYPTED_KEYS", "TRUSTED_KEYS", "DM_ZERO", "DM_MIRROR",
    "HARDENED_USERCOPY", "FORTIFY_SOURCE", "SLAB_FREELIST_HARDENED",
    "SLAB_FREELIST_RANDOM", "SHUFFLE_PAGE_ALLOCATOR",
    "INIT_ON_ALLOC_DEFAULT_ON", "RANDOMIZE_KSTACK_OFFSET_DEFAULT",
    "CGROUP_NET_CLASSID", "CGROUP_NET_PRIO",
    "NETFILTER_XT_MATCH_BPF", "NETFILTER_XT_MATCH_CGROUP",
    "NETFILTER_XT_MATCH_CONNLABEL", "NETFILTER_XT_MATCH_SOCKET",
    "NETFILTER_XT_MATCH_STATISTIC", "NETFILTER_XT_MATCH_TIME",
    "NETFILTER_XT_TARGET_AUDIT", "NETFILTER_XT_TARGET_TPROXY",
    # r35：OTG 外设/主机与文件系统（此前全部 =m，未打包模块等于缺失）
    "USB_ACM", "USB_SERIAL", "USB_SERIAL_CP210X", "USB_SERIAL_FTDI_SIO",
    "USB_SERIAL_OPTION", "USB_SERIAL_WWAN",
    "USB_USBNET", "USB_NET_CDCETHER", "USB_NET_CDC_NCM",
    "USB_NET_RNDIS_HOST", "USB_NET_AX8817X", "USB_NET_AX88179_178A",
    "USB_NET_SMSC95XX", "USB_NET_DM9601", "USB_NET_SMSC75XX",
    "USB_RTL8152", "USB_RTL8153_ECM", "USB_UAS", "USB_MASS_STORAGE",
    "SND_USB_AUDIO", "USB_VIDEO_CLASS", "USB_VIDEO_CLASS_INPUT_EVDEV",
    "HID_MULTITOUCH", "USB_CONFIGFS_F_HID", "USB_CONFIGFS_F_UAC2",
    "EXFAT_FS", "NTFS3_FS", "NTFS3_FS_POSIX_ACL", "ISO9660_FS",
    "UDF_FS", "SQUASHFS_ZSTD",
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
    # r40：EA8074 AMOLED 面板与 DCS 背光类
    "DRM_PANEL_SAMSUNG_EA8074", "BACKLIGHT_CLASS_DEVICE",
    # r41：Android ebtables 全表/i/xtables 匹配与连接跟踪 helper、加密/编码/USB HID 补全
    "NETFILTER_XT_MATCH_CONNLIMIT", "NETFILTER_XT_MATCH_CONNMARK", "NETFILTER_XT_MATCH_DSCP", "NETFILTER_XT_MATCH_ESP", "NETFILTER_XT_MATCH_HELPER", "NETFILTER_XT_MATCH_IPRANGE", "NETFILTER_XT_MATCH_LENGTH", "NETFILTER_XT_MATCH_MAC",
    "NETFILTER_XT_MATCH_PKTTYPE", "NETFILTER_XT_MATCH_QUOTA", "NETFILTER_XT_TARGET_CLASSIFY", "NF_CONNTRACK_SECMARK", "NETFILTER_XT_TARGET_CONNSECMARK", "NETFILTER_XT_TARGET_SECMARK", "NETFILTER_XT_TARGET_TEE", "NETFILTER_XT_TARGET_TRACE",
    "IP_NF_MATCH_AH", "IP_NF_MATCH_ECN", "IP_NF_MATCH_RPFILTER", "IP_NF_MATCH_TTL", "IP6_NF_MATCH_AH", "IP6_NF_MATCH_RPFILTER", "NF_CONNTRACK_FTP",
    "NF_CONNTRACK_IRC", "NF_CONNTRACK_NETBIOS_NS", "NF_CONNTRACK_PPTP", "NF_CONNTRACK_SANE", "NF_CONNTRACK_TFTP", "NF_CONNTRACK_H323", "NF_CONNTRACK_AMANDA", "NF_CONNTRACK_SIP",
    "BRIDGE_EBT_BROUTE", "BRIDGE_EBT_T_FILTER", "BRIDGE_EBT_T_NAT", "BRIDGE_EBT_802_3", "BRIDGE_EBT_AMONG", "BRIDGE_EBT_ARP", "BRIDGE_EBT_IP", "BRIDGE_EBT_IP6",
    "BRIDGE_EBT_LIMIT", "BRIDGE_EBT_MARK", "BRIDGE_EBT_PKTTYPE", "BRIDGE_EBT_STP", "BRIDGE_EBT_VLAN", "BRIDGE_EBT_ARPREPLY", "BRIDGE_EBT_DNAT", "BRIDGE_EBT_MARK_T",
    "BRIDGE_EBT_REDIRECT", "BRIDGE_EBT_SNAT", "BRIDGE_EBT_LOG", "BRIDGE_EBT_NFLOG", "CRYPTO_MD5", "CRYPTO_XCBC", "CRYPTO_NULL", "NLS_UTF8",
    "NLS_CODEPAGE_936", "NLS_CODEPAGE_950", "UHID", "DM_UEVENT", "IPV6_ROUTER_PREF", "IPV6_ROUTE_INFO", "IPV6_SUBTREES",
    # r42：32 位 Android 应用旧指令模拟（SWP/SETEND/CP15 barrier）与 uinput
    "ARMV8_DEPRECATED", "SWP_EMULATION", "SETEND_EMULATION",
    "CP15_BARRIER_EMULATION", "INPUT_UINPUT",
    # r43：ACK/GKI Android 特性（vendor hooks/KABI/zram ioctl/USB configfs uevent/GKI 安全调度配置）
    "ANDROID_VENDOR_HOOKS", "ANDROID_KABI_RESERVE", "ANDROID_VENDOR_OEM_DATA",
    "ANDROID_USB_CONFIGFS_UEVENT", "ZRAM_ANDROID_IOCTL",
    "KPROBES", "KPROBE_EVENTS", "FTRACE", "TRACING", "TRACEPOINTS",
    "BPF_LSM", "BPF_JIT_ALWAYS_ON", "BPF_EVENTS",
    "SECURITY_LANDLOCK", "SECURITY_SAFESETID",
    # r44：ACK/GKI BTF/sched_ext/debug_kinfo/UID_SYS_STATS/memfd ashmem shim 与 GKI 核心配置
    "DEBUG_INFO", "DEBUG_INFO_DWARF5", "DEBUG_INFO_BTF", "BPF_SYSCALL", "BPF_JIT",
    "SCHED_CLASS_EXT", "ANDROID_DEBUG_KINFO", "UID_SYS_STATS", "MEMFD_ASHMEM_SHIM",
    "PROFILING", "TASK_IO_ACCOUNTING", "KALLSYMS",
    "TASK_DELAY_ACCT", "CFS_BANDWIDTH", "CPUSETS_V1", "BINFMT_MISC", "ANON_VMA_NAME",
    "LRU_GEN", "LRU_GEN_ENABLED", "USERFAULTFD", "BLK_CGROUP_IOPRIO", "CMA_SYSFS",
    "MSEAL_SYSTEM_MAPPINGS", "UDMABUF", "BLK_DEV_ZONED",
    "CRYPTO_DES", "CRYPTO_ADIANTUM", "CRYPTO_HCTR2", "CRYPTO_CHACHA20POLY1305", "CRYPTO_BLAKE2B",
    "MSDOS_FS", "UNICODE",
    "NLS_CODEPAGE_737", "NLS_CODEPAGE_775", "NLS_CODEPAGE_850", "NLS_CODEPAGE_852",
    "NLS_CODEPAGE_855", "NLS_CODEPAGE_857", "NLS_CODEPAGE_860", "NLS_CODEPAGE_861",
    "NLS_CODEPAGE_862", "NLS_CODEPAGE_863", "NLS_CODEPAGE_864", "NLS_CODEPAGE_865",
    "NLS_CODEPAGE_866", "NLS_CODEPAGE_869", "NLS_CODEPAGE_932", "NLS_CODEPAGE_949",
    "NLS_CODEPAGE_874", "NLS_ISO8859_8", "NLS_CODEPAGE_1250", "NLS_CODEPAGE_1251",
    "NLS_ASCII", "NLS_ISO8859_2", "NLS_ISO8859_3", "NLS_ISO8859_4", "NLS_ISO8859_5",
    "NLS_ISO8859_6", "NLS_ISO8859_7", "NLS_ISO8859_9", "NLS_ISO8859_13",
    "NLS_ISO8859_14", "NLS_ISO8859_15", "NLS_KOI8_R", "NLS_KOI8_U",
    "NLS_MAC_ROMAN", "NLS_MAC_CELTIC", "NLS_MAC_CENTEURO", "NLS_MAC_CROATIAN",
    "NLS_MAC_CYRILLIC", "NLS_MAC_GAELIC", "NLS_MAC_GREEK", "NLS_MAC_ICELAND",
    "NLS_MAC_INUIT", "NLS_MAC_ROMANIAN", "NLS_MAC_TURKISH",
    "F2FS_UNFAIR_RWSEM", "EROFS_FS_PCPU_KTHREAD", "QFMT_V2",
    "TLS", "XFRM_MIGRATE", "XDP_SOCKETS",
    "NET_IPIP", "NET_IPGRE_DEMUX", "NET_IPGRE", "NET_IPVTI", "INET_DIAG_DESTROY",
    "IPV6_OPTIMISTIC_DAD", "IPV6_MIP6", "IPV6_VTI", "IPV6_GRE", "IPV6_MROUTE",
    "IPV6_MROUTE_MULTIPLE_TABLES", "NF_CONNTRACK_PROCFS", "NETFILTER_XT_TARGET_DSCP",
    "NETFILTER_XT_MATCH_CONNBYTES", "NETFILTER_XT_MATCH_L2TP",
    "NET_SCH_MULTIQ", "NET_SCH_NETEM", "NET_SCH_CODEL", "CLS_U32_MARK",
    "NET_CLS_FLOW", "NET_CLS_BPF", "NET_CLS_MATCHALL", "NET_EMATCH",
    "NET_EMATCH_CMP", "NET_EMATCH_NBYTE", "NET_EMATCH_U32", "NET_EMATCH_META",
    "NET_EMATCH_TEXT", "NET_ACT_POLICE", "NET_ACT_SKBEDIT", "NET_ACT_BPF",
    "VSOCKETS", "WIREGUARD", "IFB", "DUMMY", "PPP", "PPP_BSDCOMP", "PPP_DEFLATE",
    "PPP_MPPE", "PPTP", "PPPOL2TP", "L2TP", "MACSEC",
    "USB_CONFIGFS_F_MIDI", "USB_CONFIGFS_F_UVC", "HIDRAW", "USB_HIDDEV",
    "HID_BATTERY_STRENGTH", "TYPEC_DP_ALTMODE",
    "THERMAL_NETLINK", "THERMAL_GOV_BANG_BANG", "THERMAL_GOV_USER_SPACE",
    "POWERCAP", "IDLE_INJECT", "CPU_IDLE_THERMAL", "DEVFREQ_GOV_PERFORMANCE", "DEVFREQ_GOV_POWERSAVE",
    "DEVFREQ_GOV_PASSIVE", "REMOTEPROC_CDEV", "RPMSG_CHAR", "SND_HRTIMER",
    # r45: GKI peripheral/block/HID/UIO configs
    "BLK_DEV_RAM",
    "BLK_DEV_UBLK",
    "DM_SNAPSHOT",
    "MMC_CRYPTO",
    "USB_ANNOUNCE_NEW_DEVICES",
    "LEDS_TRIGGER_TRANSIENT",
    "UIO",
    "INPUT_JOYSTICK",
    "JOYSTICK_XPAD",
    "SCSI_SCAN_ASYNC",
    "CMA_DEBUGFS",
    "CPU_FREQ_GOV_POWERSAVE",
    "CPU_FREQ_GOV_CONSERVATIVE",
    "HID_APPLE",
    "HID_PRODIKEYS",
    "HID_ELECOM",
    "HID_UCLOGIC",
    "HID_LOGITECH",
    "HID_LOGITECH_DJ",
    "HID_MAGICMOUSE",
    "HID_MICROSOFT",
    "HID_NINTENDO",
    "HID_PICOLCD",
    "HID_PLANTRONICS",
    "HID_PLAYSTATION",
    "PLAYSTATION_FF",
    "HID_ROCCAT",
    "HID_SONY",
    "SONY_FF",
    "HID_STEAM",
    "HID_WACOM",
    "HID_WIIMOTE",
    # r48: GKI-style module ABI 基础设施
    "MODULES", "MODULE_UNLOAD", "MODVERSIONS", "GENDWARFKSYMS",
    "MODULE_SIG", "MODULE_SIG_ALL", "MODULE_SIG_SHA256",
    "DEBUG_INFO_BTF_MODULES", "MODULE_ALLOW_BTF_MISMATCH",
]

# Image 二进制里必须存在的 ACK/GKI 特性符号/类名（来自内核 kallsyms/字符串表）。
REQUIRED_IMAGE_STRINGS = [
    "android_usb",
    "android_vh_do_send_sig_info",
    "android_vh_cgroup_attach",
    "android_vh_cpufreq_online",
    "android_vh_rproc_recovery",
    "android_vh_timer_calc_index",
    "android_rvh_selinux_avc_lookup",
    "android_rvh_shmem_get_folio",
    "google,debug-kinfo",
    "uid_cputime",
    "uid_procstat",
    "android_vh_mpam_set",
    "android_vh_arch_set_freq_scale",
    "android_vh_rproc_recovery_set",
    "android_vh_cpuidle_psci_enter",
    "android_vh_cpuidle_psci_exit",
    "android_vh_iommu_iovad_alloc_iova",
    "android_vh_iommu_iovad_free_iova",
    "android_vh_gic_set_affinity",
    "android_vh_ufs_send_tm_command",
    "android_vh_ufs_send_uic_command",
    "android_vh_ufs_send_command",
    "android_vh_ufs_fill_prdt",
    "android_vh_ufs_prepare_command",
    "android_vh_ufs_compl_command",
    "android_vh_ufs_check_int_errors",
    "android_vh_ufs_update_sysfs",
    "android_vh_ptype_head",
    "android_vh_printk_caller",
    "android_vh_printk_ext_header",
    "android_vh_ipi_stop",
    "android_vh_wq_lockup_pool",
    "android_vh_sysrq_crash",
    "android_vh_allow_domain_state",
    "module_layout",
    "__put_task_struct",
    "utf8_data_table",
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
    check(cfg.get("UCLAMP_BUCKETS_COUNT") == "20",
          "CONFIG_UCLAMP_BUCKETS_COUNT=20",
          f"实际={cfg.get('UCLAMP_BUCKETS_COUNT', 'unset')}")

    for s in REQUIRED_COMPAT_STRINGS:
        check(s.encode() in image, f"Image 含兼容串 {s}")
    for s in REQUIRED_IMAGE_STRINGS:
        check(s.encode() in image, f"Image 含 ACK/GKI 符号 {s}")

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
          f"{len(REQUIRED_IMAGE_STRINGS)} ack/gki strings, "
          f"{len(nodes)} dtb nodes, unmatched={len(unmatched)}, failed={failed}")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
