# 音频 speaker-id / GPIO27 取舍

结论：**保留 SPI2（ICM20690），不启用下游 `audio,speaker-id` 的 GPIO27 检测；
TAS2557 外放仍可正常播放，只是没有 speaker-id 校准选择。**

## 硬件冲突

原厂 `dipper-p0.dtsi` 中：

```dts
spk_id_pin: spk-id-pin@27 {
    compatible = "audio,speaker-id";
    audio,speaker-id-gpio = <&tlmm 27 0>;
    pinctrl-names = "pull_down", "pull_up", "no_pull";
    pinctrl-0 = <&spk_id_pull_down>;
    pinctrl-1 = <&spk_id_pull_up>;
    pinctrl-2 = <&spk_id_no_pull>;
};

tas2557@4c {
    ti,spk-id-pin = <&spk_id_pin>;
};
```

而主线 `&spi2`（QUP2，ICM20690 六轴 IMU）的 `qup_spi2_default` 固定使用
**GPIO27、28、29、30** 四根 QUP2 引脚：

```dts
qup_spi2_default: qup-spi2-default-state {
    pins = "gpio27", "gpio28", "gpio29", "gpio30";
    function = "qup2";
};
```

GPIO27 同时被 speaker-id 检测和 SPI2 MISO 占用，GPIO30 同时被原厂 TAS2557 IRQ
和 SPI2 片选/数据线占用。硬件上不能同时把 GPIO27 给两个外设。

## 为什么当前选择 SPI2

- ICM20690 是小米 8 唯一的加速度计/陀螺仪，官方 sensor 配置就是 SPI QUP2
  （`bus_instance=2`），主线和 Android 用户态都依赖它提供方向/运动数据；
- TAS2557 主线驱动 `sound/soc/codecs/tas2557-mainline.c` **不使用** speaker-id
  GPIO：它只读取 `ti,cdc-reset-gpios`（TLMM76）、可选 `ti,irq-gpios`，音频数据
  走 `tas2557_uCDSP.bin`（已内嵌）加载的 program/config，播放不需要 speaker-id；
- 原厂 speaker-id 的主要用途是按喇叭模组选择 TAS2557 校准固件
  `ti/tas2557/tas2557_cal.bin`。该文件目前不在固件仓库中，主线驱动在它缺失时
  只打印一次 warning 并继续工作（使用默认配置，没有逐机校准）。

## 影响与替代方案

- 影响：没有 speaker-id 检测和对应校准，外放音量保护/最大功率校准是通用的；
  不会导致无声或 TAS2557 无法 probe。
- 如果以后拿到原厂 `tas2557_cal.bin`（或针对具体扬声器的校准文件），可把它放入
  `/lib/firmware/ti/tas2557/tas2557_cal.bin`（或改成内嵌），无需占用 GPIO27；
  此时 speaker-id 仍由外部指定校准文件代替。
- r37 起 TAS2557 驱动支持可选 DT 属性 `ti,calibration-filename`（如
  `ti,calibration-filename = "ti/tas2557/dipper_cal.bin";`）覆盖默认校准文件路径，
  不指定时仍使用 `ti/tas2557/tas2557_cal.bin`；校准文件缺失只 warning，不会阻止播放。
- 只有在确认 ICM20690 改走其他总线（需要改板或重新飞线）后，才可能把 GPIO27
  还给 speaker-id；当前不改。

因此 `&tas2557` 节点只保留 `ti,cdc-reset-gpios`、`ti,i2s-bits`、
`ti,bypass-tmax`，不声明 `ti,spk-id-pin`，也不占用 GPIO30 IRQ。