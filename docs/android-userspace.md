# Android 用户态所需内核配置（r34/r35）

Mi 8 的 AnyKernel3 包替换 boot 内核但保留原 Android ramdisk/系统分区，因此内核除驱动外还必须内建 Android 用户态依赖。r34 审计发现此前虽然 CI 里写了 `--enable DM_VERITY`，但 `BLK_DEV_DM` 仍是 `=m`，Kconfig 会把 `DM_VERITY` 限制成 `=m`，而构建只产出 `Image` 不打包模块，导致 dm-verity 实际没有编进内核；同时 F2FS、dm-crypt、overlayfs、SELinux、ext4/f2fs 文件加密均缺失或为模块。r34 已全部改为内建并加入 `check_image.py` 强制断言。

## 已内建配置

| 类别 | 配置 | 用途 |
|---|---|---|
| device-mapper | `BLK_DEV_DM=y`、`DM_VERITY=y`、`DM_CRYPT=y` | Android AVB/dm-verity 只读系统分区校验、userdata dm-crypt 加密 |
| 文件系统 | `F2FS_FS=y`、`F2FS_FS_XATTR=y`、`F2FS_FS_POSIX_ACL=y`、`F2FS_FS_SECURITY=y`、`F2FS_FS_COMPRESSION=y`、`F2FS_FS_LZO/LZ4/ZSTD=y` | Android data/cache 常见 F2FS 分区、SELinux xattr、压缩文件 |
| 文件加密 | `FS_ENCRYPTION=y`、`FS_ENCRYPTION_INLINE_CRYPT=y`、`CRYPTO_XTS=y` | Android FBE/FDE（ext4/f2fs 文件级加密，AES-XTS） |
| OverlayFS | `OVERLAY_FS=y` | Android system/vendor/product 动态分区叠加挂载 |
| SELinux | `SECURITY_NETWORK=y`、`SECURITY_SELINUX=y`、`SECURITY_SELINUX_BOOTPARAM=y`、`SECURITY_SELINUX_DEVELOP=y`、`CONFIG_LSM` 含 `selinux` | Android SELinux 策略加载与 enforcing/permissive 切换 |
| EROFS | `EROFS_FS=y`、`EROFS_FS_ZIP=y`、`EROFS_FS_ZIP_LZMA=y`、`EROFS_FS_ZIP_ZSTD=y`、`EROFS_FS_ZIP_DEFLATE=y` | Android 只读系统分区 EROFS 及常见压缩算法 |

## r35 新增：内存压缩、网络防火墙/VPN 与 OTG 外设

r35 继续审计 Android 用户态依赖，发现大量驱动仍是 `=m`（当前 CI 只编 `Image`，不打包模块，等价于缺失），且 ZRAM/PSI/nftables/iptables/IPsec 完全未启用。现已一次性全部改为内建并加入 `check_image.py` 断言（147→307 项）：

| 类别 | 配置 | 用途 |
|---|---|---|
| 内存压缩 | `ZRAM=y`、`ZSMALLOC=y`、`ZRAM_BACKEND_LZ4/LZO/ZSTD=y`、`ZRAM_DEF_COMP_LZ4=y`、`ZRAM_WRITEBACK=y`、`ZRAM_MULTI_COMP=y`、`PSI=y` | Android lmkd/zram swap、内存压力 `/proc/pressure` 统计 |
| 防火墙（nftables） | `NF_TABLES=y`、`NF_TABLES_INET/IPV4/IPV6/ARP/NETDEV/BRIDGE=y`、`NFT_CT/NAT/MASQ/REDIR/REJECT/LOG/LIMIT/CONNLIMIT/COMPAT/HASH/FIB_*` | Android netd nftables 规则、NAT/端口转发/连接跟踪 |
| 防火墙（iptables 兼容） | `NETFILTER_XTABLES_LEGACY=y`、`IP_NF_IPTABLES(_LEGACY)=y`、`IP_NF_FILTER/MANGLE/NAT/RAW/SECURITY=y`、`IP6_NF_*` 对应项、`IP_NF_ARPTABLES/ARPFILTER/ARP_MANGLE=y`，以及 xt MARK/owner/comment/multiport/addrtype/conntrack/state/tcp mss/idletimer/masquerade/redirect 等 | 旧版 iptables/ip6tables/arptables 规则与透明代理、空闲连接跟踪 |
| VPN/IPsec | `XFRM_USER=y`、`XFRM_INTERFACE=y`、`NET_KEY=y`、`INET_AH/ESP/IPCOMP=y`、`INET6_AH/ESP/IPCOMP=y` | Android VPN (IKEv2/IPsec) 与 xfrm 虚拟接口 |
| 桥接/QoS | `BRIDGE=y`、`BRIDGE_NETFILTER=y`、`VETH=y`、`NET_SCH_HTB/FQ/FQ_CODEL/PRIO/SFQ/TBF/RED/INGRESS=y`、`NET_CLS_U32/FW/BASIC/FLOWER=y`、`NET_ACT_GACT/MIRRED=y` | 热点 tethering 桥、VPN 虚拟网卡、流量整形与重定向 |
| 电源/调度 | `PM_WAKELOCKS=y`、`UCLAMP_TASK=y`、`UCLAMP_TASK_GROUP=y`、`CPU_IDLE_GOV_TEO=y` | Android `/sys/power/wake_lock` 兼容接口、schedutil uclamp、TEO 空闲调度 |
| 加密加速 | `CRYPTO_ZSTD=y`、`CRYPTO_LZ4/LZO/DEFLATE=y`、`CRYPTO_AES_ARM64_NEON_BLK=y`、`CRYPTO_AES_ARM64_BS=y` | ZRAM/EROFS/F2FS 压缩与 dm-crypt/fscrypt AES-XTS 硬件加速 |
| OTG 主机/外设 | `USB_ACM=y`、`USB_SERIAL` 及 CP210x/FTDI/OPTION/WWAN、`USB_USBNET` + CDC ECM/NCM/RNDIS/AX8817x/AX88179/SMSC95xx/DM9601/RTL8152/RTL8153、`USB_UAS=y`、`USB_MASS_STORAGE=y`、`SND_USB_AUDIO=y`、`USB_VIDEO_CLASS=y`、`HID_MULTITOUCH=y`、`USB_CONFIGFS_F_HID/UAC2=y` | Type-C OTG 接 U 盘/键鼠/网卡/声卡/摄像头/串口，以及 USB gadget HID/UAC2 |
| 外部存储文件系统 | `EXFAT_FS=y`、`NTFS3_FS=y`、`NTFS3_FS_POSIX_ACL=y`、`ISO9660_FS=y`、`UDF_FS=y`、`SQUASHFS_ZSTD=y` | OTG U 盘/SD 读卡器常见文件系统 |

