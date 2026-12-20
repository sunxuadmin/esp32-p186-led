# ESP32-S3 驱动 P1.86 LED 模组

用 ESP32-S3 直驱创维 P1.86 LED 模组（172x86 像素，1/43 扫，SM16386S S-PWM 列驱，串行行选），通过自制 HUB75 转接板（74HCT245 电平转换）连接。

- firmware/ 固件：WiFi OTA 热更新（双分区回滚）、HTTP 内容推送、点亮测试模式、SM16386 编码器 v2（PC端仿真测试通过）
- board-v7.3/ 转接板 Gerber/BOM/CPL

固件基于 SM16380_DMA 协议文档的公开资料自研实现，GPL-3.0-or-later。
状态：板子已下单，SM16386S 寄存器兼容性待实测校准。
