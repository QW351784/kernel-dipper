# kernel-dipper

Xiaomi Mi8 (dipper / SDM845) 的 mainline 7.3.10 编译仓库。

- 基础内核：linux-stable `v7.3.10`（上游 7.3 稳定分支）
- 设备支持：sdm845-mainline `sdm845/7.1-dev` 的 dipper MR 补丁（在 7.3.10 上尽量应用，DTS 以本仓库 `dts/` 覆盖为准）
- 本仓库 `dts/` 下是修过 DTC 报错后的 DTS 文件，构建时覆盖到内核树

构建方式：GitHub Actions（`ubuntu-24.04` runner）。产物为 `sdm845-xiaomi-mi8-dipper.dtb`。

## 补齐项（2026-12-20）

- `patches/0001-ASoC-qcom-sdm845-fix-headset-button-mapping.patch`：sdm845-mainline MR!158 的耳机按键映射修复（BTN_1=音量+、BTN_2=音量-、BTN_3=语音助手）。
- `patches/0002-Input-stmfts-support-FTS5.patch`：移植 sdm845-mainline 的 STM FTS5 触摸支持（小米8 是 FTS5，7.3.10 主线 stmfts 只认 FTS4）。
- `patches/0003-dt-bindings-input-touchscreen-st-stmfts-Introduce-FTS5.patch`：对应的 dt-bindings 更新。
- `dts/`：WCD9340 MBHC 阈值；小米8 mic bias 走线（AMIC1<-BIAS4 / AMIC3<-BIAS1）+ ADC1..3 MCLK；触摸改 `st,stmfts5`；NFC 改 `nxp,pn553` 并补 pinctrl。
- `scripts/check_dtb.py`：直接解析 DTB 二进制校验关键节点（不再用 grep 标签名，避免误报）。