另外 `drivers/iio/light/tmd2725.c` 增加 `system_sleep` suspend/resume：休眠时关闭 ALS/PS 使能，唤醒时恢复 `PON|AEN|PEN`，避免休眠期间传感器持续采样。

## r37 新增：策略路由、蓝牙 LE/PAN/HID、自动休眠、DM 与安全加固

r37 继续审计 Android 用户态依赖，一次性补齐 46 项并加入 `check_image.py`（307→353 项）；原计划的 `NET_IP_TUNNEL` 是无 prompt 的 select 符号，当前被 `IPV6_SIT=m` 带成 `=m`，不能单独 `=y`，未列入强制断言：

| 类别 | 配置 | 用途 |
|---|---|---|
| 策略路由/多网络 | `IP_ADVANCED_ROUTER=y`、`IP_MULTIPLE_TABLES=y`、`IPV6_MULTIPLE_TABLES=y`、`CGROUP_NET_CLASSID/PRIO=y`、`VLAN_8021Q=y`、`NETFILTER_XTABLES_COMPAT=y`、`BRIDGE_NF_EBTABLES(_LEGACY)=y` | Android netd `ip rule` 多网络/VPN/热点 tethering、32 位 iptables/ebtables 兼容、IP 隧道/VLAN |
| 套接字诊断 | `INET_UDP_DIAG=y`、`UNIX_DIAG=y`、`NETLINK_DIAG=y`、`PACKET_DIAG=y`、`XFRM_STATISTICS=y`、`QRTR_TUN=y` | `ss`/netd 诊断、xfrm 统计、QRTR TUN 调试 |
| 防火墙扩展 | `NETFILTER_XT_MATCH_BPF/CGROUP/CONNLABEL/SOCKET/STATISTIC/TIME=y`、`NETFILTER_XT_TARGET_AUDIT/TPROXY=y` | Android netd/透明代理/审计/流量统计常用 xt 匹配与目标 |
| 蓝牙 | `BT_LE=y`、`BT_RFCOMM=y`、`BT_RFCOMM_TTY=y`、`BT_BNEP=y`、`BT_BNEP_MC_FILTER=y`、`BT_BNEP_PROTO_FILTER=y`、`BT_HIDP=y`、`BT_HCIUART_QCA=y`、`BT_QCA=y` | BLE、蓝牙网络共享 PAN/BNEP、RFCOMM、蓝牙 HID 输入设备；此前 `BT_LE`/RFCOMM/BNEP 未启用 |
| 自动休眠 | `PM_AUTOSLEEP=y`、`PM_USERSPACE_AUTOSLEEP=y`、`PM_WAKELOCKS=y` | Android `/sys/power/wakeup_count`、autosleep 与 wake lock 电源管理 |
| WiFi 测试模式 | `NL80211_TESTMODE=y` | WCN3990/ath10k 校准/测试模式命令 |
| device-mapper/密钥 | `DM_VERITY_FEC=y`、`DM_VERITY_VERIFY_ROOTHASH_SIG=y`、`ENCRYPTED_KEYS=y`、`TRUSTED_KEYS=y`、`DM_ZERO=y`、`DM_MIRROR=y` | dm-verity FEC 恢复、root hash 签名校验、内核密钥环 |
| 安全加固 | `HARDENED_USERCOPY=y`、`FORTIFY_SOURCE=y`、`SLAB_FREELIST_HARDENED/RANDOM=y`、`SHUFFLE_PAGE_ALLOCATOR=y`、`INIT_ON_ALLOC_DEFAULT_ON=y`、`RANDOMIZE_KSTACK_OFFSET_DEFAULT=y` | Android 推荐内核安全加固 |

