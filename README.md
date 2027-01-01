# kernel-dipper

Xiaomi Mi8 (dipper / SDM845) 的 mainline 7.4 编译仓库。

- 基础内核：Linux mainline `v7.4`（kernel.org `linux-7.4.tar.xz`，带 SHA-256 校验）
- 设备支持：sdm845-mainline `sdm845/7.1-dev` 的 dipper MR 补丁（在 7.4 上尽量应用，DTS 以本仓库 `dts/` 覆盖为准）
- 构建工具优化：源码包下载替代 git clone、ccache + GitHub Actions 缓存；C Binder 回补，避免引入 Rust 工具链
- 本仓库 `dts/` 下是修过 DTC 报错后的 DTS 文件，构建时覆盖到内核树

构建方式：GitHub Actions（`ubuntu-24.04` runner）。产物为 `sdm845-xiaomi-mi8-dipper.dtb`。

## r50：可复现构建 + 固定开发签名密钥 / CMS 验签（2027-01-01）

- **可复现构建**：固定 `KBUILD_BUILD_USER=dipper-builder`、`KBUILD_BUILD_HOST=kernel-dipper`、`KBUILD_BUILD_VERSION=1`、`KBUILD_BUILD_TIMESTAMP="2027-01-01 00:00:00 UTC"`，消除 UTS version 字符串中的 runner 主机名/时间戳漂移；启用 `CONFIG_MODULE_SIG_KEY="dipper-dev-signing.pem"`，改用仓库内固定公开开发签名密钥 `gki/keys/dipper-dev-signing.pem`（RSA 2048 自签，CN=`Mi8 Dipper public reproducible-build key`，证书 SHA-256 指纹 `1F:B9:C5:24:45:C3:2A:A5:34:E4:5E:56:3C:DA:E4:B1:A2:BB:75:AF:07:A2:22:C7:BE:8B:B1:3E:7A:3D:9F:2D`，说明见 `gki/keys/README.md`），避免每次 runner 随机生成签名密钥；在 Build Image 与 GKI 探针构建中固定 `PAHOLE_FLAGS` 的 `-j1`，消除 pahole 并行 BTF 编码对同名 static 函数/类型排序的非确定性。
- **验证强化**：`scripts/check_gki_abi.py` 新增 `--signing-key`，强制检查 `CONFIG_MODULE_SIG_KEY` 为固定值、Image 含 `dipper-builder@kernel-dipper` 与固定 UTS 时间戳、Image 内嵌固定证书 DER；探针 `.ko` 从签名尾段提取 detached CMS DER，用固定证书做 `openssl cms -verify` 真实验签（`CMS Verification successful`）。
- **可复现性实测**：同一最终提交 `9981677` 的两次 CI（`53139747308` / `53140484261`）success，全部产物逐字节一致：`Image_out` 111,794,688 字节（SHA-256 `c38ad500e7b9c49e7b1662d14b6424187832a96f44bfbdd8010700acdb60097f`）、两份 DTB 仍为 `1d9adff9…` / `afb9c37b…`、`gki_probe.ko` 312,422 字节（SHA-256 `cb43e34b245d393098364f36694b01e4c2bdd058429333aed5b61470df482e5f`）、`vmlinux.symvers`、`gki-abi-report.txt`、`kmi-symbols.txt` 全部一致。此前 r50 首跑（`0d0a625`）因探针签名证书断言失败、修复后（`3305eea`）两次构建因 `pahole -j` 并行 BTF 编码差异导致 Image 哈希不同，均已定位并修复。可复现性结论仅限当前 `ubuntu-24.04` runner 与工具链版本，runner 镜像/工具链升级后哈希可能变化。
- **校验与交付**：`check_image` 629 configs / 54 compat / 37 ack/gki strings / 1063 节点 `unmatched=0 failed=0`，Goodix 431 / FPC 429 项通过；GKI 报告 `RESULT: FAILED=0`（base 3/3、19283 导出符号、db845c 96.4%、pixel 95.6%、探针 `__versions` 4 项 CRC 全匹配、`.BTF`/`.BTF.base`、固定证书 CMS 验签全部通过）。`Mi8-7.4.0-MI8-7400-r50-AnyKernel3.zip` 79,078,184 字节（SHA-256 `302d3f8c9c9b07a668d178ccb0bd954ef2d139ef6159549e3422d481fca961dd`），双 `Image.gz-dtb*` 各 38,570,380 字节并已校验 gzip 负载等于 Image、尾段 DTB 逐字节一致；`Mi8-r50-GKI-ABI-artifacts.zip` 428,594 字节（SHA-256 `e1ff5a615582f7808fa95006beba60fc43b5a7a216ce59054920169efd17fbcb`，非刷机包）。
- **安全边界**：`gki/keys/dipper-dev-signing.pem` 是公开非机密开发/测试密钥，且当前 `CONFIG_MODULE_SIG_FORCE` 未开启，不提供防篡改/来源认证；将来启用 `MODULE_SIG_FORCE` 或正式发布需换仓库外/Secret 私钥重新构建。仍是 Linux 7.4 主线自建 KMI，非官方 Android GKI/KMI 认证。

## r49：GKI base 探针 __versions 全量 CRC 对齐（2027-01-01）

- 在 r48 方案 A+ 基础上强化 `gki/probe/gki_probe.c` 与 `scripts/check_gki_abi.py`：探针显式引用 `__put_task_struct` 与 `utf8_data_table`（`module_layout` 由 modpost 自动加入），`__versions` 4 项（另含 `_printk`）全部与 `vmlinux.symvers` CRC 一致；脚本解析 ELF64 `__versions` 逐项对照 CRC，并将 `.BTF`/`.BTF.base` 改为强制断言。
- CI `53126181520`（`5af6f03`）success，约 7 分钟；`check_image` 629 configs / 54 compat / 37 ack/gki strings / 1063 节点 `unmatched=0 failed=0`，Goodix 431 / FPC 429 项通过；GKI 报告 `RESULT: FAILED=0`，探针 `__versions` 4/4 CRC 匹配；Image 111,794,688 字节（SHA-256 `505ae81c428bf8551eb25da64ccd577f2c06a1c824c685b6557203e6218676a2`），两份 DTB 仍与 r44–r48 字节一致。
- 交付：`Mi8-7.4.0-MI8-7400-r49-AnyKernel3.zip` 79,291,220 字节（SHA-256 `ed7e26c5f596e75c3f0b06b8622f3be520c5d2c1afccf263795749ae55361209`）；`Mi8-r49-GKI-ABI-artifacts.zip` 428,026 字节（SHA-256 `b44b0f241df98a90d054408db76c5dd2f0f6f8aa211bcd68338ddca27074be81`，非刷机包）。仍是 Linux 7.4 主线自建 KMI，非官方 Android GKI/KMI 认证。

## 方案 A+：保持 mainline 7.4 的 GKI-style 模块 ABI（r48，2027-01-01）

- **路线调整**：不回退到 `android17-6.18`，继续以 Linux 7.4 mainline 为基线，保留 r43–r47 全部 ACK/GKI 特性、驱动、DTS 与 620 项配置；新增 GKI 模块 ABI 基础设施，详见 `gki/README.md`。
- **一次性补齐配置（620→629 项强制配置）**：`MODULES`、`MODULE_UNLOAD`、`MODVERSIONS`、`GENDWARFKSYMS`、`MODULE_SIG`、`MODULE_SIG_ALL`、`MODULE_SIG_SHA256`、`DEBUG_INFO_BTF_MODULES`、`MODULE_ALLOW_BTF_MISMATCH`；CI 增加 `libdw-dev`（gendwarfksyms）与 `openssl`。
- **GKI base 符号面**：采用官方 `android17-6.18` 的 `gki/aarch64/symbols/base`（参考提交 `1afe39edbe66c201d26f23f2e3396583238f6842`），校验 `module_layout`（CRC `0x7ce54ba9`）、`__put_task_struct`（`0x99e56f12`）、`utf8_data_table`（`0x6dc8de98`）均导出且 Image 可见，**3/3 通过**；`vmlinux.symvers` 共 **19283** 个导出符号。
- **外部探针模块**：新增 `gki/probe/` 与 `scripts/check_gki_abi.py`；CI 先 `modules_prepare` 生成 `scripts/module.lds`，再以本构建树编译 `gki_probe.ko` 并签名，校验 `.ko` 含 `__versions`、`module_layout` 版本依赖、`modversions` vermagic、`-MI8-7400`、`.modinfo`、模块签名与 `.BTF` 段均通过。
- **官方参考覆盖率（仅名称对齐，非二进制兼容）**：`db845c` 2021/2096（96.4%），`pixel` 2037/2130（95.6%）；CRC/类型图仍属于 7.4 自建 KMI，不能据此声称官方 KMI 认证。
- **校验**：首轮 CI `53114559254` 因未先 `modules_prepare` 缺 `scripts/module.lds` 在探针链接失败，补步骤后 CI `53118283069`（`62559b9`）success；`check_image` 输出 `required=629 configs, 54 compat strings, 37 ack/gki strings, 1063 dtb nodes, unmatched=0, failed=0`，Goodix 431 / FPC 429 项通过；Image `111,794,688` 字节（SHA-256 `36ea49db184d561303147ae18894e43a3d64ea7c87d01b38abe61b78b9174473`），两份 DTB 仍各 `132,441` 字节且哈希与 r44–r47 一致。
- **交付**：`Mi8-7.4.0-MI8-7400-r48-AnyKernel3.zip` `79,292,725` 字节（SHA-256 `c1cdf37e1f0c304a601f415b1c233b784718bf3cf5647c8d3bbde589473db620`），双 `Image.gz-dtb*` 各 `38,678,995` 字节并已校验尾段 DTB；`Mi8-r48-GKI-ABI-artifacts.zip` 为 GKI ABI 参考产物（非刷机包）。仍非官方 Android GKI 认证镜像。
- **范围限制**：7.4 mainline 无 `CONFIG_MODULE_SCMVERSION` 与 `MODULE_SIG_SHA1`，未回移；小米 8 驱动仍以内建 Image 为主，vendor 模块外置与真机 `insmod` 测试留待后续。

## 接入最后一个 vh hook：genpd allow_domain_state（50/50 vh，r47，2026-12-31）

- 新增 `patches/0022-pmdomain-wire-android-vh-allow-domain-state.patch`（1 个文件，1 个 hook 调用点）：在 `drivers/pmdomain/governor.c` 的 `__default_power_down_ok()` 起始处按 ACK `android17-6.18` 原语义接入 `android_vh_allow_domain_state(genpd, state, &allow)`，hook 将 `allow` 置为 false 时直接拒绝该 genpd 状态并让 governor 继续向更浅状态回退；include `<trace/hooks/pm_domain.h>`。
- 至此 **50/50 个唯一 `android_vh_*` hook 全部接线**（加 4 个 SELinux `android_rvh_*` 共 54 个唯一 hook、57 个调用点）；`scripts/check_image.py` 的 ACK/GKI 符号断言 33→**34** 项。
- 校验与交付：CI `52982353120`（`6fbb83c`）success；`check_image` 输出 `required=620 configs, 54 compat strings, 34 ack/gki strings, 1063 dtb nodes, unmatched=0, failed=0`，Goodix 431 / FPC 429 项通过；Image `110,676,480` 字节（SHA-256 `e254d114e77ade1a5e4538d97c8bdb13076975ecf500801b2c45d4eb05a88b72`），两份 DTB 与 r44–r46 字节一致；`Mi8-7.4.0-MI8-7400-r47-AnyKernel3.zip` `78,980,588` 字节（SHA-256 `6da137bd046352e8d533058ec13d916993bf1dcd8a0031086fd64fbc463a0e35`），双 `Image.gz-dtb*` 各 `38,516,248` 字节并已校验 gzip/DTB 尾段；仍非官方 GKI KMI 认证镜像，剩余仅实机验收。


## 接入剩余 Android vendor hook（49/50 vh，r46，2026-12-31）

