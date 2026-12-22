# P1.86 SM16386S ESP32-S3 直驱固件（初版）

PlatformIO + Arduino framework，ESP32-S3 N16R8，V7.3 转接板。

## 现状与最大风险
- SM16386S 是 SiLan S-PWM 自刷新驱动，NovaStar 按 SM16380SH 家族支持；
  **公开资料查不到寄存器初始化序列**（2026-12-19 检索）。`include/sm16386_init.h`
  是可配置占位表，**默认值不会点亮**，必须用逻辑分析仪抓 NovaStar 接收卡
  初始化波形或拿到 .rcfgx 后校准填入。不要把占位值当真值。
- 刷新引擎 v1：core1 专用任务 + GPIO 寄存器直写移位（确定性优先），
  双缓冲 RGB888 放 PSRAM。估算：43行×176移位×8位平面 ≈ 60k 次移位/帧，
  目标 40fps。LCD_CAM+GDMA 升级路径：把每行位平面预打包成 16-bit 字流
  （RGBx2/A/B/C/LAT/OE 编码为数据位，WR=CLK），用 esp_lcd i80 DMA 循环
  发送；注意 LAT 脉冲需额外字、会多移位一次，需在链长里补偿——实测后再切。
- 内容热更新与 OTA 已就绪，不依赖点亮校准。

## 编译状态
2026-12-20 已真编译通过（PlatformIO，RAM 16.4% / Flash 34.0%）；蜂鸣器 ledc 已改新 API。编译通过不等于能点亮，初始化/上传协议仍待校准。
2026-12-23 v2.0.0（远程管理+拉取 OTA）真编译通过（RAM 16.5% / Flash 40.0%，含 CA 证书包）；编码器 v2 PC 测试仍全过。未上板验证。

## 编译烧录
1. 装 PlatformIO（VS Code 插件或 `pip install platformio`）。
2. `pio run -e esp32-s3-n16r8 -t upload`（USB-C 接 ESP32 本体，勿与面板电源混接）。
3. `pio device monitor` 看串口，`help` 列命令。
4. 首次烧录必须 USB（分区表含双 OTA 分区）；之后可用 ArduinoOTA：
   `pio run -e esp32-s3-n16r8 -t upload --upload-port p186-panel.local`
   新固件启动成功后才标记 valid，失败自动回滚旧分区。

## 热更新
- 固件 OTA：ArduinoOTA（espota），OTA 期间自动拉低 EN 熄屏。
- 内容热更新（不重启）：HTTP `POST /frame`（172×86×3 RGB888 原始帧）、
  `POST /fill?r=&g=&b=`、`GET /test?m=row`、`GET /brightness?v=`。
  WiFi 凭据：串口 `wifi <ssid> <pass>` 存 NVS 后重启。

## 远程管理（v2.0.0，仅局域网，勿暴露公网）
- 令牌：首启自动生成存 NVS，串口打印（`token` 查看、`token <new>` 更换）；
  同时是 ArduinoOTA 密码。不进代码、不进仓库。
- `GET /status` 版本/分区/IP/运行时长/帧率（JSON）；`p186-panel.local` mDNS。
- `POST /restart`、`POST /check-update`、`POST /update` 均需请求头
  `X-Token: <令牌>`，无令牌 403 且不写任何字节。
  例：`curl -H "X-Token: <令牌>" -F firmware=@firmware.bin http://p186-panel.local/update`
- 拉取 OTA：开机 5 分钟后、之后每 6 小时查公开库最新 GitHub Release 的
  `manifest.json`（version_code/url/sha256）；TLS 用内置 CA 包验证，
  SHA256 不符中止且不切分区。发版：改 config.h 版本号 →
  `python3 tools/make_manifest.py .pio/build/esp32-s3-n16r8/firmware.bin <版本> <version_code>`
  → 建 Release v<版本>，资产 firmware.bin + manifest.json。
- 跨外网（MQTT/VPN）为第三步，等 VM101 运维栈部署后再加。

## 点亮测试顺序（限流 1A，端子电压 4.95–5.00V）
1. 不接面板电源，只接 ESP32 USB：串口应打印 ready，`status` 看 fps。
2. 接面板电源（先确认极性），低亮度 `bright 16`，`test solid` 单色全屏。
3. `test row` 单行扫描：确认行序、43 行是否走满、B 极性（config.h
   ROW_EN_ACTIVE_LOW 翻转对比）。
4. `test pixel`/`test cross`：确认 dummy 位置（config.h DUMMY_HEAD/TAIL，
   共 4 个）、列方向是否镜像。
5. `test gray` 灰度阶梯：确认位平面/GCLK 计数，调 GRAY_BITS 与 oe_burst。
6. 全白测电流与温升，再逐步升亮度；满亮电流约 3.2A，勿超端子/线材额定。

## 待校准清单
- [ ] SM16386S 初始化序列（解锁/43扫行数/电流/PWM深度/锁定）——逻辑分析仪抓包
- [ ] dummy 4 位置在链头还是链尾、列镜像
- [ ] 行序方向、B（行使能）极性、行移位注入位置
- [ ] OE/GCLK 每位平面脉冲数与灰度线性
- [ ] 亮度-电流曲线、满亮压降与发热
- [ ] BH1750/SHT30/SD/蜂鸣器/PIR/IR 手焊后逐个启用（引脚见 config.h）

## 安全时序
EN(GPIO14) 默认低→245 禁用→面板不亮；信号安全电平→首帧就绪→最后拉高 EN；
关机/OTA 先拉低 EN。蜂鸣器只 PWM。面板与 USB-C 供电二选一，严禁双电源。

## v2 编码器路线（2026-12-20，用户已选定）
按 StubbyDevs/SM16380_DMA（GPL-3.0-or-later）记录的 S-PWM 协议改编码器，
本固件随之按 GPL-3.0-or-later 发布。v1 保留不删，v2 在
`include/sm16386_encoder_v2.h`（自研实现，协议事实引自该库 PROTOCOL.md，
配置表为 kingdo9 SM16380SH regtype2、reg0 改 43 扫）：
- 172×86 / 1/43 扫 / 链长 176（4 dummy 默认尾部，dummyHead 可调）
- 串行行选：A 行时钟脉冲、B 行使能（极性可调）、C 单个 '1' 逐行移位
- 上传：帧存模型 level<<9；held-OE 与 continuous（填充整扫描周期）两种
- 输出 uint16 字流（2 字/时钟），待接 LCD_CAM i80 + GDMA 循环扫描
- PC 端测试 `test/encoder_v2_test.cpp` 已跑通（见下）；ESP32-S3 交叉编译通过
- 未证实/待实测：SM16386S 与 SM16380 寄存器兼容性、ROW_CLKS（暂 232）、
  dummy 位置、行序、B 极性、链方向。点不亮则抓接收卡波形校准。
