# 小智 · 基于 ESP32-S3 的 AI 语音视觉终端

> 一台能「听懂、回答、看见」的端侧设备：离线语音唤醒 → 云端大模型对话 → TTS 播报 → 摄像头抓图 → 云端视觉模型理解。
> 硬件：ESP32-S3 + ES8311 + OV2640 + ST7789（240×240）。
> 软件：ESP-IDF + FreeRTOS，语音协议沿用 [xiaozhi](https://github.com/78/xiaozhi-esp32)，设备端驱动与视觉链路自研。

---

## 能力

| 能力 | 实现 |
| --- | --- |
| 离线唤醒 | esp-sr 唤醒词检测，本地运行，不依赖网络 |
| 语音对话 | 录音 → Opus 编码 → WebSocket 上行 → 云端 ASR/LLM/TTS → Opus 下行 → 播放 |
| 屏幕交互 | LVGL 渲染表情、字幕与状态，240×240 |
| 视觉问答 | 设备本地 HTTP 服务暴露 `/capture`，电脑端 MCP 工具取图交给云端视觉模型 |
| 网络 | Wi-Fi 配网、断线重连、心跳保活 |

设计上的两个取舍：
- **实时性**：音频是硬实时、界面是软实时，因此按 RMS 划分任务优先级并做双核隔离绑定；
- **资源**：内部 SRAM 只有 512KB，靠 PSRAM 分级调度把"大而整"的缓冲迁出去，内部 RAM 留给协议栈与实时任务。

---

## 硬件连接

| 部件 | 型号 | 接口 |
| --- | --- | --- |
| 主控 | ESP32-S3 | — |
| 音频 Codec | ES8311 | I2S + I2C0 |
| 摄像头 | OV2640 | DVP 并口 |
| 显示屏 | ST7789 (240×240) | SPI |
| 外扩内存 | PSRAM | SPI |

![硬件框图](docs/hardware-block.svg)

> 框图只标接口与总线归属，不涉及具体器件参数（
> 实线＝数据通路，虚线＝控制/配置）。

摄像头引脚（与原理图第 4 页一一对应）：

```c
XCLK=P37  SIOD=P0  SIOC=P1  VSYNC=P41  HREF=P39  PCLK=P34
D0=P9  D1=P11  D2=P12  D3=P10  D4=P33  D5=P35  D6=P36  D7=P38
```

注意：摄像头 SCCB 与 ES8311 共用 I2C0，两者的初始化有先后要求，否则总线会冲突。

---

## 软件结构

```
main/
├── main.c                  应用入口、任务创建、主状态机
├── audio/                  唤醒词、ES8311 驱动封装、Opus 编解码
├── internet/               Wi-Fi 配网与重连、设备激活、WebSocket 协议
├── display/                ST7789 刷屏、LVGL 界面
├── cam/                    OV2640 初始化、取帧、JPEG 硬件解码、预览任务
├── http/                   本地 HTTP 服务：GET / 与 GET /capture
└── button/

mcp/                        电脑端（Python，不属于固件）
├── vision_tool.py          FastMCP 工具：取图 → 调视觉模型 → 返回文字
├── mcp_pipe.py / calculator.py / mcp_config.json
├── requirements.txt
└── .env.example            环境变量模板（真实 .env 不入库）
```

### 语音链路

```
唤醒(esp-sr) → 录音(I2S) → Opus 编码 → WS 上行 → 云端 ASR/LLM/TTS
                                                    ↓
屏幕(LVGL) ← 显示任务 ←──────── Opus 下行 ←─────────┘
                             ↓
                        I2S 播放(ES8311)
```

### 视觉链路

```
小智(云端) 触发工具调用
        ↓
vision_tool.py  analyze_image()        ← 运行在电脑上
        │  HTTP GET http://<ESP32_IP>/capture
        ↓
ESP32 HTTP Server → OV2640 取帧(JPEG) → 直接回传字节流
        ↓
Base64 → 阿里云 DashScope qwen3-vl-plus → 一句话描述 → 回设备播报
```

---

## 构建与烧录

```bash
# ESP-IDF v5.x
idf.py set-target esp32s3
idf.py menuconfig     # 按板子配置 PSRAM 与分区
idf.py build
idf.py -p COMx flash monitor
```

关键配置（PSRAM 场景必须核对）：

| 配置项 | 建议值 | 作用 |
| --- | --- | --- |
| `SPIRAM_MALLOC_ALWAYSINTERNAL` | `16384` | 小对象强制落内部 RAM |
| `SPIRAM_MALLOC_RESERVE_INTERNAL` | `32768` | 预留内部 RAM 给 DMA 数据 |

依赖：`esp_lvgl_port`、`esp_codec_dev`、`esp-sr`、`esp_audio_codec`、`esp_websocket_client`、
`78/xiaozhi-fonts`、`espressif/button`。

---

## 运行（电脑端视觉工具）

> **前提：ESP32 与运行工具链的电脑必须在同一个局域网。** 设备的 HTTP 服务只监听内网地址，公网访问不到。

```bash
cd mcp
pip install -r requirements.txt
copy .env.example .env      # 填入 DASHSCOPE_API_KEY
python vision_tool.py
```

首次运行前修改 `vision_tool.py` 里的 `ESP32_IP` 为串口日志中打印的设备地址。

---

## 我负责的部分

除 xiaozhi 的语音协议与云端服务外，**设备端代码全部由我独立完成**：

- 硬件：选型、原理图核对、板级调试（示波器 / 逻辑分析仪）
- 驱动：ES8311（I2S）、OV2640（DVP + JPEG 解码）、ST7789（SPI DMA）、按键
- 系统：FreeRTOS 任务划分与优先级、双核绑定、内存分级调度
- 应用：语音链路、WebSocket 协议对接、本地 HTTP 服务、LVGL 界面
- 稳定性：在 512KB SRAM 约束下完成内存与并发治理，设备可长时间连续运行

---

## 许可

自有代码见 [LICENSE](LICENSE)（MIT）。
语音协议与云端服务沿用 [xiaozhi-esp32](https://github.com/78/xiaozhi-esp32)（MIT），版权归原作者；
视觉工具基于 Model Context Protocol Python SDK。