- 新增 `patches/0021-trace-wire-remaining-android-vendor-hooks.patch`（15 个文件，新增 **26 个唯一 `android_vh_*` hook、27 个调用点**），把 ACK/GKI vendor hook 的 `vh` 覆盖从 r45 的 23 个唯一 vh（加 4 个 SELinux `rvh` 共 27 个唯一 hook/29 个调用点）扩展到 **49/50 个唯一 `vh` hook（加 4 个 SELinux `rvh` 共 53 个唯一 hook/56 个调用点）**：
  - 调度/拓扑：`arch_topology.c` 的 `android_vh_arch_set_freq_scale`、`android_vh_update_topology_flags_workfn`；`kernel/sched/deadline.c` 的 `android_vh_dump_dl_server`；`kernel/sched/rt.c` 的 `android_vh_dump_throttled_rt_tasks`；`kernel/workqueue.c` 的 `android_vh_wq_lockup_pool`。
  - CPU 空闲/切换：`arch/arm64/kernel/process.c` 的 `android_vh_mpam_set`；`drivers/cpuidle/cpuidle-psci.c` 的 `android_vh_cpuidle_psci_enter`/`exit`；`arch/arm64/kernel/smp.c` 的 `android_vh_ipi_stop`。
  - UFS（8 个调用点）：`drivers/ufs/core/ufshcd.c` 的 `android_vh_ufs_send_tm_command`、`android_vh_ufs_send_uic_command`、`android_vh_ufs_send_command`、`android_vh_ufs_fill_prdt`（可返回 err）、`android_vh_ufs_prepare_command`（可返回 err）、`android_vh_ufs_compl_command`、`android_vh_ufs_check_int_errors`、`android_vh_ufs_update_sysfs`。
  - DMA/中断/远程处理器：`drivers/iommu/dma-iommu.c` 的 `android_vh_iommu_iovad_alloc_iova`/`free_iova`；`drivers/irqchip/irq-gic.c` 的 `android_vh_gic_set_affinity`；`drivers/remoteproc/remoteproc_sysfs.c` 的 `android_vh_rproc_recovery_set`（enabled/disabled 两处）。
  - 网络/打印/调试：`net/core/dev.c` 的 `android_vh_ptype_head`；`net/core/sock.c` 的 `android_vh_do_wake_up_sync`；`kernel/printk/printk.c` 的 `android_vh_printk_caller`、`android_vh_printk_ext_header`（均支持 hook 覆写并设置返回标志）；`drivers/tty/sysrq.c` 的 `android_vh_sysrq_crash`。
- 适配 7.4 主线差异：7.4 UFS 已把 `ufshcd_send_command`/`ufshcd_compl_one_cqe` 改为接收 `struct scsi_cmnd *`，补丁在本地取 `struct ufshcd_lrb` 后接入；7.4 IOMMU 的 `iommu_dma_alloc_iova`/`free_iova` 签名与 ACK 6.18 不同，按本地可用 `dev/iovad/iova/size` 适配；7.4 printk 的两处调用头保留 `#ifdef CONFIG_PRINTK_CALLER` 结构。
- `scripts/check_image.py` 的 ACK/GKI 符号断言从 11 项扩展到 **33 项**，新增 22 个可导出 hook 符号检查；`check_dtb.py` 断言保持 Goodix 431 / FPC 429 项。
- 校验与交付：CI `52976467692`（`f19b6af`）success；`check_image` 输出 `required=620 configs, 54 compat strings, 33 ack/gki strings, 1063 dtb nodes, unmatched=0, failed=0`，Goodix 431 / FPC 429 项通过；Image `110,676,480` 字节（SHA-256 `4efb4a3c3fb9ba5c48c3a478059d581dedf1b5513c83270c60ff86bac3879f86`），两份 DTB 仍各 `132,441` 字节且 SHA-256 与 r44/r45 一致；`Mi8-7.4.0-MI8-7400-r46-AnyKernel3.zip` `78,972,016` 字节（SHA-256 `720aeacf82fe616fbb992b37d95c4d76d178dc3a3fa7fde5609a80910ffc27af`），双 `Image.gz-dtb*` 已校验 gzip 解压等于 Image 且尾段 DTB 逐字节一致。
- **范围说明**：唯一未接线的 `android_vh_allow_domain_state` 在 ACK `android17-6.18` 参考树自查未发现调用点，保留基础设施定义与导出供后续按需接入；仍非官方 GKI KMI 认证镜像。


## 扩展 Android vendor hook 调用点与 GKI 外设/块设备配置（r45，2026-12-31）

- 新增 `patches/0020-trace-expand-android-vendor-hook-callsites.patch`（13 个文件，16 个新 hook、18 个调用点），把 r43 编入的 29 组 vendor hook 从“有基础设施、11 个调用点”扩展到 **27 个唯一 hook、29 个调用点**：
  - 进程生命周期：`kernel/fork.c` 的 `android_vh_dup_task_struct`、`android_vh_free_task`。
  - 调度：`kernel/sched/core.c` 的 `android_vh_scheduler_tick`（适配 7.4 的 `sched_tick()` 命名）、`kernel/sched/wait.c` 的 `android_vh_set_wake_flags`、`kernel/sched/syscalls.c` 的 `android_vh_setscheduler_uclamp`（MIN/MAX 两处）、`kernel/sched/topology.c` 的 `android_vh_build_sched_domains`、`kernel/time/tick-common.c` 与 `kernel/time/tick-sched.c` 各一处 `android_vh_jiffies_update`。
  - 安全/系统调用：`kernel/bpf/syscall.c` 的 `android_vh_check_bpf_syscall`、`mm/util.c` 的 `android_vh_check_mmap_file`（`vm_mmap_pgoff` 返回前）。
  - CPU 空闲/切换：`drivers/cpuidle/cpuidle.c` 的 `android_vh_cpu_idle_enter`（允许 hook 修改 index，`target_state/broadcast` 移到 hook 之后赋值）与 `android_vh_cpu_idle_exit`；`arch/arm64/kernel/process.c` 的 `android_vh_is_fpsimd_save`（头文件无条件包含，避免被 `CONFIG_STACKPROTECTOR` 条件块吞掉）。
  - 休眠时间/打印：`kernel/time/sched_clock.c` 的 `android_vh_show_suspend_epoch_val`、`android_vh_show_resume_epoch_val`；`kernel/printk/printk.c` 的 `android_vh_printk_caller_id`、`android_vh_printk_hotplug`。
- 新增 32 项 GKI 外设/块设备/输入配置（强制配置 588→620）：`BLK_DEV_RAM`、`BLK_DEV_UBLK`、`DM_SNAPSHOT`、`MMC_CRYPTO`、`USB_ANNOUNCE_NEW_DEVICES`、`LEDS_TRIGGER_TRANSIENT`、`UIO`、`INPUT_JOYSTICK`、`JOYSTICK_XPAD`、`SCSI_SCAN_ASYNC`、`CMA_DEBUGFS`、`CPU_FREQ_GOV_POWERSAVE/CONSERVATIVE`，以及 `HID_APPLE/PRODIKEYS/ELECOM/UCLOGIC/LOGITECH/LOGITECH_DJ/MAGICMOUSE/MICROSOFT/NINTENDO/PICOLCD/PLANTRONICS/PLAYSTATION` + `PLAYSTATION_FF`、`HID_ROCCAT/SONY` + `SONY_FF`、`HID_STEAM/WACOM/WIIMOTE`。
- 校验：`scripts/check_image.py` 强制配置 588→620 项；CI `52964619908` 首次因 `fpsimd.h` 被 `#if defined(CONFIG_STACKPROTECTOR) && !defined(CONFIG_STACKPROTECTOR_PER_TASK)` 条件块包住而报 `implicit declaration of trace_android_vh_is_fpsimd_save`，改为无条件包含后提交 `ccba1c7`；CI `52965184991` success（复用 ccache，配置变更触发约 20 分钟重编）。`check_image.py` 输出 `required=620 configs, 54 compat strings, 11 ack/gki strings, 1063 dtb nodes unmatched=0 failed=0`，Goodix 431 / FPC 429 项通过；Image `110,680,576` 字节（SHA-256 `fbbe325d9c5fd6476d386efafbf1db525a19b65437c59efd7f99de8c5dcee140`），两份 DTB 仍各 `132,441` 字节且哈希与 r44 一致，`Mi8-7.4.0-MI8-7400-r45-AnyKernel3.zip` `78,979,753` 字节（SHA-256 `1c91161ba25e2cfa9fb114914225b3c485871d309fb007929ad02b8fb1aa8a07`）；Image 已被验证包含全部 16 个新增 hook 符号字符串。
- **范围说明**：仍不是官方 GKI KMI 认证镜像；`RT_SOFTIRQ_AWARE_SCHED` 在 7.4 无配置符号；29 组 hook 头文件中已接入 27 个唯一 hook，其余（UFS/GIC/IOMMU/MPAM/printk 扩展头等）保留基础设施供后续按需接入；r44 的 `ANDROID_DEBUG_KINFO` 仍保留 `_relative_pa = 0` 的 7.4 适配限制。


## 回移 ACK/GKI 深度特性：BTF/sched_ext、debug_kinfo、UID_SYS_STATS、memfd ashmem shim（r44，2026-12-31）

- 继续参考 `aosp-mirror/kernel_common` 的 `android17-6.18` 分支，在 r43 的接口层基础上把 GKI 侧更深的功能补齐：
  - **BTF + sched_ext**：启用 `DEBUG_INFO_BTF`、`DEBUG_INFO_DWARF5`、`BPF_SYSCALL`、`BPF_JIT`、`SCHED_CLASS_EXT`，关闭 `DEBUG_INFO_REDUCED`、`DEBUG_INFO_DWARF_TOOLCHAIN_DEFAULT`、`DEBUG_INFO_BTF_MODULES`；CI 安装 `dwarves` 提供 `pahole`，Image 内已确认存在 BTF 魔数段（`.BTF`），`sched_ext` 调度类可加载。
  - **ANDROID_DEBUG_KINFO**：新增 `drivers/android/debug_kinfo.c/.h`、`drivers/android/Kconfig` 的 `ANDROID_DEBUG_KINFO` 与 Makefile 条目；DTS 新增保留内存 `debug-kinfo@b0400000`（4KB，no-map）和平台设备节点 `debug_kinfo`（`compatible = "google,debug-kinfo"`、`memory-region = <&debug_kinfo_region>`），向用户态导出 kallsyms offsets/names 信息。适配 7.4 两处差异：普通 no-map 保留区不会填充 `rmem->priv`，驱动在该情况下用 `memremap(rmem->base, rmem->size, MEMREMAP_WB)` 映射；7.4 已移除 `kallsyms_relative_base` / `CONFIG_KALLSYMS_BASE_RELATIVE`，驱动删除该弱符号并令 `info->_relative_pa = 0`，`_offsets_pa` 仍取 `kallsyms_offsets`。
  - **UID_SYS_STATS**：新增 `drivers/misc/uid_sys_stats.c`（ACK 原版），提供 `/proc/uid_cputime`、`/proc/uid_io`、`/proc/uid_procstat`；7.4 主线移除了 `profile_event_register`/`PROFILE_TASK_EXIT`/`profile_task_exit`/`profile_munmap`，新增 `patches/0019-kernel-port-profile-task-exit-and-munmap-notifiers.patch` 在 `include/linux/profile.h`、`kernel/profile.c`、`kernel/exit.c`（`do_exit()` 调 `profile_task_exit(tsk)`）与 `mm/mmap.c`（`sys_munmap` 调 `profile_munmap(addr)`）回补该通知链；`UID_SYS_STATS` 依赖 `PROFILING && TASK_IO_ACCOUNTING`。
  - **MEMFD_ASHMEM_SHIM**：新增 `mm/memfd-ashmem-shim.c/.h/-internal.h` 与 `patches/0018-mm-shmem-add-memfd-ashmem-shim-ioctl.patch`，在 `mm/shmem.c` 的 `shmem_file_operations` 挂接 `.unlocked_ioctl = memfd_ashmem_shim_ioctl` 及 `CONFIG_COMPAT` 的 `.compat_ioctl`，让 memfd 支持旧 ashmem ioctl（`CONFIG_MEMFD_ASHMEM_SHIM`，依赖 `MEMFD_CREATE`）。
  - **GKI 核心配置**：新增 143 项强制配置（r43 445→588），涵盖 `TASK_DELAY_ACCT`、`CFS_BANDWIDTH`、`CPUSETS_V1`、`BINFMT_MISC`、`ANON_VMA_NAME`、`LRU_GEN`/`LRU_GEN_ENABLED`、`USERFAULTFD`、`BLK_CGROUP_IOPRIO`、`CMA_SYSFS`、`MSEAL_SYSTEM_MAPPINGS`、`UDMABUF`、`BLK_DEV_ZONED`、`CRYPTO_DES/ADIANTUM/HCTR2/CHACHA20POLY1305/BLAKE2B`、`MSDOS_FS`/`UNICODE` 及缺失 NLS 代码页、`F2FS_UNFAIR_RWSEM`、`EROFS_FS_PCPU_KTHREAD`、`QFMT_V2`、`TLS`、`XFRM_MIGRATE`、`XDP_SOCKETS`、`IPIP/GRE/VTI/MIP6`/路由多表、xtables/网络调度/ematch/cls/act、`VSOCKETS`、`WIREGUARD`、`IFB`、`DUMMY`、`PPP/PPTP/L2TP/MACSEC`、`USB_CONFIGFS_F_MIDI/UVC`、`HIDRAW`、`USB_HIDDEV`、`HID_BATTERY_STRENGTH`、`TYPEC_DP_ALTMODE`、`THERMAL_NETLINK`/`THERMAL_GOV_*`、`POWERCAP`/`IDLE_INJECT`/`CPU_IDLE_THERMAL`、`DEVFREQ_GOV_*`、`REMOTEPROC_CDEV`、`RPMSG_CHAR`、`SND_HRTIMER` 等。