## r38 新增：FUSE、fs-verity 与 IPv6 SIT

r38 补齐 Android 存储与完整性校验依赖，并把 r37 的 `NET_IP_TUNNEL` caveat 一并解决（`check_image.py` 353→359 项）：

| 类别 | 配置 | 用途 |
|---|---|---|
| 模拟存储 | `FUSE_FS=y`、`FUSE_PASSTHROUGH=y` | Android vold/FUSE 模拟存储（`/sdcard`、`/storage/emulated`）与 passthrough 加速；此前为 `=m`，只出 Image 时不可用 |
| 文件完整性 | `FS_VERITY=y`、`FS_VERITY_BUILTIN_SIGNATURES=y` | ext4/f2fs 文件级 fs-verity（APK/APEX 只读完整性校验）及内建 PKCS#7 签名验证 |
| IPv6 隧道 | `IPV6_SIT=y`、`NET_IP_TUNNEL=y` | SIT/6to4 兼容隧道；`NET_IP_TUNNEL` 为无 prompt 的 select 符号，由 `IPV6_SIT=y` 自动置为 `=y` |

## 实机检查（r35 增补）

- `/proc/pressure/cpu|memory|io` 是否存在并持续更新；`/proc/swaps` 与 `/sys/block/zram0/{disksize,comp_algorithm,mm_stat}`。
- `/proc/net/ip_tables_names`、`ip6_tables_names`、`arp_tables_names` 与 `nft list ruleset` 是否可用；`/proc/net/xfrm_stat` 是否可读。
- 插 OTG U 盘/键鼠/网卡后，`/sys/bus/usb/devices/*`、`/sys/class/udc/*/state`、`dmesg | grep -E 'usb|uas|exfat|ntfs'` 是否有枚举记录。
- `scripts/collect-dipper-diag.sh` 已自动采集以上内容。
- r37 新增采集：`ip rule show` / `ip -6 rule show`、`/sys/power/autosleep`、`/sys/power/wakeup_count`、`/sys/power/wake_lock`、`hciconfig -a`/`btmgmt info`/`/sys/class/bluetooth/hci*`，以及 `dmesg` 中 `bluetooth|hci0|btqca|PM: suspend|tas2557|bu63164|bu64753|imx363|s5k3t1|tmd2725` 过滤。
- r38 新增采集：`media-ctl -p`/`v4l2-ctl --list-devices`/v4l-subdev 枚举、`iio_info` 与 IIO `buffer/enable`、`amixer -c 0 controls`、TAS2557/WCD934x/SoundWire 日志过滤；`check_dtb.py` 增加 OV7251 供电/时钟/链路频率断言。

## 关键注意点

- `CONFIG_LSM` 必须显式包含 `selinux`。主线 defconfig 默认选择 `DEFAULT_SECURITY_DAC` 时，LSM 字符串为 `landlock,...,bpf`，即使打开 `SECURITY_SELINUX=y` 也不会启用 SELinux；r34 已切到 `DEFAULT_SECURITY_SELINUX` 并显式写入 `landlock,lockdown,yama,loadpin,safesetid,selinux,ipe,bpf`。
- `DM_VERITY`、`DM_CRYPT` 必须在 `BLK_DEV_DM=y` 之后再依赖 Kconfig 解析；`scripts/config --enable` 写入后要经过 `olddefconfig`，最终以 `check_image.py` 从 `Image` 提取的内嵌 `.config` 为准。
- 不要为了体积把这些配置留成 `=m`：当前 CI 只构建 `Image`，不打包 `modules`，`=m` 等价于用户态不可用。

## 实机检查

刷入后可用 `scripts/collect-dipper-diag.sh /sdcard/dipper-diag.txt` 一次性采集：

- `/sys/fs/selinux/enforce`（SELinux 是否启用及当前模式）
- `/proc/mounts` 中 `/data`、`/system`、`/vendor`、`/product` 等挂载类型（f2fs / overlay / erofs）
- `/dev/block/mapper` 与 `/dev/block/by-name` 列表（dm-linear/verity/crypt 设备是否建立）
- `dmesg` 中 `dm-verity|dm-crypt|f2fs|overlay|selinux|avc` 关键日志
