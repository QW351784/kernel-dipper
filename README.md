# kernel-dipper

Xiaomi Mi8 (dipper / SDM845) 的 mainline 7.3.10 编译仓库。

- 基础内核：linux-stable `v7.3.10`（上游 7.3 稳定分支）
- 设备支持：sdm845-mainline `sdm845/7.1-dev` 的 dipper MR 补丁（在 7.3.10 上尽量应用，DTS 以本仓库 `dts/` 覆盖为准）
- 本仓库 `dts/` 下是修过 DTC 报错后的 DTS 文件，构建时覆盖到内核树

构建方式：GitHub Actions（`ubuntu-24.04` runner）。产物为 `sdm845-xiaomi-mi8-dipper.dtb`。