- 校验：`scripts/check_image.py` 强制配置 445→588 项（去重后），ACK/GKI 符号串 8→11（新增 `google,debug-kinfo`、`uid_cputime`、`uid_procstat`），DTB 节点 1061→1063。r44 CI run `52910102290` success（`40319a7` 全量构建约 46 分钟，`9c79d05` 适配 kallsyms 后命中 ccache 增量约 3 分钟），`check_image.py` 输出 `required=588 configs, 54 compat strings, 11 ack/gki strings, 1063 dtb nodes unmatched=0 failed=0`，Goodix 431 / FPC 429 项通过；Image `109,935,104` 字节（SHA-256 `6c4f66bf4dd4a092ba97b00ce0151ab735c416bac46f90a545302f9648a029fa`），两份 DTB 各 `132,441` 字节（`1d9adff9eee2b41fb3661897306812d32cf02662df57b06ba5cf4cf00cab1128` / `afb9c37bedd03c38c1bfadc805b4ba63aa1cda9d438f147b52d14021229ca8f0`），`Mi8-7.4.0-MI8-7400-r44-AnyKernel3.zip` `78,360,388` 字节（SHA-256 `9c70248dfcc469b5584bfe5fd8ee58e9df4a9f3763b2e848a43fa473b9b5f105`）。
- **范围说明**：r44 仍是“ACK/GKI 关键特性与接口层回移”，不是官方 GKI KMI 认证镜像（mainline 7.4 无 ACK KMI 分支、无 vendor 模块/BSP 配套）；`RT_SOFTIRQ_AWARE_SCHED` 在 7.4 无配置符号无法启用；`ANDROID_DEBUG_KINFO` 在 7.4 上因 `kallsyms_relative_base` 已移除而导出 `_relative_pa = 0`（其余 offsets/names/token 地址仍正常导出）；r43 的 29 组 vendor hooks 仍为首批 11 个核心调用点。


## 回移 ACK/GKI Android 特性（r43，2026-12-30）

- 参考 `aosp-mirror/kernel_common` 的 `android17-6.18` 分支，把 mainline 7.4 缺失的 Android Common Kernel/GKI 关键接口层回移到本内核：
  - **Android vendor hooks**：新增 `drivers/android/vendor_hooks.c`、`include/linux/android_kabi.h`、`include/linux/android_vendor.h`，以及 29 个 `include/trace/hooks/*.h`（事件定义在 `include/trace/events/android_hooks_*.h`，使用独立 `TRACE_SYSTEM=android_hooks_<name>` 避免与主线 signal/avc 等 trace 系统重名）。在 `kernel/tracepoint.c` 实现 `android_rvh_probe_register()`（`ANDROID_VENDOR_HOOKS`，`EXPORT_SYMBOL_GPL`），并在 8 个核心文件接入 11 个调用点：`do_send_sig_info`、cgroup attach、timer calc_index、remoteproc recovery、prctl finished、SELinux AVC 4 个节点操作、file_open 检查、cpufreq online。
  - **KABI/OEM 预留**：启用 `ANDROID_KABI_RESERVE=y`、`ANDROID_VENDOR_OEM_DATA=y`，提供 `ANDROID_KABI_*` 与 `ANDROID_VENDOR_DATA`/`ANDROID_OEM_DATA` 宏。
  - **zram Android 进程写回 ioctl**：回移 `include/uapi/linux/zram_ioctl.h`，新增 `patches/0017-zram-add-android-process-writeback-ioctl.patch`（`ZRAM_ANDROID_IOCTL`，依赖 `ZRAM_WRITEBACK`）：按 pidfd 定位进程 VMA/PTE，用 7.4 的 `softleaf_from_pte()`/`softleaf_is_swap()` 与 `walk_page_range()`、`get_swap_device()` 扫描 swap 项，调用 7.4 zram 的 `init_pp_ctl()`/`scan_slots_for_writeback()`/`init_wb_ctl()`/`zram_writeback_slots()` 完成进程页写回；接口要求 `CAP_SYS_NICE` 并持 `zram->dev_lock` 写锁。
  - **USB configfs uevent**：新增 `patches/0016-usb-gadget-add-android-configfs-uevent.patch`（`ANDROID_USB_CONFIGFS_UEVENT`）：创建 `/sys/class/android_usb/android0/state` 并在 composite 关键状态变化时向用户态发送 `USB_STATE=CONNECTED/CONFIGURED/DISCONNECTED` uevent。
  - **GKI 风格配置**：启用 `ANDROID_VENDOR_HOOKS/KABI_RESERVE/VENDOR_OEM_DATA/USB_CONFIGFS_UEVENT`、`ZRAM_ANDROID_IOCTL`、`KPROBES`、`KPROBE_EVENTS`、`FTRACE`、`TRACING`、`TRACEPOINTS`、`BPF_LSM`、`BPF_JIT_ALWAYS_ON`、`BPF_EVENTS`、`SECURITY_LANDLOCK`、`SECURITY_SAFESETID`，并把 `UCLAMP_BUCKETS_COUNT` 从 5 调到 GKI 常用的 20。
- 校验：`scripts/check_image.py` 强制配置 430→445 项，并新增 8 个 ACK/GKI 符号字符串（`android_usb`、`android_vh_*`、`android_rvh_*`）与 `UCLAMP_BUCKETS_COUNT=20` 断言；r43 CI run `52773470980` success，`check_image` 445 configs / 54 compat / 8 ack/gki strings / 1061 dtb nodes `unmatched=0 failed=0`，Goodix 431 / FPC 429 项通过；Image 95,775,232 字节，两份 DTB 各 132,285 字节。
- **范围说明**：r43 是“ACK/GKI 关键特性与接口层回移”，不是官方 GKI KMI 认证内核（mainline 7.4 没有对应 ACK KMI 分支，且无 vendor 模块/BSP 配套）。暂未纳入：`SCHED_CLASS_EXT`（依赖 `DEBUG_INFO_BTF`，当前未启用）、`ANDROID_DEBUG_KINFO`（小米8 DTS 无 `google,debug-kinfo` reserved-memory 节点）、`RT_SOFTIRQ_AWARE_SCHED`（7.4 无对应配置符号）；vendor hooks 基础设施和 29 组 hook 已编入 Image，调用点首批接入上述 11 处。

## 补齐 32 位应用旧指令模拟、IPv6 Route Information 与 uinput（r42，2026-12-29）

- 对照下游 defconfig 剩余项：Android 仍有大量 32 位应用，主线默认 `ARMV8_DEPRECATED=n` 会让 SWP/SWPB、SETEND、CP15 barrier 等旧指令直接触发 SIGILL；本版启用 `ARMV8_DEPRECATED=y`、`SWP_EMULATION=y`、`SETEND_EMULATION=y`、`CP15_BARRIER_EMULATION=y`（运行时仍受 `abi.swp`/`abi.setend` sysctl 控制，不影响 64 位与默认安全策略）。
- 启用 `IPV6_ROUTE_INFO=y`（配合 r41 的 `IPV6_ROUTER_PREF` 解析路由器通告中的路由信息）与 `INPUT_UINPUT=y`（用户态虚拟输入设备，便于外设/自动化/兼容层）。
- `scripts/check_image.py` 强制配置 424→430 项。

## 补齐 Android ebtables/xtables 防火墙与连接跟踪 helper、编码/USB HID 配置（r41，2026-12-29）

- 对照下游 `dipper_user_defconfig` 与 7.4 主线 Kconfig 逐项审计发现：r37 虽然启用了 `BRIDGE_NF_EBTABLES(_LEGACY)`，但其下的 ebtables 表/匹配/目标全部为 `=n`（`BRIDGE_EBT_BROUTE`、`T_FILTER`、`T_NAT`、`ARP/IP/IP6/VLAN`、`DNAT/SNAT/REDIRECT`、`LOG/NFLOG` 等 20 项），Android 热点/网络共享走 ebtables 时会直接缺表；iptables 侧也缺少 `connlimit`、`connmark` 匹配、`dscp/esp/helper/iprange/length/mac/pkttype/quota` 匹配、`CLASSIFY/SECMARK/CONNSECMARK/TEE/TRACE` 目标与 IPv4/IPv6 `ah/ecn/rpfilter/ttl` 匹配，部分 VPN/热点 NAT 规则会报错。本版一次性全部改为 `=y`（共 21 项 xtables/IP 匹配与目标、20 项 ebtables 表）。
- 补齐网络地址转换/连接跟踪 helper 为内建：`NF_CONNTRACK_FTP/IRC/NETBIOS_NS/PPTP/SANE/TFTP/H323/AMANDA/SIP` 与 `NF_CONNTRACK_SECMARK`（对应 `NF_NAT_*` 按 Kconfig 默认自动内建），覆盖 Android tethering NAT helper、SIP/PPTP/TFTP 等常见场景。
- 补齐加密/IPv6/编码/输入与设备映射基础：`CRYPTO_MD5=y`（原为 `=m`，只出 Image 等于缺失，影响 HMAC-MD5 IPsec/旧式认证）、`CRYPTO_XCBC=y`、`CRYPTO_NULL=y`、`IPV6_ROUTER_PREF=y`、`IPV6_SUBTREES=y`、`NLS_UTF8=y`、`NLS_CODEPAGE_936=y`、`NLS_CODEPAGE_950=y`、`UHID=y`（Android 蓝牙 HID Device/用户态 HID）、`DM_UEVENT=y`（dm-verity/dm-crypt 事件上报）。
- `scripts/check_image.py` 将以上 61 个新配置全部加入强制断言（363→424 项），工作流显式启用并纳入配置确认输出；配置变更触发完整重编（ccache 复用未改文件，预计仍约 30–35 分钟）。

## EA8074 面板改用 MIPI DCS 亮度控制，禁用空载 PMI8998 WLED（r40，2026-12-29）

- 审计下游 `dipper-p0.dtsi` 与社区 dipper 补丁发现：Mi 8 的 Samsung EA8074 AMOLED 面板使用 `bl_ctrl_dcs` 亮度控制（0–1023，面板侧最小有效档位 2），而 PMI8998 WLED 在本板没有接 LED 灯串（社区补丁明确要求保持 disabled）；此前主线 DTS 却把 `backlight = <&pmi8998_wled>` 并启用 WLED，面板驱动 `panel-samsung-ea8074.c` 也没有任何 DCS 亮度更新回调，只初始化时固定写 `0x0000`，导致用户态背光节点不工作/亮度无法调节。
- 面板驱动新增内建 DCS 背光设备（`devm_backlight_device_register`，name 为 DSI 设备名 `ae94000.dsi.0`，`max_brightness=1023`，默认 1023）：`update_status` 通过 `mipi_dsi_dcs_set_display_brightness()`（DCS 0x51）下发亮度，非零值下限钳制到 2；`get_brightness` 通过 `mipi_dsi_dcs_get_display_brightness()` 回读；与 prepare/disable/ESD 恢复共用 `ctx->lock` 并检查 `active` 状态，面板未点亮时不下发 DCS 命令。若 DT 保留了外部 `backlight` phandle 仍优先兼容使用。
- 面板初始化 `_on()` 不再固定写 0，而是读取当前背光属性（准备阶段被 blank 时为 0，随后 `drm_panel_enable()` 的 `backlight_enable()` 会下发已保存亮度；ESD 重初始化时直接恢复当前亮度，避免恢复后黑屏）；`drm_panel_disable()` 先经 `backlight_disable()` 发 0 再关面板。
- `dts/sdm845-xiaomi-mi8-common.dtsi` 移除面板 `backlight = <&pmi8998_wled>`，把 `&pmi8998_wled` 改为 `status = "disabled"` 并注明无灯串；`scripts/check_dtb.py` 新增面板无外部 backlight phandle、`pmi8998_wled` status=disabled 断言（Goodix/FPC 各 +2 项）。
- `scripts/check_image.py` 新增强制断言 `DRM_PANEL_SAMSUNG_EA8074`、`BACKLIGHT_CLASS_DEVICE`、`SCSI_UFS_CRYPTO`、`QCOM_INLINE_CRYPTO_ENGINE`（359→363 项）；构建工作流中面板 Kconfig 依赖补上 `BACKLIGHT_CLASS_DEVICE`。本版不改内嵌 `.config`，复用 r39 ccache 增量构建。

