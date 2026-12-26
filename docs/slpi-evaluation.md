# SLPI（传感器低功耗岛）评估结论

结论：**保持 `&slpi_pas` disabled，不启用 SLPI，由 AP 直接访问四颗传感器。**

## 现状

- 内核配置已包含 `CONFIG_QCOM_Q6V5_PAS=y`，DTS 中 `&slpi_pas` 已指向
  `slpi.mbn`（保留 20 MB `slpi_mem` 区域），但 `status = "disabled"`。
- AP 直连传感器路径：
  - I2C QUP1（`i2c1`，GPIO17/18）：TMD2725 光感/距离、AK09918 磁力计、
    BMP285 气压计；
  - SPI QUP2（`spi2`，GPIO27-30）：ICM20690 六轴 IMU，中断 GPIO118；
  - TAS2557 在 `i2c5` 0x4c，NFC 在 `i2c3` 0x28。
- 内核没有 SLPI/QMI sensor 的用户态消费链路（没有 `qcom,msm-ssc-sensors`
  完整 HAL、`sensors.qcom` / `slpi_us` 服务），即使启动 SLPI，也不会自动把
  光感/距离/IMU 数据送到标准 IIO 或 Android sensors HAL。

## 启用 SLPI 的风险

1. **总线抢占**：SLPI 固件默认会初始化/复位传感器 I2C/SPI 总线。AP 侧
   `i2c1`、`spi2` 上直连的 TMD2725、AK09918、BMP285、ICM20690 正在使用同一
   组控制器，SLPI 启动后可能把传感器拉进 SSC 侧，导致 AP 驱动 probe 失败或
   读取超时。
2. **无消费者**：主线内核没有 SLPI 传感器协议驱动，SLPI 起来了也无法通过
   `/dev/sensors` 或 IIO 得到有意义的数据；反而增加内存占用和启动时间。
3. **调试难度**：SLPI 固件加载失败会留下 remoteproc 报错，容易与传感器
   probe 失败混淆。

## 何时重新评估

只有在同时满足下面条件时再考虑打开 `&slpi_pas`：

1. 有可用的 `slpi.mbn`（以及配套 `slpir.jsn`/`slpius.jsn`，如果需要）并已验证签名；
2. 有完整用户态 SLPI sensor 服务（Android `sensors.qcom`/SSC HAL 或主线
   `libssc`/`qmi` 方案）；
3. 把 AP 直连的 `i2c1`/`spi2` 传感器节点全部 disable，避免双主人访问；
4. 实机确认 SLPI 不会复位/占用 AP 仍在使用的 I2C/SPI 控制器。

在满足上述条件前，`&slpi_pas` 保持 disabled 是功能优先的正确选择；`slpi.mbn`
不内嵌进 Image，`check_dtb.py` 也断言 `&slpi_pas` 保持 disabled。