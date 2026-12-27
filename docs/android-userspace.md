# Android 用户态所需内核配置（r34）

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