## 面板 ESD 检测与自动恢复（r39，2026-12-28）

- 下游 `dipper-p0.dtsi` 给 EA8074 面板配置了 ESD 错误中断 `qcom,esd-err-irq-gpio = <&tlmm 52 0x2002>`（低电平触发），主线 `panel-samsung-ea8074.c` 此前完全没有接管该引脚，屏幕受静电冲击/异常掉电后无法自动恢复。
- 面板驱动新增可选 `esd-gpios` 支持：probe 时以 `GPIOD_IN` 获取并申请 `IRQF_ONESHOT | IRQF_TRIGGER_FALLING` 线程中断；检测到 ESD 后延时 50ms 在 `delayed_work` 中执行面板 reset + 重新下发完整初始化序列（exit sleep、page address、厂商 gamma/电源寄存器、TE、亮度、display on）。驱动新增互斥锁保护 prepare/disable/unprepare 与 ESD 恢复路径，并用 `active` 状态确保只在面板点亮期间恢复；休眠/关闭面板时 `cancel_delayed_work_sync()` 防止误触发。
- `dts/sdm845-xiaomi-mi8-common.dtsi` 面板节点新增 `esd-gpios = <&tlmm 52 GPIO_ACTIVE_LOW>`，新增 `panel_esd_default` pinctrl（gpio52、function=gpio、input-enable、bias-pull-up），`pinctrl-0` 同时引用 `panel_reset_default` 与 `panel_esd_default`。
- `scripts/check_dtb.py` 新增 ESD GPIO52 ACTIVE_LOW、`pinctrl-0` 含两状态、`panel-esd-default-state` 节点断言（Goodix 426→429 / FPC 424→427 项）；DTB 节点数 1060→1061，compatible 仍 54。
- 本版不改内核配置与工作流，可复用 r38 ccache 增量构建（仅面板驱动与 DTB 重编）。

## 补齐 Android FUSE/fs-verity 与 IPv6 SIT/NET_IP_TUNNEL，并为 OV7251 增加系统休眠（r38，2026-12-28）

- 继续审计 r37 内嵌 `.config` 发现 `FUSE_FS=m`（只出 Image 时等于缺失）、`FS_VERITY` 未启用：r38 改为 `FUSE_FS=y`、`FUSE_PASSTHROUGH=y`、`FS_VERITY=y`、`FS_VERITY_BUILTIN_SIGNATURES=y`，补齐 Android 模拟存储 FUSE、文件级完整性校验与 fs-verity 内建签名验证；同时启用 `IPV6_SIT=y` 后 `NET_IP_TUNNEL` 由 select 自动变为 `=y`（消除 r37 遗留 caveat）。`check_image.py` 强制配置 **353→359 项**。
- 新增 `patches/0014-media-i2c-ov7251-support-system-suspend-resume.patch`：把主线 OV7251 IR 摄像头驱动的 `SET_RUNTIME_PM_OPS` 改为 `DEFINE_RUNTIME_DEV_PM_OPS` + `pm_ptr`，使系统休眠时通过 `pm_runtime_force_suspend()` 真正断电、唤醒恢复，与 IMX363/S5K3M3/S5K3T1 对齐。
- `scripts/check_dtb.py` 增加 OV7251 三路供电（`vdddo/vddd/vdda-supply`）、`xclk=24MHz` 与 `link-frequencies` 含 240MHz 断言（Goodix 426 / FPC 424 项）。
- `scripts/collect-dipper-diag.sh` 增补 `media-ctl -p`、`v4l2-ctl --list-devices`、v4l-subdev 枚举、IIO `buffer/enable`/`iio_info`、`amixer controls` 与 TAS2557/WCD934x/SoundWire 日志采集，方便刷机后一次定位相机/传感器/音频问题。
- 本版不改 DTS，节点数仍 1060、compatible 仍 54。

## 补齐 Android 策略路由/蓝牙 LE/PAN/自动休眠与相机/音频系统休眠（r37，2026-12-27）

- 继续审计 r36 内嵌 `.config` 发现 Android 关键基础配置仍缺失：`IP_ADVANCED_ROUTER/IP_MULTIPLE_TABLES/IPV6_MULTIPLE_TABLES`（netd 策略路由/多网络/VPN 必需）、`BT_LE/RFCOMM/BNEP/HIDP`（BLE、蓝牙网络共享/HID）、`PM_AUTOSLEEP/PM_USERSPACE_AUTOSLEEP`（Android 自动休眠/wakeup_count）、`NL80211_TESTMODE`、`NETFILTER_XTABLES_COMPAT`、`BRIDGE_NF_EBTABLES(_LEGACY)`、`VLAN_8021Q/QRTR_TUN`、`DM_VERITY_FEC/DM_VERITY_VERIFY_ROOTHASH_SIG/ENCRYPTED_KEYS/TRUSTED_KEYS` 以及 Android 推荐的 `HARDENED_USERCOPY/FORTIFY_SOURCE/SLAB_FREELIST_*` 等加固项。r37 一次性补齐 46 项改为 `=y`，`check_image.py` 强制断言 307→353 项（`NET_IP_TUNNEL` 是无 prompt 的 select 项，当前被 `IPV6_SIT=m` 带成 `=m`，不列入强制断言；其余 46 项全部 `=y`）。
- 相机电源管理：`BU63164` OIS 增加 system suspend/resume（休眠前写 SERVO_ONLY 并关电，若此前 enabled 则唤醒后重新下载固件并恢复 OIS_ON）；`BU64753` VCM、`IMX363`、`S5K3T1` 从仅 runtime PM 改为 `DEFINE_RUNTIME_DEV_PM_OPS`，系统休眠时也会强制断电、唤醒恢复，避免相机管线跨休眠漏电/失效。
- 音频：`TAS2557` 增加 ASoC component suspend/resume（休眠前安全 shutdown，若此前在播放则唤醒后按 current_program/current_rate 重载固件并恢复 startup/unmute）；新增可选 DT 属性 `ti,calibration-filename` 覆盖校准文件路径，默认仍 `ti/tas2557/tas2557_cal.bin`。
- 新增 `scripts/setup-dipper-modem.sh`：从 `/vendor/firmware_mnt/image` 或指定目录校验并平铺安装 `mba.mbn`、`modem.mdt`/分段 `modem.b00..b28`（或 `--single-modem` 把 `modem.mbn` 安装为 `modem.mdt`）、`wlanmdsp.mbn`、`modemr.jsn`、`modemuw.jsn`，并提示还需启动的 `qrtr-ns`/`rmtfs`/`tqftpserv`；`scripts/collect-dipper-diag.sh` 增加 `ip rule`/`ip -6 rule`、`/sys/power/{autosleep,wakeup_count,wake_lock,wake_unlock}`、`hciconfig`/`btmgmt`/hci 信息与 TAS2557/BU63164/IMX363/S5K3T1 休眠日志采集。
- 本版不改 DTB，节点数仍 1060、compatible 仍 54；配置变化触发完整重编。

## 面板驱动接管显示 VCI 供电、Goodix 接入 vdd 稳压器（r36，2026-12-27）

- EA8074 面板驱动此前只请求 `vddio/vddpos/vddneg`，`disp_vci_vreg` 只能靠 `regulator-always-on` 常开；r36 把 `vci` 加入面板驱动 regulator 列表（第一个，`regulator_bulk_enable` 先开 VCI、`unprepare` 逆序关闭），DTS 面板节点补 `vci-supply = <&disp_vci_vreg>`，并移除 `disp_vci_vreg` 的 `regulator-always-on`（保留 `regulator-boot-on` 维持开机显示）。`check_dtb.py` 增加 `display panel vci-supply` 与 `disp-vci-regulator` 非 always-on 断言；不新增 DTB 节点（仍 1060）。
- Goodix 指纹节点已有 `vdd-supply = <&fp_vdd_vreg>`，但驱动 `gf_power_on/off` 只操作未启用的 `GF_PW_CTL` GPIO，不控制该稳压器。r36 在 `platform.c` 用 `devm_regulator_get_optional(dev, "vdd")` 获取电源，在 `GF_IOC_ENABLE_POWER`/`DISABLE_POWER` 对应路径 `regulator_enable`/`regulator_disable`，失败时打印错误并返回，补齐 Goodix 供电引用与状态跟踪；FPC1020 路径不受影响。
- 本版不新增内核配置，r35 完成后复用 ccache 增量构建；`check_image.py` 仍 307 configs / 54 compatible，DTB 节点数仍 1060。

## 补齐 Android 内存压缩、防火墙/VPN 与 OTG 外设内建配置（r35，2026-12-27）

- 继续审计 r34 内嵌 `.config` 发现：ZRAM/PSI、nftables/iptables、IPsec/XFRM 未启用；大量 USB OTG 外设和文件系统驱动仍是 `=m`，而 CI 只产出 `Image`，等价于缺失。r35 一次性改为内建并写成 `check_image.py` 强制断言（147→307 项）：
  - 内存/压力/加密：`ZRAM=y`（LZ4/LZO/ZSTD 后端、写回、多流）、`ZSMALLOC=y`、`PSI=y`、`CRYPTO_ZSTD/LZ4/LZO/DEFLATE=y`、`CRYPTO_AES_ARM64_NEON_BLK/BS=y`；`PM_WAKELOCKS=y`、`UCLAMP_TASK(_GROUP)=y`、`CPU_IDLE_GOV_TEO=y`。
  - Android 防火墙/NAT：`NETFILTER_XTABLES_LEGACY=y`、`NF_CONNTRACK/NF_NAT=y`、`NF_TABLES` 及 inet/ipv4/ipv6/arp/netdev/bridge 家族、`NFT_CT/NAT/MASQ/REDIR/REJECT/LOG/LIMIT/CONNLIMIT/COMPAT/HASH/FIB_*`；`IP_NF_IPTABLES(_LEGACY)`、filter/mangle/nat/raw/security、`IP6_NF_*`、arptables 与常用 xt 匹配/目标全部内建。
  - VPN/IPsec 与 QoS：`XFRM_USER/INTERFACE`、`NET_KEY`、`INET_ESP/AH/IPCOMP`、`INET6_ESP/AH/IPCOMP`；`BRIDGE/BRIDGE_NETFILTER/VETH`、HTB/FQ/FQ_CODEL/PRIO/SFQ/TBF/RED/INGRESS、U32/FW/BASIC/FLOWER、GACT/MIRRED。
  - OTG 主机/外设：USB ACM/串口（CP210x/FTDI/OPTION/WWAN）、USB USBNET + CDC ECM/NCM/RNDIS/AX8817x/AX88179/SMSC95xx/DM9601/RTL8152/RTL8153、UAS、g_mass_storage、USB 音频/UVC/多点触控；gadget 增补 HID/UAC2；外部存储增补 exFAT/NTFS3(ACL)/ISO9660/UDF/SquashFS-ZSTD。
- `drivers/iio/light/tmd2725.c` 增加系统休眠 suspend/resume（休眠关传感器使能、唤醒恢复 `PON|AEN|PEN`）并在 probe 绑定 `i2c_set_clientdata`，补齐 AP 直连光感/距离传感器的电源管理。
- `scripts/collect-dipper-diag.sh` 增加 zram/PSI/swaps、iptables/nftables/xfrm、USB 设备/UDC/gadget 枚举采集；`docs/android-userspace.md` 增补 r35 配置表与检查方法。本版不新增 DTB 节点（仍 1060）和 compatible 字符串（仍 54）。

## 补齐 Android 用户态内建配置：dm-verity/dm-crypt、F2FS、文件加密、overlayfs、SELinux、EROFS 压缩（r34，2026-12-27）

- 审计发现 CI 虽写了 `--enable DM_VERITY`，但 `CONFIG_BLK_DEV_DM=m` 会把 `DM_VERITY` 限制成 `=m`，而构建只产出 `Image`、不打包模块，实际 dm-verity 没有编入内核；同时 `DM_CRYPT`、`F2FS_FS`、`FS_ENCRYPTION`、`OVERLAY_FS`、`SECURITY_SELINUX` 均缺失或为模块。r34 全部改为内建：
  - `BLK_DEV_DM=y`、`DM_VERITY=y`、`DM_CRYPT=y`、`CRYPTO_XTS=y`；
  - `F2FS_FS=y` 及 xattr/POSIX ACL/security/compression/LZO/LZ4/ZSTD 子项；
  - `FS_ENCRYPTION=y`、`FS_ENCRYPTION_INLINE_CRYPT=y`（ext4/f2fs 文件级加密）；
  - `OVERLAY_FS=y`、`EROFS_FS_ZIP_ZSTD=y`、`EROFS_FS_ZIP_DEFLATE=y`；
  - `SECURITY_NETWORK=y`、`SECURITY_SELINUX=y`、`SECURITY_SELINUX_BOOTPARAM=y`、`SECURITY_SELINUX_DEVELOP=y`，并切换 `DEFAULT_SECURITY_SELINUX=y`、显式 `CONFIG_LSM` 含 `selinux`（避免默认 `DEFAULT_SECURITY_DAC` 导致 SELinux 不启用）。
