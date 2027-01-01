# 方案 A+：保持 mainline 7.4 的 GKI-style 模块 ABI 路线

## 定位

方案 A 原版会回退到 `android17-6.18`，代价是丢掉当前 7.4 主线、620 项配置和 50/50 个 Android vendor hook 成果。A+ 的调整是：

- **Linux 先进性不变**：继续以 Linux 7.4 mainline 为唯一内核基线，不降到 6.18。
- **不破坏 r47**：r43–r47 的 ACK/GKI 特性、驱动、DTS、固件和 AnyKernel3 产物保持可用。
- **把 GKI 的“模块 ABI 基础设施”搬到 7.4 上**：启用 MODVERSIONS/GENDWARFKSYMS、模块签名、模块 BTF，并用外部探针模块验证 KMI 导出、`__versions` CRC、vermagic 与签名链路。
- **明确边界**：这是“GKI-style 模块 ABI”，不是 Google 官方 GKI，不是 Android 18，也不是官方 KMI 认证。官方 `android18-7.3` 分支当前未公开。

## r48 落地内容

1. 内核配置一次性补齐：
   - `CONFIG_MODULES=y`、`CONFIG_MODULE_UNLOAD=y`
   - `CONFIG_MODVERSIONS=y`
   - `CONFIG_GENDWARFKSYMS=y`（对齐官方 `gki_defconfig` 的新一代符号版本生成器）
   - `CONFIG_MODULE_SIG=y`、`CONFIG_MODULE_SIG_ALL=y`、`CONFIG_MODULE_SIG_SHA256=y`
     （7.4 主线签名选项没有 SHA-1，ACK 的 `MODULE_SIG_SHA1` 未回移；改用 SHA-256）
   - `CONFIG_DEBUG_INFO_BTF_MODULES=y`
   - `CONFIG_MODULE_ALLOW_BTF_MISMATCH=y`
2. 使用官方 `android17-6.18` GKI 的 `gki/aarch64/symbols/base` 作为**硬性基础符号面**：
   - `module_layout`
   - `__put_task_struct`
   - `utf8_data_table`
3. 引入 `gki/probe/` 外部探针模块，由 CI 使用本内核构建树编译、签名，验证：
   - `vmlinux.symvers` 中有导出符号 CRC；
   - `.ko` 含 `__versions`、`module_layout` 版本依赖、`modversions` vermagic；
   - `.ko` 已追加内核模块签名；
   - BTF/module BTF 链路可用。
4. `scripts/check_gki_abi.py` 在 CI 中生成 `gki-abi-report.txt` 和 `kmi-symbols.txt`，并上传：
   - `gki-abi-report.txt`
   - `kmi-symbols.txt`
   - `gki/probe/gki_probe.ko`
   - `kernel/vmlinux.symvers`

## r49 探针强化（2027-01-01）

- `gki/probe/gki_probe.c` 显式引用 `__put_task_struct` 与 `utf8_data_table`（`module_layout` 由 modpost 自动加入），探针 `__versions` 从 2 项扩展到 4 项（另含 `_printk`）；`utf8data` 结构体声明与 `fs/unicode/utf8n.h` 同型，GENDWARFKSYMS 生成的 CRC 与 `vmlinux.symvers` 一致。
- `scripts/check_gki_abi.py` 新增 ELF64 `__versions` 解析（`struct modversion_info`：u64 CRC + 56 字节符号名），要求全部 3 个 GKI base 符号出现在探针 `__versions` 中且 CRC 逐项匹配 `vmlinux.symvers`，并对 `__versions` 全量条目做 CRC 对照；`.BTF` 与 `.BTF.base` 改为强制检查项。
- CI `53126181520`（`5af6f03`）success：`probe __versions entries: 4 (__put_task_struct, _printk, module_layout, utf8_data_table)`，4 项 CRC 全部匹配，`RESULT: FAILED=0`；GKI base 3/3、19283 导出符号、db845c 96.4% / pixel 95.6% 保持不变。

## 官方 GKI 参考来源

- 仓库：`aosp-mirror/kernel_common`
- 分支：`android17-6.18`
- 参考提交：`1afe39edbe66c201d26f23f2e3396583238f6842`
- 复制的参考文件：
  - `gki/android17-6.18/aarch64/symbols/base`
  - `gki/android17-6.18/aarch64/symbols/db845c`
  - `gki/android17-6.18/aarch64/symbols/pixel`

`db845c`（同样面向 SDM845）和 `pixel` 列表在报告里只作为**符号名称覆盖率**的参考。它们的 CRC 和 ABI 类型图绑定 android17-6.18，和 7.4 主线不二进制兼容，不能据此声称官方 KMI 兼容。

## 仍不能做到 / 后续可做

- 官方 `android18-7.3` GKI 尚未公开；官方 GKI KMI 认证、Google 签名与 CTS/VTS 无法在云端自行完成。
- 小米 8 原厂 vendor/BSP 不是 GKI 架构；当前驱动仍以内建 Image 为主，外部 vendor 模块还需要逐个拆分、定义依赖并做真机加载测试。
- 7.4 mainline 不含 ACK 的 `CONFIG_MODULE_SCMVERSION` 和 `MODULE_SIG_SHA1`；若后续需要严格对齐 ACK，可单独回移，但不应影响主线 7.4 基线。
- 下一步可在真机上用本内核加载探针模块确认 `insmod` 行为，并逐步把 vendor 侧模块按 KMI 白名单外置。
