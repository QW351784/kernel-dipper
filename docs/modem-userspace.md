# 小米 8（dipper）modem / WiFi 用户态配套

本仓库的内核已经把 MSS remoteproc、IPA、WCN3990 WiFi/BT 驱动和 `mba.mbn` /
`modem.mdt` 的加载路径接好，但 **modem 本体和 WLAN modem 固件不内嵌进 Image**：

- `&mss_pil` 的 `firmware-name = "mba.mbn", "modem.mdt"`；
- `modem.mbn` 约 60 MB，远大于 Image 内嵌固件（`CONFIG_EXTRA_FIRMWARE` 只有 16 个
  小固件），而且 Xiaomi 原厂 modem 分区本身就是 `mba.mbn` + `modem.mdt` +
  `modem.b00..b28` 的分段布局；
- WCN3990 的 `wlanmdsp.mbn` 由用户态 `tftpserver`（`tqftpserv`）从同一个
  firmware 目录读取并送给 modem。

## 1. 内核侧依赖（已编入 Image）

| 项 | 配置 / 节点 | 说明 |
|---|---|---|
| MSS remoteproc | `CONFIG_QCOM_Q6V5_MSS=y`、`&mss_pil` | `mba.mbn` + `modem.mdt` |
| QRTR | `CONFIG_QRTR=y`、`CONFIG_QRTR_SMD=y` | AP 与 modem 的 IPC 通道 |
| RMTFS | `CONFIG_QCOM_RMTFS_MEM=y`、`rmtfs@f7301000` | 2 MB 共享内存，`client-id=1` |
| WiFi | `CONFIG_ATH10K_SNOC=y`、`&wifi` | WCN3990，固件 `board-2.bin`/`firmware-5.bin` 已内嵌 |
| 蓝牙 | `CONFIG_BT_QCA=y`、`CONFIG_BT_HCIUART_QCA=y` | 固件 `crbtfw21.tlv`/`crnv21.bin` 已内嵌 |
| IPA | `CONFIG_QCOM_IPA=y`、`&ipa` | `ipa_fws.mbn` 已内嵌 |

固件加载器最终从内核 firmware 搜索路径读取 `mba.mbn` 和 `modem.mdt`。如果系统
把原厂分区挂在 `/vendor/firmware_mnt/image`，建议在启动参数里加入：

```text
firmware_class.path=/vendor/firmware_mnt/image
```

或者把下面的文件放到 `/lib/firmware/`（平铺即可，DTS 使用平铺文件名）：

```text
mba.mbn
modem.mdt
modem.b00 ... modem.b28   # 原厂分段镜像；若只有单文件 modem.mbn 见下方说明
wlanmdsp.mbn
modemr.jsn
modemuw.jsn
```

## 2. 文件从哪里来

### Android 原厂分区（推荐）

小米 8 的 modem 分区挂载点为 `/vendor/firmware_mnt`，固件位于
`/vendor/firmware_mnt/image/`。需要的文件：

- `mba.mbn`（238,304 字节）
- `modem.mdt` + `modem.b00` ~ `modem.b28`
- `wlanmdsp.mbn`（3,645,892 字节）
- `modemr.jsn`、`modemuw.jsn`
- 可选 `adspr.jsn` / `adspua.jsn`、`cdspr.jsn`、`slpir.jsn` / `slpius.jsn`
  （ADSP/CDSP 已内嵌 mbn，只有 mdt 元数据需要时使用）

### 非原厂系统或只有单个 `modem.mbn` 的固件包

仓库 `Akitlove/firmware-xiaomi-dipper` 提供的是单文件：

- `mba.mbn`（238,304 字节）
- `modem.mbn`（60,166,352 字节，完整 ELF 镜像，非分段格式）
- `wlanmdsp.mbn`（3,645,892 字节）
- `modemr.jsn`、`modemuw.jsn`

主线 `qcom_mdt_load_no_init()` 通过 ELF 是否分段决定加载方式：完整的单文件
`modem.mbn` 作为非 split 镜像加载。因此使用单文件包时，把它复制成 DTS 期望的
文件名即可：