- `scripts/check_image.py` 将上述 20 个配置加入 `REQUIRED_CONFIGS`（127→147），并新增 `CONFIG_LSM` 含 `selinux` 断言，防止以后再出现 `=m` 静默漏编。
- `scripts/collect-dipper-diag.sh` 增加 Android 用户态/存储诊断段：SELinux enforce、`/data`/`/system`/`/vendor` 等挂载类型、`/dev/block/mapper`、`dmesg` 中 dm-verity/dm-crypt/f2fs/overlay/SELinux/AVC 日志。
- 新增 `docs/android-userspace.md` 记录上述配置用途、`CONFIG_LSM` 坑点与实机检查方法。本版不新增 DTB 节点（仍 1060）、不新增 compatible 字符串（仍 54）。

## 接通 SMB1355/SMB1354 并联快充自动监控并补硬件恒压兜底（r33，2026-12-27）

- 为 SMB1355/SMB1354 驱动补上真正的并联充电协调：新增可选 `qcom,auto-parallel-charge`（两个节点均启用）和 2 秒周期监控工作，仅在主充电器 `pmi8998_charger` 状态为 `CHARGING`、电量计 `qcom-battery` 电压低于 `4.4V - 60mV` 且电池温度处于 `0~45°C` 时，按 `qcom,fcc-max-ua`（每颗 1A）写入 FCC 并使能；主充充满/拔出/过温/电压进入恒压区任一条件失效时立即关闭并联路径。
- 修复此前未写入 SMB1355 硬件过压寄存器的缺口：`smb1355_hw_init()` 现在把电池 `constant-charge-voltage-max-microvolt`（4.4V）换算后写入 `CHGR_BATTOV_CFG`（`0x1070`，2.45V 起、10mV/step），作为并联芯片硬件过压兜底；同时调整 probe 顺序，先读取 battery info 再做硬件初始化。
- `charge_behaviour` 语义保持可管：写 `inhibit_charge` 会关闭自动监控并强制关断并联路径，写 `auto` 重新交给安全窗口监控；`constant_charge_current=0` 同步停用自动监控，避免用户态手动关断后被 2 秒监控重新打开。关机/解绑动作会停掉 monitor/watchdog 并释放主充/电量计 power_supply 引用。
- `scripts/collect-dipper-diag.sh` 电源采集增加 `charge_behaviour`、恒流/恒压、输入限流、温度、`usb_type` 等字段；`scripts/check_dtb.py` 对两个 SMB1355 节点增加 `qcom,auto-parallel-charge` 断言。本版不新增内核配置或 compatible 清单项，DTB 节点数仍为 1060，`check_image.py` 仍为 127 configs / 54 compatible。

## 接上 OTG 外部 5V boost、修复指纹供电链路并增强实机诊断（r32，2026-12-27）

- 补回官方 `ext_5v_boost` 固定稳压器（PMI8998 GPIO10，`enable-active-high`，ramp 1600us）及 PMI8998 GPIO10 `output-low` pinctrl 状态 `usb2_ext_5v_boost_default`；默认不常开，避免接电脑时 VBUS 反灌。
- 新增 `patches/0013-regulator-qcom-usb-vbus-enable-external-vin-supply.patch`：给 `qcom-usb-vbus-regulator` 增加可选 `vin-supply`（`devm_regulator_get_optional(dev, "vin")`），在使能/关闭 `pmi8998_vbus` 时同步打开/关闭外部 boost；DTS 在 `&pmi8998_vbus` 写 `vin-supply = <&ext_5v_boost>`，只有 Type-C TCPM 切到 SRC 输出 VBUS 时才上电 5V。
- 修复指纹供电：`fp_vdd_vreg` 原来只有 `regulator-boot-on` 没有消费者，`use_count=0` 会被 regulator late cleanup 在开机后关闭；现加 `regulator-always-on` 保证 Goodix/FPC 两种 DTB 下 TLMM94 3.3V 常开。FPC1020 节点补 `vdd_ana-supply = <&vreg_l14a_1p88>` 与 `fp_vdd_vreg-supply = <&fp_vdd_vreg>`，避免驱动 `regulator_get("vdd_ana"/"fp_vdd_vreg")` 拿到 dummy regulator 后 enable/disable 不操作硬件。
- `scripts/collect-dipper-diag.sh` 增加 `/sys/fs/pstore` 日志尾部与 pstore/ramoops dmesg 采集，以及 `ext_5v_boost`/`usb_vbus`/`fp_vdd_vreg` 等稳压器状态和 `/sys/class/usb_role/*/role` 采集，方便实机验证 OTG host 与指纹供电。
- `check_dtb.py` 增加 `ext_5v_boost`（gpio10、ramp-delay、pinctrl、非 always-on）、`usb2-ext-5v-boost-default-state`（gpio10/output-low）、`pmi8998_vbus vin-supply`、FPC 两路 supply、`fp-vdd-regulator always-on` 断言。本版不新增内核配置或 compatible 清单项，仍为 127 configs / 54 compatible；新增 2 个 DTB 节点（ext regulator + pinctrl state），节点数 1058→1060。

## 恢复 ramoops、修正单色白色通知灯并禁用无引出的次级 USB（r31，2026-12-27）

- 恢复 `reserved-memory/ramoops@b0000000`（4MB，`record/console/ftrace` 各 256KB、`pmsg` 2MB、`ecc-size=0`），与官方 `sdm845-xiaomi-common.dtsi` 一致；CI 配置新增 `CONFIG_PSTORE_CONSOLE=y`、`CONFIG_PSTORE_PMSG=y`（配合已有 `PSTORE`/`PSTORE_RAM`），重启后可从 `/sys/fs/pstore/` 读取上次启动的 console 日志与用户态 pmsg。`check_image.py` required config 由 125 增至 127，`check_dtb.py` 新增 ramoops 地址/大小断言；新增 1 个 DTB 节点。
- 修正通知灯硬件描述：Mi 8 只有一颗白色通知灯，官方 `red_led` 通过 `pmi8998_pwm_5` 驱动（即 LPG 通道 5），并把 `linux,name` 改为 `white`，同时禁用 `green_led`/`blue_led`。删除误加的 LPG `led@3`（红）、`led@4`（绿）节点，只保留 `led@5`（`color=WHITE`、`function=STATUS`），不写 `label` 以自动生成 `/sys/class/leds/white:status`，避免与后摄闪光灯的 `label="white"` 冲突；`check_dtb.py` 增加“仅一个通道、通道 5、白色、无 label、无 led@3/4”断言，减少 2 个 DTB 节点。
- 按下游 `sdm845-xiaomi-common.dtsi` 明确禁用 secondary `usb_1` 的对应控制器：把 `&usb_2`、`&usb_2_dwc3`、`&usb_2_hsphy`、`&usb_2_qmpphy` 改为 `disabled`，去掉 mainline MTP 模板遗留的 peripheral 配置（Mi 8 只有一个接在 primary USB_1 的 Type-C 口）；`check_dtb.py` 增加 `usb@a800000 status=disabled` 断言。
- 本版 `check_image.py` 校验 127 configs / 54 compatible，DTB 节点数由 1059 变为 1058（ramoops +1，误加 LED -2）；Goodix/FPC 两套 DTB 均执行同一组断言。仍未接入的 `ext_5v_boost`（缺少主线 VBUS 消费者链路，贸然常开会反灌 5V）、`pmi8998_pwm_1`（当前 LM3644 走 I2C 直接控制，不需要 simulative PWM）保留为已知非必需项。

## 为开机即上电的主摄 1.8V 稳压器补自身 pinctrl，并审计启动即上电稳压器（r30，2026-12-27）

- 审计全部 `regulator-fixed` 发现：4 个带 GPIO 且 `regulator-boot-on`/`regulator-always-on` 的固定稳压器中，只有 `cam0_vana_1p8`（TLMM12，主摄 VANA 1.8V，常开）没有在自身节点绑定 `pinctrl-0`，依赖 IMX363 节点的 `cam_pwr_default`；但该稳压器在 regulator 框架 probe 时就会拉高 GPIO12，早于 IMX363 绑定，存在 GPIO 尚未复用为 GPIO 就使能的风险。
- 新增 `cam0_vana_default`（`gpio12`，function=gpio，drive-strength=2，bias-disable）并绑定到 `cam0_vana_1p8` 的 `pinctrl-names="default"` / `pinctrl-0`，保证常开 1.8V 供电引脚在 regulator 上电前已完成复用。
- `check_dtb.py` 增加 `cam0-vana-1p8-regulator` 与 `cam0-vana-default-state` 断言，并新增启动即上电稳压器审计：扫描所有 `regulator-fixed` 中带 `regulator-boot-on` 或 `regulator-always-on` 且 `gpio` 指向 TLMM/PM8998 控制器的节点，要求其自身 `pinctrl-names=["default"]` 且 `pinctrl-0` 引用的状态节点覆盖该使能引脚（当前 4 个：disp-vci、disp-vddio、cam0-vana-1p8、fp-vdd）。
- 本版不新增内核配置符号或 compatible 字符串；新增 1 个 pinctrl 状态节点，DTB 节点数由 1058 增至 1059。

## 补回显示 VCI 固定稳压器并加入全局 GPIO/pinctrl 覆盖审计（r29，2026-12-27）

- 对比官方 `dipper-p0.dtsi` 的全部 `regulator-fixed` 节点，发现此前只接了 `disp_vddio_vreg`（TLMM23），漏掉了官方的 `disp_vci_vreg`（TLMM35，`enable-active-high`，`regulator-boot-on`）。新增 `disp_vci_vreg` 固定稳压器（`regulator-always-on`，输入 `vph_pwr`）和 `disp_vci_default` pinctrl 状态，确保面板 VCI 供电在 regulator 框架启动和 late cleanup 后也保持开启；面板驱动没有 `vci` 消费者，因此用 always-on 而不是新增无驱动消费者的 supply。
- `check_dtb.py` 增加 `disp-vci-regulator`（gpio=35、pinctrl-names/default、pinctrl-0）与 `disp-vci-default-state`（pins=gpio35）断言；同时加入全局 GPIO/pinctrl 覆盖审计：收集所有 `pinctrl-N` 引用状态节点（含子节点）声明的 `pins`，再扫描所有节点的 `gpio`/`*-gpio`/`*-gpios`/`interrupts-extended` 属性中对 `qcom,sdm845-pinctrl`（TLMM）和 PM8998 GPIO 控制器的引用，要求每个被引用引脚都有 pinctrl 状态覆盖（SDM845 `UFS_RESET` 专用 GPIO150 除外）。这样以后再漏挂 pinctrl 会在 CI 的 `check_dtb.py` 直接失败。
- 本版不新增内核配置符号或 compatible 字符串；DTB 节点数由 1056 增至 1058。`check_image.py` 的 125 config / 54 compatible 清单保持不变。

## 补齐音频/显示/传感器复位与中断 pinctrl，并修正 IMX363 复位脉冲（r28，2026-12-27）

- 按控制器区分（TLMM 与 PM8998 GPIO）审计全部 GPIO 引用，发现 4 个 TLMM 引脚只被使用却没有任何 pinctrl 状态覆盖：面板复位 GPIO6、WCD9340 复位 GPIO64、TAS2557 外放复位 GPIO76、ICM20690 中断 GPIO118（GPIO150 是 SDM845 专用 `UFS_RESET` 引脚，本身无 mux，不需要 pinctrl）。
- 新增 4 个 pinctrl 状态：`panel_reset_default`（gpio6）、`wcd9340_reset_default`（gpio64）、`tas2557_default`（gpio76）、`icm20690_default`（gpio118，输入使能），分别绑定到 `display_panel`、`&wcd9340`、`tas2557`、`icm20690@0` 节点；`&wcd9340` 的 `pinctrl-0` 同时保留原有 `wcd_intr_default`（gpio54）并追加复位状态，避免覆盖中断引脚复用。
- `imx363_power_on()` 增加完整复位脉冲：上电前先把 reset 拉高 1ms，再开 MCLK/供电，最后释放 reset；runtime resume 也会重新走完整复位时序，与 S5K3M3/S5K3T1 对齐。
- 另发现 FPC DTB 中 Goodix 节点 disabled 时 `fp_default` 不会应用，`fingerprint_fpc` 的共享 IRQ GPIO79 没有任何 pinctrl 状态；新增 `fpc_irq_default`（gpio79、bias-pull-down）作为 `fingerprint_fpc` 的 `default` 状态，同时保留驱动必需的 `fpc1020_reset_reset`/`fpc1020_reset_active` 两个复位状态（pinctrl-0/1/2）。
- `check_dtb.py` 增加 display panel 节点（`samsung,ea8074`、status、reset GPIO6、pinctrl）、WCD9340 双 phandle pinctrl-0、TAS2557/ICM20690 pinctrl 属性、FPC IRQ 默认状态及 5 个新状态节点断言。DTB 节点数由 1051 增至 1056；不新增内核配置符号或 compatible 字符串。

