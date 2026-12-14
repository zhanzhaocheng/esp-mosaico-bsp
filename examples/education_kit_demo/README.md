# ESP-Mosaico Education Kit 综合例程

本例程直接迁移自 `esp-mosaico/example/education_kit_test`：保留原版 480×480 Hub、
模块卡片、模块测试页布局和交互，只把各测试页的底层硬件访问替换为
`mosaico_module_*` 驱动。启动后由 `mosaico_module_mgr` 周期扫描左右扩展槽：

- 左槽 EEPROM：`0x50`
- 右槽 EEPROM：`0x51`
- 仅接受 CRC 校验通过的 EEPROM V1 描述符
- 根据 `board_type` 自动选择模块驱动
- Lighting Control 根据 `board_id=1/2` 选择对应驱动
- 支持模块拔出后回到 Hub，并在重新插入时重新识别

Hub 顶部提供 **EEPROM PROGRAM** 入口。烧录页可选择左/右槽及下列已注册
Education 模块类型（Lighting Control 1/2 分别写入 `board_id=1/2`），写入后逐字节
回读校验，再重启模块管理器并重扫目标槽。该页面直接复用
`module_eeprom_programmer` 的 EEPROM 镜像、分页写入和校验实现，不维护第二套协议。

## 支持的模块

- Module Key Array
- Module Rotary Knob
- Module Lighting Control 1 / 2
- Module Side Power
- Module Touch Expansion
- Module Motion Control
- Module IR & Environmental Sensing
- Module Drive & Generate
- Module Dual-Mode NFC

所有模块页只通过 `mosaico_module_*` 公共 API 操作硬件。电机类页面采用安全默认值：
Motion Control 不自动启动直流电机，Drive & Generate 默认保持 HARVEST，IR 发射也只在用户
点击 `SEND NEC` 时发送短帧。

Side Power 页面默认显示 10 分钟历史曲线，可切换 30 / 60 分钟窗口；曲线使用 5 秒采样，
同时显示自动识别的电池类型、充放电状态和 mV/min 斜率。

Touch Expansion 页面保留 8 铜柱音乐和 4 点人体导电测试。Touchpad 视图只包含浅色区域
和一个文件夹卡片：支持相对移动、单击选择、双击打开/关闭。完整 Windows 风格桌面、
浏览器联网、网页链接和单轴滚轮已迁移到独立的 `touchpad_desktop_demo`。

## 构建

```bash
idf.py -DIDF_TARGET=esp32s31 build
```
