# HelloCubic V2 Rescue

[![PlatformIO build](https://github.com/Tianjian/HelloCubic-V2-Rescue/actions/workflows/build.yml/badge.svg)](https://github.com/Tianjian/HelloCubic-V2-Rescue/actions/workflows/build.yml)

基于 **GeekMagic HelloCubic V2**（ESP32、16 MiB Flash、240x240 ST7789）的开源
自救、OTA 与状态显示固件。

设计原则是“网络优先”：先启动独立 AP 和 Web 服务，再初始化屏幕，这样即使
屏幕出问题也不会阻断救援。它支持整片 Flash 备份、槽位状态查询、app-only OTA、
有效槽位切换，以及在立方体屏幕上显示关键状态。

## 动机

GeekMagic 没有提供这个设备的源码。没有源码，设备的功能、维修和二次开发就都
只能依赖厂商的二进制。本项目是在没有官方源码的情况下，通过 DeepSeek Harness
对电路和原始开源硬件项目
[HoloCubic](https://github.com/peng-zhihui/HoloCubic) 进行分析，并借助开源的
ESP32/Arduino 框架做出来的。

目标是把设备的使用权、可维护性和可扩展性还给用户：提供救援和备份通道，把
屏幕等已有硬件能力接出来，并给社区一个可以继续迭代的基础，避免功能被
GeekMagic 厂商固件锁死。大家可以在 ESP-IDF/Arduino、PlatformIO、ST7789 和
HoloCubic 生态的基础上继续二次开发，而不是把这块硬件当成一个封闭电器。

本项目是独立的非官方项目，与 GeekMagic 没有隶属或背书关系；HelloCubic 和
GeekMagic 的名称归其权利人所有。

英文说明：[README.md](README.md)

## 屏幕效果

| LCD 直接显示（方向预览） | 反射镜视角的旋转预览 |
| --- | --- |
| ![LCD 直拍](docs/assets/screen-direct.jpg) | ![正向预览](docs/assets/screen-upright-preview.jpg) |

**LCD 直接显示是上下倒置的，但左右不反。** 这台立方体有反射镜组件，裸看 LCD
应当是上下颠倒、文字左右正向；经过反射镜后才是用户看到的方向。不要在这个
最终方向之上再加软件 180° 旋转。截图只是为了阅读的预览；**v1.5.2** 是已在
硬件上确认的方向。

屏幕显示内容包括：固件版本、AP 状态、SSID、IP、Web 地址、Flash 大小、当前槽、
另一槽、Heap 和 Uptime。

## 功能

- 独立 WPA2 AP + Web UI，HTTP Basic Auth。
- ST7789 240x240 状态屏（SPI mode 3、RGB、LEDC 背光）。
- **网络优先启动**：AP/Web 先起来，屏幕后初始化。
- 独立的整片 Flash 下载端口，需要每次启动生成的 token。
- 设备端计算整片 Flash SHA-256（V2 为 16 MiB）。
- 通过 `/update` 将 app-only 镜像写入空闲 OTA 槽。
- `/api/boot-slot` 校验、dry-run、切换另一有效槽位。
- `/api/partitions`、`/api/status` 等诊断接口。

## 硬件

仅适用于 **HelloCubic V2**（H2/V3.2.x），ESP32-WROOM-32E，16 MiB Flash；
不要用于 V4/H4 硬件。

| 功能 | GPIO / 说明 |
| --- | --- |
| TFT SCLK | 21 |
| TFT MISO | 13 |
| TFT MOSI | 22 |
| TFT DC | 19 |
| TFT RST | 23 |
| TFT CS | 不使用 |
| TFT BL | 25（LEDC channel 0） |
| MPU6050 SDA/SCL | 18 / 5（本固件不使用） |

ST7789 由项目内自带的最小驱动控制，不依赖 TFT_eSPI。更多见
[docs/hardware.md](docs/hardware.md)、[docs/display.md](docs/display.md)。

## 编译

需要 PlatformIO Core；`platformio.ini` 固定了 Arduino-ESP32 1.0.6 对应的
平台版本。

```bash
git clone https://github.com/Tianjian/HelloCubic-V2-Rescue.git
cd HelloCubic-V2-Rescue

cp src/config.example.h src/config.h
# 修改 src/config.h，设置你自己的 AP / Web 密码

pio run
# app 镜像：.pio/build/esp32dev/firmware.bin
```

`src/config.h` 已加入 `.gitignore`，示例配置使用占位密码。不要把带公开默认
密码的固件用于其他人可以物理接近的设备。仓库不提交预编译二进制，建议本地
编译并使用自己的凭据。

## 刷入

首次刷写通过 **原厂 HelloCubic Web UI**：

1. 让设备进入原厂 AP（`HelloCubic`，无密码，`192.168.4.1`）。
2. 打开 `http://192.168.4.1/update`，上传 app-only 的 `.bin`。
3. 等待重启，连接救援 AP，打开 `http://192.168.4.1/`。

原厂上传接口在 HTTP/1.1 下可能不稳定；测试机上稳定成功的方式是
`curl --http1.0`：

```bash
curl --http1.0 -sS --max-time 300 \
  -F "firmware=@.pio/build/esp32dev/firmware.bin" \
  http://192.168.4.1/update
```

或使用：

```bash
scripts/flash_via_stock.sh .pio/build/esp32dev/firmware.bin
```

**不要运行 `pio run -t upload`**。构建用的分区表只用于检查 3 MiB app 上限；
真实刷写走 OTA，写入原厂分区布局的空闲 app 槽，不改 bootloader/分区表。
详细步骤与恢复风险见 [docs/flashing.md](docs/flashing.md)。

## API

80 端口使用 Basic Auth；Flash 下载服务器在 81 端口，使用每次启动生成的 token
（在认证后的首页显示）。

| 端点 | 方法 | 作用 |
| --- | --- | --- |
| `/` | GET | 首页、槽位状态、下载链接、OTA 表单 |
| `/api/status` | GET | 芯片、Flash、Heap、AP、槽位、屏幕 JSON |
| `/api/partitions` | GET | 原始分区表 |
| `/api/flash/sha256` | GET | 整片 Flash SHA-256 |
| `/api/boot-slot` | POST | 校验/切换另一槽；`dry=1` 只校验 |
| `/api/display` | POST | `brightness=0..255`；`rotation`/`madctl` 为调试参数 |
| `/update` | POST | app-only OTA，multipart 字段 `firmware` |
| `http://192.168.4.1:81/flash.bin?token=...` | GET | 整片 Flash 下载（可带对齐的 `start`/`len`） |

`/api/display?rotation=` 只保留为元数据；这块屏的方向由反射镜结构决定，
最终方向是上下倒置、左右正向，且不再叠加 180° 旋转。`brightness` 有效：`0` 暗，`200`/`255` 亮。

## 安全与恢复

- 首次从原厂切到自救固件、以及后续 OTA 都只写 app 分区。若新固件在
  Wi-Fi/HTTP 启动前就失败，没有 UART0 就无法现场恢复；所以本项目坚持网络
  优先启动。
- 保留另一槽的有效原厂镜像。原厂 Bootloader 没有自动 OTA 回滚，只在镜像
  无效时 fallback 到另一槽。
- UART0（GPIO1/3）、GPIO0、EN、GND 是物理恢复路径。只能用 3.3 V TTL，
  共地，不要接 5 V 信号。
- **不要把整片 Flash 备份公开**：里面有 Wi-Fi 凭据、NVS 和设备特定数据。
  见 [SECURITY.md](SECURITY.md)。

## 目录

```text
src/        固件源码（main.cpp、display.cpp、字库、配置示例）
docs/       硬件、屏幕、刷写和截图说明
scripts/    编译/刷写辅助脚本
.github/    CI 构建
```

## 许可证

MIT，见 [LICENSE](LICENSE)。HelloCubic/GeekMagic 名称和原厂固件归其权利人；
本仓库不包含原厂固件镜像。