## 为执行器/OIS/显示/指纹稳压器自身绑定 pinctrl（r27，2026-12-27）

- 延续 r26 的“稳压器自身先设 GPIO 复用”修复，排查全部 TLMM GPIO 固定稳压器后补齐仍依赖消费者节点 pinctrl 的 5 路：主摄/副摄 VCM 供电 `actuator_rear_reg`（TLMM26）、`actuator_rear_aux_reg`（TLMM21）、主摄 OIS 供电 `camera_ois_reg`（TLMM50）、显示/触摸 VDDIO `disp_vddio_vreg`（TLMM23）、指纹供电 `fp_vdd_vreg`（TLMM94）。这些稳压器可能在对应 sensor 绑定前（BU64753/AK7372/BU63164 探测、`regulator-boot-on` 上电）被使能，若 GPIO 复用尚未设成 GPIO，固定稳压器的 `regulator_enable()` 无法真正拉高使能脚；FPC 指纹 DTB 关闭 Goodix 节点时 `fp_default` 也不会被应用。
- 新增 3 个 pinctrl 状态：`cam_act_default`（`gpio26`、`gpio21`、`gpio50`）、`disp_vddio_default`（`gpio23`）、`fp_vdd_default`（`gpio94`），分别挂到上述 5 个固定稳压器节点自身；同时把 `fp_default` 收窄为 `gpio37`、`gpio79`（复位/中断），避免同一 GPIO94 被两个设备重复申请。
- `check_dtb.py` 扩展稳压器断言：`camera-ois-regulator`、`actuator-rear-regulator`、`actuator-rear-aux-regulator`、`disp-vddio-regulator`、`fp-vdd-regulator` 均要求 `pinctrl-names=default` 与 `pinctrl-0`，并校验 4 个 pinctrl 状态节点及引脚集合。DTB 节点数相应由 1048 增至 1051；不新增内核配置符号或 compatible 字符串。

## 收尾 EEPROM 供电引脚复用、补充 modem/SLPI/speaker-id 文档与实机诊断脚本（r26，2026-12-27）

- 修正 r25 共享 EEPROM 的潜在上电隐患：`cam_iovdd` 的 GPIO75 之前只由 camera sensor 节点的 `cam_pwr_default` 配置为 GPIO；如果 EEPROM 在 sensor 绑定前被读取，GPIO 功能未选中，固定稳压器的 `regulator_enable()` 无法拉高 TLMM75。r26 新增专用 `cam_iovdd_default` pinctrl 状态并挂到 `cam_iovdd` 固定稳压器节点自身，保证 GPIO75 在 EEPROM/sensor 绑定前已处于 GPIO 功能；`check_dtb.py` 同步断言 `cam-iovdd-regulator` 的 `pinctrl-names=default` 与 `pinctrl-0`。
- 复核原厂 `dipper-p0-camera-sensor-mtp.dtsi` 后确认：后摄主 EEPROM（`eeprom_rear`）与后摄辅助 EEPROM（`eeprom_rear_aux`）在 board 55 上都写 CCI0 7-bit `0x50`（slave-addr `0xa0`），且供电都只有共享的 `camera_viodd_ldo`、都挂 MCLK0、GPIO13，没有任何独立复位/使能脚可区分；因此不能通过增加第二 I2C 客户端访问辅助 EEPROM，保持“只注册一个 0x50 主摄 EEPROM”，并在 DTS 注释和文档中记录该硬件限制。
- 新增 `docs/modem-userspace.md`：说明 MSS remoteproc 需要的 `mba.mbn`、`modem.mdt`（或单文件 `modem.mbn` 重命名为 `modem.mdt`）、`wlanmdsp.mbn`、`modemr.jsn`/`modemuw.jsn`，以及 `rmtfs`、`tqftpserv`、`qrtr-ns` 用户态服务和 Android/非 Android 部署与检查命令；同时记录 `firmware_class.path=/vendor/firmware_mnt/image` 的方式。
- 新增 `docs/audio-speaker-id.md`：明确原厂 `audio,speaker-id` 的 GPIO27 与 SPI2（ICM20690）的 QUP2 GPIO27-30 硬件冲突；当前保留 SPI2，TAS2557 主线驱动不依赖 speaker-id/IRQ 即可播放，缺少的 `ti/tas2557/tas2557_cal.bin` 只是可选校准（缺失只打印 warning），未来可通过校准文件代替 GPIO27 检测。
- 新增 `docs/slpi-evaluation.md`：评估 SLPI 启用条件，结论为保持 `&slpi_pas` disabled，避免 SLPI 复位/占用 AP 直连的 i2c1（TMD2725/AK09918/BMP285）与 spi2（ICM20690）传感器总线；同时修正 DTS 中 “传感器走 i2c6” 的过时注释。
- 新增只读实机诊断脚本 `scripts/collect-dipper-diag.sh`：刷机后采集内核版本/cmdline、dmesg 关键驱动日志、remoteproc 状态、nvmem EEPROM 名称/容量与首 16 字节、media/video 节点、i2c/spi 设备、IIO 传感器、thermal/cooling、power_supply、背光/LED、声卡、input/指纹、网络/蓝牙与相关中断，输出单个文本便于回传定位实机问题。
- 本版不新增内核配置符号或 compatible 字符串，CI 的 `check_image.py` 仍校验 125 个 config、54 个 compatible、1048 个 DTB 节点；`check_dtb.py` 增加 cam_iovdd pinctrl 断言（Goodix/FPC DTB 检查项各 +2）。

## 以共享地址方式接回前摄/IR 相机 EEPROM（r25，2026-12-27）

- 保留原有 `xiaomi,dipper-rear-eeprom` i2c 驱动用于 CCI0 0x50 的主摄 EEPROM；`dipper-eeprom.c` 新增 `xiaomi,dipper-shared-eeprom` 平台驱动，专门处理与 sensor 同 7-bit 地址的前摄（CCI0 0x2d / S5K3T1）和 IR（CCI1 0x60 / OV7251）EEPROM。
- 平台节点通过 `i2c-parent` 引用 `&cci_i2c0`/`&cci_i2c1`，`sensor` 引用对应 sensor，`i2c-address` 指定 7-bit 地址，不创建第二个同地址 `i2c_client`，改用 `of_get_i2c_adapter_by_node()` + 直连 `i2c_transfer()`（12 字节分块、16 位字地址）访问。
- 读取前检查 `sensor` 的 runtime PM：sensor 处于 runtime active（可能正在出图/识别）时返回 `-EBUSY`；sensor 处于 suspend 时其 reset/XSHUTDOWN 已拉低/关断，EEPROM 独占共享地址。读取期间启用共享 `cam_iovdd`（TLMM75 2.8V）供 EEPROM 使用。
- DTS 给 S5K3T1/OV7251 节点加 label，并在根节点下新增两个 `xiaomi,dipper-shared-eeprom` 节点（`dipper_front_eeprom`、`dipper_ir_eeprom`，各 8192 字节 raw nvmem，`/sys/bus/nvmem/devices/dipper-camera-eepromN/nvmem` 可读）。
- 后摄辅助 EEPROM 仍未注册：官方 DTS 中它与主摄 EEPROM 同在 CCI0 0x50，且共享 `cam_iovdd`，无法仅靠现有 GPIO/电源时序区分两颗芯片，属已知硬件/时序限制。
- `check_dtb.py` 第 15 节增加两个 shared EEPROM 节点的 `i2c-parent`/`sensor`/`i2c-address`/`size`/`vcc-supply` 及“不在 i2c-bus 下、无冲突 eeprom@2d/eeprom@60”断言；`check_image.py` 与工作流同步要求 Image 含 `xiaomi,dipper-shared-eeprom`。

## 修正 AK7372 VCM 协议、补热区限频并清理冲突 EEPROM（r24，2026-12-27）

- 纠正 `scripts/patch-ak7372.py` 的 AK7372 定义：AK7372 实际是 **9 位位置值**（0..511），通过 `0x00/0x01` 两个 8 位寄存器发送（最低位在 `0x01` bit7），`0x02` 写 0 进入工作模式，没有 standby 寄存器位。r23 的补丁误写成 10 位位置值、`0x02=0x40` standby、`focus_pos_max=1023`，只改对焦范围且会写入错误模式值；现改为与主线 `ak7345_cdef` 相同的 9 位/no-standby 参数，并在补丁脚本里做硬失败校验，避免构建期静默跳过。
- 给 r23 的 6 个 PM8998 热区补上 `polling-delay-passive = <250>` 与 `cooling-maps`，每个被动 trip 绑定 `&cpu0`、`&cpu4`、`&gpu` 的 `THERMAL_NO_LIMIT` 冷却设备；此前只有 trip 没有 cooling-maps，65°C 被动温控实际不会触发 CPU/GPU 限频。
- 纠正 r23 的前摄/IR EEPROM 接法：board 55 上前摄 EEPROM 与 S5K3T1 同在 CCI0 7-bit `0x2d`，IR EEPROM 与 OV7251 同在 CCI1 7-bit `0x60`，后摄辅助 EEPROM 与主摄 EEPROM 同为 CCI0 `0x50`。主线静态 I2C 客户端无法同适配器同地址注册，r23 把它们挪到对侧 CCI 总线并不能访问真实硬件；现移除这 3 个冲突节点，只保留可工作的后摄主 EEPROM（`dipper_rear_eeprom`），并在 DTS 注释/文档说明后续需在 sensor 驱动内做共享地址访问。
- `check_dtb.py` 第 15 节增加热区 `polling-delay-passive`/`cooling-maps` 冷却设备断言，并把 EEPROM 断言收紧为只允许后摄主 EEPROM，防止同类假节点再次混入。

## 补齐 PM8998 热敏通道/热区并接上前摄与 IR 相机 EEPROM（r23，2026-12-26）

- 此前 DTS 没有配置 `&pm8998_adc` / `&pm8998_adc_tm`，也没有板级 `xo/cam/pa/quiet` 热区，只有 SDM845 的 TSENS CPU/GPU 热区；`CONFIG_QCOM_SPMI_ADC_TM5=y` 虽然编进内核，但这些 PM8998 外部热敏电阻通道在 sysfs/thermal 中不存在。r23 按官方 `dipper-p0.dtsi` 的通道映射补全：`0x4c xo_therm`、`0x4d cam_therm0`、`0x4e cam_therm1`、`0x4f pa_therm0`、`0x50 pa_therm1`、`0x51 quiet_therm`，并增加 `0x83 vph_pwr` 电压通道和对应 6 个 `thermal-zones` 节点（65°C passive trip）。
- 主线 `qcom-spmi-adc-tm5` 使用 `io-channels` 引用 ADC 通道，不沿用 downstream 的 `chan@xx/qcom,btm-channel-number`；DTS 已按主线 `qcom,spmi-adc-tm-hc` 写法连接 `&pm8998_adc` 与 `&pm8998_adc_tm`。
- 相机 EEPROM 驱动泛化为 `xiaomi,dipper-camera-eeprom`（保留 `xiaomi,dipper-rear-eeprom` 兼容），新增：
  - 前摄 EEPROM：CCI1 7-bit `0x2d`（当时按 MP v2.1 布局放在对侧总线；r24 已核对 board 55 p0 实际为 CCI0 `0x2d`，与 S5K3T1 同地址冲突，已移除该假节点）；
  - IR 摄像头 EEPROM：CCI0 7-bit `0x60`（当时为避开 CCI1 上的 OV7251 `0x60`；r24 已核对 p0 实际为 CCI1 `0x60`，同地址冲突，已移除该假节点）；
  - 后摄主 EEPROM 保持 CCI0 `0x50`。辅助长焦 EEPROM 官方 DTS 同样写 CCI0 `0x50`，与主摄地址冲突，暂不接。