```sh
cp mba.mbn /lib/firmware/mba.mbn
cp modem.mbn /lib/firmware/modem.mdt
cp wlanmdsp.mbn /lib/firmware/wlanmdsp.mbn
cp modemr.jsn modemuw.jsn /lib/firmware/
```

更稳妥的做法仍是从原厂 `modem` 分区复制 `modem.mdt` + `modem.b00..b28`，这样和
Xiaomi bootloader/modem 的签名与分段布局完全一致。

## 3. 用户态服务（必须运行）

`modem.mbn`/`modem.mdt` 被 MSS remoteproc 加载后，还需要 AP 侧服务应答 modem
的文件系统/QMI 请求，否则 modem 停在早期阶段，WiFi WLFW 也不可用：

| 服务 | 典型二进制 | 作用 |
|---|---|---|
| QRTR name server | `qrtr-ns` | 注册 QMI 服务 |
| RMTFS | `rmtfs` | 通过共享内存回应 modem 的文件读写（efs 分区） |
| tftpserver | `tqftpserv` / `tftp_server` | 把 `wlanmdsp.mbn` 通过 QMI 送给 modem |

Android 原厂系统一般在 `init.qcom.rc` / vendor init 中已启动对应服务（名称可能是
`vendor.qti.hardware.qrtr` / `vendor.qti.rmtfs` / `vendor.qti.tftp` 等）；用
PostmarketOS / Alpine / systemd 时安装 `rmtfs`、`qrtr`、`tqftpserv` 并启用对应的
service。

### 3.1 一键平铺安装脚本（r37）

非 Android 或手写部署可用仓库自带脚本校验并复制固件，避免遗漏分段镜像：

```sh
# 从已挂载的小米原厂 firmware 分区安装（推荐）
sudo scripts/setup-dipper-modem.sh --source /vendor/firmware_mnt/image

# 只有单文件 modem.mbn 的固件包
sudo scripts/setup-dipper-modem.sh --source /path/to/firmware --single-modem

# 只校验不复制
scripts/setup-dipper-modem.sh --source /path/to/firmware --dry-run
```

脚本会检查 `mba.mbn`/`wlanmdsp.mbn` 体积、`modem.mdt` 与 `modem.b00..b28` 分段是否存在，
复制到 `/lib/firmware`（或 `--dest` 指定目录），并提醒仍需启动 `qrtr-ns`、`rmtfs`、
`tqftpserv`；不会修改固件内容或签名。

## 4. 启动后检查

```sh
# MSS / ADSP / CDSP remoteproc 状态（running 为成功）
for r in /sys/class/remoteproc/remoteproc*; do
  echo "$r: $(cat "$r/name" 2>/dev/null) $(cat "$r/state" 2>/dev/null)"
done

# 内核是否加载了 mba/modem
dmesg | grep -Ei 'mss|q6v5|modem|rmtfs|qrtr|ipa|wcn3990|ath10k'

# WiFi 网卡与蓝牙
ip link 2>/dev/null
ls /sys/class/net 2>/dev/null
hciconfig -a 2>/dev/null

# QRTR 节点
ls -l /dev/qrtr* /dev/rmtfs* 2>/dev/null
```

常见失败原因：

1. **`mba.mbn`/`modem.mdt` 找不到**：检查 `firmware_class.path` 或 `/lib/firmware`
   下的平铺文件；注意文件名大小写和扩展名。
2. **MSS 进入 running 后 WiFi 仍无设备**：`rmtfs` / `tqftpserv` / `qrtr-ns` 未启动，
   或 `wlanmdsp.mbn` 不在 `tftpserver` 读取的目录。
3. **modem 崩溃重启**：`rmtfs` 共享内存区域必须与 DTS 的
   `rmtfs@f7301000`（2 MB，`client-id=1`）一致；DTS 已保留该 `no-map` 区域。

## 5. 不要做的事

- 不要把 `modem.mbn` 塞进 `CONFIG_EXTRA_FIRMWARE`：体积过大，而且原厂 modem
  分区本身应作为固件源；
- 不要关闭 `rmtfs@f7301000` 的 `no-map` 保留区；
- 需要 `wlanmdsp.mbn` 时不要只复制 `mba.mbn`/`modem.mdt`，否则 WiFi 会卡在
  WLFW 请求超时。