- `check_dtb.py` 增加 7 个 ADC 通道、6 个 ADC_TM 通道、6 个热区及 3 个相机 EEPROM 节点断言（r24 已收紧为只允许后摄主 EEPROM）；`check_image.py` 增加 `xiaomi,dipper-camera-eeprom`、`qcom,spmi-adc-tm-hc` 兼容串断言。同步修正 DTS 中已过时的“TAS2559 没驱动、先不接”的注释（实际外放为 TAS2557 且已接入）。

## 内嵌 GPU/ADSP/CDSP/IPA/Venus 固件并统一平铺固件名（r22，2026-12-26）

- 此前 `&gpu` 的 `zap-shader`、`&adsp_pas`、`&cdsp_pas`、`&ipa`、`&venus` 在 DTS 里写的是 `qcom/sdm845/mi8/*.mbn`，但 CI 没有下载/内嵌这些文件，AnyKernel3 也不带根文件系统，Android 上 `/lib/firmware` 下没有这个目录，导致 GPU（zap/SQE/GMU）、ADSP 音频 DSP、CDSP、IPA、Venus 视频编解码在启动时都会因 `request_firmware` 失败而停在 probe/probe defer，相关硬件不可用。
- r22 把 DTS 的设备固件统一改为平铺文件名（`a630_zap.mbn`、`adsp.mbn`、`cdsp.mbn`、`ipa_fws.mbn`、`venus.mbn`；`slpi.mbn` 保持 disabled），并在 CI 中按固定提交 `Akitlove/firmware-xiaomi-dipper@62bc4c28` 下载校验后内嵌到 Image：`a630_zap.mbn`（14,256B，SHA-256 `cbbe82c1...`）、`adsp.mbn`（13,533,276B，`384a0448...`）、`cdsp.mbn`（2,835,988B，`3e8dffcb...`）、`ipa_fws.mbn`（33,088B，`183d47a1...`）、`venus.mbn`（898,156B，`22ac7aad...`）。
- Adreno a630 另外需要 `a630_sqe.fw`（34,188B，`1c21b527...`）和 `a630_gmu.bin`（32,768B，`da8d9b1b...`），从 kernel.org linux-firmware 的 `qcom/` 目录获取并内嵌；`adreno_request_fw()` 本身会先试 `qcom/<name>` 再试平铺 `<name>`，所以内嵌平铺文件名即可命中。
- `CONFIG_EXTRA_FIRMWARE` 现有 16 个固件（9 个 r21 已有 + 7 个 r22 新增）；`check_image.py` 增加 `QCOM_IPA`、`QCOM_MDT_LOADER`、`QCOM_SCM`、`QCOM_SMEM` 的 `=y` 断言及全部新增固件名存在性校验，`check_dtb.py` 增加 GPU zap、ADSP、CDSP、IPA、Venus 的 `firmware-name`/status 断言。
- 仍需外部提供的固件保持不变：`modem.mbn`/`mba.mbn`/`modem.mdt` 由 stock modem 分区（`/vendor/firmware_mnt/image`）提供，`wlanmdsp.mbn` 由用户态 `tftpserver` 从同一分区读取；它们不放进 Image（modem 60MB 过大且由 MSS 固件加载链按分区文件读取）。

## 补全 TAS2557 外放固件与 WCN3990 蓝牙固件内嵌（r21，2026-12-26）

- 发现此前 r18~r20 虽然编入了 TAS2557 驱动，但没有内嵌它启动时必须的 `tas2557_uCDSP.bin`，`tas2557_load_firmware()` 会返回 `-ENOENT`，驱动保持 `fw_loaded=false`，播放时直接静音（dmesg 会看到 `firmware unavailable; amplifier will stay muted`）。r21 从固定提交 `Akitlove/firmware-xiaomi-dipper@62bc4c28` 下载并校验该固件（85,460 字节，SHA-256 `fe222ad4af85c30e36264288e5136db93981b432049e669068b0db41f1cd73fe`），通过 `CONFIG_EXTRA_FIRMWARE` 内嵌进 Image，`/sys/bus/i2c/devices/5-004c` 不再需要手动放固件即可解析程序/配置并播放；缺失的可选校准 `ti/tas2557/tas2557_cal.bin` 不影响启动。
- 同样补齐 WCN3990 蓝牙运行时缺少的两个固件：`qca/crbtfw21.tlv`（216,380 字节，SHA-256 `2410840a5d3e8f29b5d0b36e53da6f7cc3e1e4e5e7bfabe7e7cea908d55eb824`）与 dipper 专用 NVM `qca/crnv21.bin`（4,619 字节，SHA-256 `12b6244bc3819272c94db4d14beb39edd00b4221638389b9f7da5d902dcb0d1b`）。此前只有 `CONFIG_BT_QCA=y`，但 Android `/lib/firmware/qca/` 不存在，蓝牙会在 `QCA Failed to request file` 处失败。
- 新增 `patches/0012-bluetooth-btqca-flat-firmware-fallback.patch`：`btqca.c:qca_download_firmware()` 增加平铺文件名回退（请求 `qca/crbtfw21.tlv` 失败后改请求 `crbtfw21.tlv`，`qca/crnv21.bin` 同理），配合 `CONFIG_EXTRA_FIRMWARE` 把蓝牙/TAS2557 固件作为 built-in firmware 使用，不依赖目标系统 `/lib/firmware` 目录。
- `CONFIG_EXTRA_FIRMWARE` 现包含 9 个固件：4 个 BU63164 OIS、`board-2.bin`、`firmware-5.bin`、`crbtfw21.tlv`、`crnv21.bin`、`tas2557_uCDSP.bin`；`check_image.py` 同步断言这些名字和 Image 内嵌固件存在。

## 纠正 WiFi 为 WCN3990 并补全 WiFi/蓝牙固件链路（r20，2026-12-26）

- 纠正 r19 及更早的错误判断：小米 8 的无线芯片是 **Qualcomm WCN3990（SNOC，ath10k_snoc）**，不是 QCA6174（PCIe）。依据：官方 `dipper-p0.dtsi` 的 `bt_wcn3990` 节点、LineageOS `mi845_defconfig` 只启用 `CONFIG_ICNSS`（WCN3990 路径，无 `CONFIG_CNSS2`）且 `pcie0/pcie1` 都是 disabled、集微拆解 BOM 明确标注 WCN3990。
- `dts/sdm845-xiaomi-mi8-common.dtsi`：`&wifi` 由 disabled 改为 `okay`，保留 vdd-0.8-cx-mx / vdd-1.8-xo / vdd-1.3-rfa / vdd-3.3-ch0 四路供电，并加上 Mechres 真机验证用的 `qcom,snoc-host-cap-skip-quirk`；`&pcie0` 与 `&pcie0_phy` 改回 disabled（Mi 8 没有 QCA6174，不再误占 PCIe0）。
- 新增 `patches/0011-ath10k-fetch-fw-flat-fallback.patch`：`ath10k_fetch_fw_file()` 在 `<dir>/<board_name>/<file>` 与 `<dir>/<file>` 都找不到时，再尝试直接请求 `<file>`。这样 `board-2.bin` 与 `firmware-5.bin` 可以作为平铺 built-in firmware 编进 Image，不需要目标系统存在 `/lib/firmware/ath10k/WCN3990/hw1.0/` 目录。
- CI 按固定提交从 `Akitlove/firmware-xiaomi-dipper` 下载 Mi 8 的 `board-2.bin`（564,024 字节，SHA-256 `974aa16fd0fb9c8b1f395753ded4726f997f81a29da17e36783e819b6eacb404`，内含 `bus=snoc,qmi-board-id=ff` 默认校准项），并从 kernel.org linux-firmware 下载 `firmware-5.bin`（60 字节，SHA-256 `fef6539e0127579536bc977be57a90d018b83f2931fedc3a8870fbe38d6c4127`），与四个 OIS 固件一起通过 `CONFIG_EXTRA_FIRMWARE` 内嵌进 Image。
- `check_image.py` 新增断言：`CONFIG_ATH10K_SNOC=y`、`CONFIG_BT_QCA=y`、`CONFIG_BT_HCIUART_QCA=y`、Image 含 `qcom,wcn3990-wifi` / `qcom,wcn3990-bt`、`EXTRA_FIRMWARE` 含 `board-2.bin` / `firmware-5.bin`；`check_dtb.py` 新增 wifi/蓝牙节点供电与状态、所有 PCIe 控制器/PHY disabled 断言。
- 运行时依赖：WiFi 走 MSS 远端处理器 + QMI WLFW，需要 `&mss_pil` 的 `mba.mbn`/`modem.mdt` 加载成功，并且用户态向 modem 提供 `wlanmdsp.mbn`。Android 原厂 `/vendor/firmware_mnt/image/wlanmdsp.mbn` 与 `qcom`/`rmtfs`/`tftp_server` 服务如正常启动即可；非 Android 系统需把 `modem.mbn`、`mba.mbn`、`wlanmdsp.mbn`、`modemr.jsn`、`modemuw.jsn` 放到 `/lib/firmware/qcom/sdm845/Xiaomi/dipper/` 并运行 `rmtfs`/`tqftpserv`/`qrtr-ns`。

## 补全主摄 EEPROM 与 LITEON 模组支持（r19，2026-12-26）

- 新增 `drivers/nvmem/dipper-eeprom.c` 主摄 EEPROM nvmem 驱动（`CONFIG_DIPPER_CAMERA_EEPROM=y`）：主摄 EEPROM 挂在 CCI0 7-bit 地址 `0x50`，容量 8KB、16 位字地址。由于 `i2c-qcom-cci` 适配器限制单次读最多 12 字节，通用 `at24` 一次读取 60 字节校准数据会被 `-EOPNOTSUPP` 拒绝；本驱动按 12 字节分块读取，并通过 DTS `nvmem-layout`（`fixed-layout`）导出 `calibration@1eb0`（60 字节）与 `vendor-id@1`（1 字节）两个 nvmem cell。
- 新增 `drivers/media/i2c/bu64753.c` 驱动（`CONFIG_VIDEO_BU64753=y`）：LITEON 主摄模组使用 ROHM BU64753 闭环 VCM（CCI0 7-bit `0x76`；SEMCO 模组仍是 `lens@c` AK7372）。驱动按官方 `cam_actuator` 时序执行 0x07 复位、0xF7 状态检查、按需从 EEPROM 写入 30 个字校准数据（0x50/0x51/0x52）、19 条 init 表，并通过 `V4L2_CID_FOCUS_ABSOLUTE`（0..1023）经寄存器 0x45 控制对焦；probe 时不上电验证芯片存在，SEMCO 模组上因 0x76 无应答而不会绑定。
- `drivers/media/i2c/bu63164.c` 增加模组自动识别：DT 未显式指定 `firmware-name` 时，`enable=1` 过程中读取 EEPROM 的 `vendor-id` cell；读到 LITEON `0x15` 自动切换 `dipper_ois_liteon`，否则使用默认 `dipper_ois`。`nvmem` provider 尚未就绪时返回 `-EPROBE_DEFER` 供下次 enable 重试；DT 显式 `firmware-name` 仍优先。
- `dts/sdm845-xiaomi-mi8-common.dtsi` 在 `&cci_i2c0` 下新增 `eeprom@50`、`lens@76`，并把 `ois@e` 改为引用 `module-vendor` nvmem cell，不再写死 `firmware-name`。
- `check_dtb.py`、`check_image.py` 与工作流同步断言 `DIPPER_CAMERA_EEPROM`、`NVMEM_LAYOUTS`、`VIDEO_BU64753`、`xiaomi,dipper-rear-eeprom`、`rohm,bu64753`、`fixed-layout`、EEPROM 地址/容量及两个 nvmem cell。

## 合入为一体：内嵌 OIS 固件 + 单包 AnyKernel3（r18，2026-12-26）

- 通过 `CONFIG_EXTRA_FIRMWARE` 将 BU63164 OIS 固件内嵌进内核 Image：`dipper_ois.prog`、`dipper_ois.coeff`、`dipper_ois_liteon.prog`、`dipper_ois_liteon.coeff` 四个文件作为 built-in firmware 编入 Image。目标系统不再需要手动复制到 `/lib/firmware/`，驱动 `request_firmware()` 会优先命中内核内嵌固件，`enable=1` 即可完成上电/下载/开启。
- 固件二进制不提交到仓库；CI 按固定提交 `TheMuppets/proprietary_vendor_xiaomi_dipper@4dcf7f2b` 下载并校验 SHA-256 后再编译，仓库保持仅代码与补丁。
- `check_image.py` 增加断言：`CONFIG_FW_LOADER=y`、`CONFIG_EXTRA_FIRMWARE` 包含四个固件名、Image 二进制内存在四个固件名。
- 发布侧再生成单包 AnyKernel3：`Mi8-7.4.0-MI8-7400-r18-AnyKernel3.zip`，内含 `Image.gz-dtb`（默认 Goodix DTB）与 `Image.gz-dtb-fpc`（FPC1020 DTB）。安装脚本在 recovery 中先看 `/sdcard/fpc_dtb` 或 `/sdcard/goodix_dtb` 强制指定，再看 `/proc/cmdline` 的 `androidboot.fpsensor=`、property `ro.boot.fpsensor`/`persist.sys.fb.goodix`（MIUI 旧机会带），最后才在 vendor 只存在单一方 HAL 库时据此判断；由于小米8 vendor 通常同时带 `fingerprint.fpc.sdm845.so` 与 `fingerprint.goodix.sdm845.so` 两个库，无法仅按库存在判断，识别不到时默认 Goodix。FPC 机型可在 `/sdcard/fpc_dtb` 放一个空文件强制使用 FPC DTB，Goodix 机型可用 `/sdcard/goodix_dtb` 强制默认 DTB。
- 至此 `Image` 已含 r17 的 BU63164 驱动 + OIS 固件，单包 AnyKernel3 再合入两套 DTB，一次刷入即可全部到位。

## 补全主摄 OIS：ROHM BU63164（r17，2026-12-26）

- 主摄 OIS 控制器确认为 ROHM **BU63164**（CCI master0，7-bit 地址 `0x0e`；不是自动对焦 VCM，VCM 仍是 AK7372）。新增主线 I2C 驱动 `drivers/media/i2c/bu63164.c`（`CONFIG_VIDEO_BU63164=y`，`select V4L2_CCI_I2C`），通过 `devm_cci_regmap_init_i2c()` 走 CCI 总线。
- 上电/下载时序按小米8 官方 `msm_ois.c` 与 `com.qti.sensormodule.imx363.bin` 实现：VCOSET0（24MHz 输入、36MHz FVCO）→ 0x80 下载 `dipper_ois.prog`（每块 10 字节）→ 轮询 `OIS_STS` bit2 → 0x88 下载 `dipper_ois.coeff` → VCOSET1 → 官方 0x84b/0x855 调参序列（0x847f 最终 0x0d0d）。驱动加载完成后先写 `0x847f=0x0c0c` 保持位置伺服开、OIS 关。
- 新增 DTS 节点：`camera_ois_reg`（TLMM50，2.8V，`vin-supply=<&vreg_bob>`，对应官方 `camera_ois_regulator`）和 `&cci_i2c0` 下的 `ois@e`（`compatible="rohm,bu63164"`，`vdd-supply`、`CAM_CC_MCLK0_CLK` 24MHz、`firmware-name="dipper_ois"`）。
- 固件文件 `dipper_ois.prog`（4615 字节）和 `dipper_ois.coeff`（481 字节）来自 vendor 分区，不在本仓库提交；目标系统需把它们放到 `/lib/firmware/`（或 `/lib/firmware/updates/`）。LITEON 主摄模组可把节点 `firmware-name` 改为 `"dipper_ois_liteon"` 并使用 `dipper_ois_liteon.prog/.coeff`。
- 用户态接口（`/sys/bus/i2c/devices/0-000e/`）：`enable`（写 1 上电、下载固件并写 `EQCTL=0x0d0d` 开启 OIS；写 0 写回 `0x0c0c` 并断电）、`status`（`OIS_STS` 十六进制值或 `powered-off`）、`firmware_version`、`coeff_version`。由于主线暂无相机 OIS 管线消费者，默认 probe 不上电，由用户态在相机启用时写 `enable=1`。
- `check_dtb.py`、`check_image.py` 与工作流同步校验 `VIDEO_BU63164`、`rohm,bu63164`、CCI0 0x0e、24MHz 时钟、`dipper_ois` 固件名及 TLMM50 OIS 供电。

## 补全 TMD2725 光感/距离并纠正传感器总线（r16，2026-12-26）

- 新增 `drivers/iio/light/tmd2725.c`（自写主线 IIO 驱动）：支持 TMD2725（I2C 0x39）ALS 照度与接近感应，暴露 `in_illuminance_input`、`in_intensity0_raw`（photopic）、`in_intensity1_raw`（IR）、`in_proximity_raw` 与 `in_proximity_nearlevel`；默认 `proximity-near-level = <80>`。
- 按小米8 官方 vendor sensor 配置纠正传感器总线：TMD2725 / AK09918 / BMP285 均走 `i2c1`（QUP1，GPIO17/18）；ICM20690 走 `spi2`（QUP2，CS0，中断 GPIO118）。旧 r15 把三颗 I2C 传感器挂在 `i2c6`，而 `i2c6` 的 GPIO45/46 实际是蓝牙 UART6，属于引脚冲突/总线错误。
- 新增 `CONFIG_TMD2725=y` 与 `CONFIG_INV_MPU6050_SPI=y`（ICM20690 从 I2C 改为 SPI）；`check_dtb.py`/`check_image.py` 与构建产物校验同步断言 i2c1、spi2、TMD2725 及四颗传感器 compatible。
- TAS2557 不再声明 `ti,irq-gpios = <&tlmm 30>`/`interrupts-extended`：TAS2557 驱动本身不使用 IRQ，而 GPIO30 是 SPI2 的 QUP2 引脚之一，释放后给 ICM20690 使用。
- 说明：TMD2725 的 lux 换算使用官方 EVM 露天默认系数（DGF=41、CoefB=0.26、CoefC=0.8、CoefD=0.27）；如与实机玻璃衰减有偏差可在用户态按需校准。主摄 OIS 已在 r17 补为 ROHM BU63164 驱动（见上）。

## 补全 FPC1020 指纹与 FTS5 FIFO 修复（r15，2026-12-26）

- `drivers/input/fingerprint/fpc1020_tee.c`：从 LineageOS `android_kernel_xiaomi_sdm845` 移植 FPC1020 TEE 平台驱动，适配 7.4 的 `gpio_desc`、`wakeup_source_register` 和 `fb_register_client` API；保留官方 HAL 使用的 sysfs 节点（`device_prepare`、`hw_reset`、`irq_enable`、`screen_status` 等）。
- 官方 dipper-p0 同时声明 Goodix 与 FPC1020，两者共用 IRQ GPIO79，只能二选一：默认 `sdm845-xiaomi-mi8-dipper.dtb` 保持 Goodix；新增 `sdm845-xiaomi-mi8-dipper-fpc.dtb` 关闭 Goodix、启用 FPC1020（FPC 机型刷这个 DTB）。
- `patches/0010-Input-stmfts-bound-FTS5-FIFO-reads.patch`：移植 Mechres/xiaomi-mi8-dipper 的 FTS5 FIFO 读取修复，按 FTS5 事件计数只读取队列中实际存在的事件，并修正事件 ID 高半字节解析，避免休息时出现 10 个假触点/松手丢失；与现有 `st,active-scan-mask = <0x01>` 兼容。
- 纠正相机注释：官方 dipper-p0 DTS 中 OV7251 使用 CSIPHY3（`csiphy-sd-index = <3>`），并非与 S5K3M3 共用 CSIPHY1；硬件链路本身原 DTS 已正确。
- 硬件核对：dipper 官方 DTS/defconfig 只有 SMB1355/SMB1354 并联充电，没有 P9220 无线充电节点；Mi 8 也不支持无线充电。P9220/SMB1390 不是本机缺失项。

## 升级到主线 7.4（r14，2026-12-25）

- 基础内核从 `v7.3.10` 升到 Linux mainline `v7.4`，`LOCALVERSION` 改为 `-MI8-7400`，CI 产物名 `mi8-7400-Image`。
- 7.4 主线移除了 C Binder（`ANDROID_BINDER_IPC` / `ANDROID_BINDERFS`），只保留 Rust Binder。为保持小米 8 Android 用户态的 `binder` / `hwbinder` / `vndbinder` 兼容且不额外引入 rustc/bindgen 工具链，仓库 `drivers/android/` 回补了删除前最后一版 C Binder，并在 CI overlay 时覆盖进内核树。
- 修正 7.4 变动的配置符号：`SPMI_PMIC_ARB` → `SPMI_MSM_PMIC_ARB`，`INV_MPU6050` → `INV_MPU6050_IIO`，去掉已不存在的 `QCOM_SMBB`（改为审计 `CHARGER_QCOM_SMBB`）。
- 7.4 没有对应的 GKI/ACK 分支（最新 GKI 为 `android17-6.18`，再往后是计划中的 `android18-7.3`），因此 r14–r42 为普通 mainline 内核；r43 另行回移了 ACK/GKI 的关键 Android 特性与接口层（见上方 r43 章节，仍非官方 GKI KMI 认证镜像）。
- 构建优化：改用 kernel.org 官方 `.tar.xz`（SHA-256 校验）替代 `git clone --depth=1`；CI 安装 `ccache` 并用 `actions/cache@v4` 缓存 `$GITHUB_WORKSPACE/.ccache`，`make Image` 通过命令行传入 `CC="ccache aarch64-linux-gnu-gcc" HOSTCC="ccache gcc"`。

## 补齐项（2026-12-20）

- `patches/0001-ASoC-qcom-sdm845-fix-headset-button-mapping.patch`：sdm845-mainline MR!158 的耳机按键映射修复（BTN_1=音量+、BTN_2=音量-、BTN_3=语音助手）。
- `patches/0002-Input-stmfts-support-FTS5.patch`：移植 sdm845-mainline 的 STM FTS5 触摸支持（小米8 是 FTS5，7.3.10 主线 stmfts 只认 FTS4）。
- `patches/0003-dt-bindings-input-touchscreen-st-stmfts-Introduce-FTS5.patch`：对应的 dt-bindings 更新。
- `dts/`：WCD9340 MBHC 阈值；小米8 mic bias 走线（AMIC1<-BIAS4 / AMIC3<-BIAS1）+ ADC1..3 MCLK；触摸改 `st,stmfts5`；NFC 改 `nxp,pn553` 并补 pinctrl。
- `scripts/check_dtb.py`：直接解析 DTB 二进制校验关键节点（不再用 grep 标签名，避免误报）。

## 补齐项（第二轮）

- `patches/0004-usb-typec-qcom-pmic-dispatch-port-backend-via-resource-table.patch`、
  `patches/0005-usb-typec-qcom-pmic-add-PMI8998-port-handler.patch`：移植 taygoth/dipper-mainline-port 的 PMI8998 USB Type-C TCPM 支持（主线 7.3.10 的 qcom-pmic-typec 只有 PM8150B/PMI632）。补丁 0004 把 port probe 改成资源表分发，0005 新增 `qcom_pmic_typec_port_pmi8998.c`；PD PHY 复用 PM8150B（0x1700 寄存器块一致）。
- `dts/pmi8998.dtsi`：新增 `pmi8998_vbus`（0x1100）与 `pmi8998_typec`（0x1300 + 0x1700）节点，默认 disabled。
- `dts/sdm845-xiaomi-mi8-common.dtsi`：启用 `pmi8998_typec`/`pmi8998_vbus`，加 `usb-c-connector`（dual power/data role、source/sink PDO、sink-vdos 身份），`usb_1_dwc3` 改 `dr_mode = "otg"` + `usb-role-switch`，只保留 USB2 HS PHY。
- `drivers/media/i2c/imx363.c`：按 taygoth 在小米8 真机上的发现，`imx363_power_on()` 改为先开 MCLK 再上电/释放 reset（原顺序在小米8 上 sensor 不 ACK I2C，读 chip-id 报 -ENXIO）。
- 配置：`TYPEC`、`TYPEC_TCPM`、`TYPEC_QCOM_PMIC`、`USB_DWC3_DUAL_ROLE`、`USB_ROLE_SWITCH`、`USB_CONFIGFS`（含 `USB_CONFIGFS_F_FS`，设备模式 gadget 可用）、`REGULATOR_QCOM_USB_VBUS` 编进 Image。

## 补齐项（第三轮）

- `drivers/media/i2c/s5k3m3.c`：`s5k3m3_power_on()` 同样改为先开 MCLK 再上电、最后释放 reset（副摄 S5K3M3 与主摄共用同款 cam_cc gated 时钟）。
- `drivers/media/i2c/imx363.c`：`imx363_power_off()` 改为先拉 reset 再关 MCLK / 断电，与上电顺序对称。
- `dts/sdm845-xiaomi-mi8-common.dtsi`：audio-routing 补 `AMIC1..3 -> MCLK`（与 `ADC1..3 -> MCLK` 并存），录音链路更稳。
