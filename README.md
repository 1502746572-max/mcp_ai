# 基于 ESP32-S3 的 AI 语音视觉终端

> 一台能「听懂、回答、看见」的端侧设备：离线语音唤醒 → 云端大模型对话 → TTS 播报 → 摄像头抓图 → 云端视觉模型理解。
> 硬件基于 ESP32-S3（240×240 屏 + OV2640 + ES8311），软件基于 ESP-IDF + FreeRTOS，语音内核沿用 xiaozhi 协议。

---

## 1. 它做了什么

| 能力 | 实现方式 |
| --- | --- |
| 离线唤醒 | esp-sr 唤醒词检测，本地跑，不依赖网络 |
| 语音对话 | 录音 → Opus 编码 → WebSocket 上行 → 云端 ASR/LLM/TTS → Opus 下行 → 播放 |
| 屏幕交互 | LVGL 渲染状态与提示，240×240 |
| 视觉问答 | 设备起一个 HTTP 服务暴露 `/capture`，外部（MCP 工具 / Python 脚本）取图后交给视觉模型 |
| 配网 | Wi-Fi 配网 + 断线重连 + 心跳保活 |

一句话：**把「语音」和「视觉」两条链路塞进一颗只有 512KB 内部 SRAM 的 MCU 里，并让它稳定跑住。**

---

## 2. 硬件

| 部件 | 型号 | 连接 |
| --- | --- | --- |
| 主控 | ESP32-S3（双核 LX7，240MHz） | — |
| 音频 Codec | ES8311 | I2S + I2C0 |
| 摄像头 | OV2640（DVP 并口） | 见下方引脚表 |
| 显示屏 | ST7789 240×240 | SPI（DMA 刷屏） |
| 存储 | 外置 PSRAM（容量与频率见 sdkconfig） | SPI |

### 摄像头引脚（与原理图第 4 页一一对应）

```c
XCLK=P37  SIOD=P0  SIOC=P1  VSYNC=P41  HREF=P39  PCLK=P34
D0=P9  D1=P11  D2=P12  D3=P10  D4=P33  D5=P35  D6=P36  D7=P38
PWDN/RESET 未接 GPIO（硬件上拉）
```

⚠️ **两个必须记住的坑**：
1. **SIOD/SIOC 与 ES8311 共用 I2C0**，所以 `xiaozhi_cam_init()` 必须在 `xiaozhi_sr_init()` 之后调用，否则 I2C 仲裁冲突、摄像头初始化失败。
2. 摄像头 D0~D7 在模块上标的是 CAM_D2~CAM_D9，接线时按 **实际排针编号** 对，别按丝印序号对。

---

## 3. 软件架构

```
main/
├── main.c                 应用入口：初始化顺序、任务创建、主状态机
├── audio/                 音频链路
│   ├── xiaozhi_sr.c       唤醒词检测（esp-sr），同时负责初始化 I2C0
│   ├── xiaozhi_hard_codec.c  ES8311 驱动封装（I2S 采集/播放）
│   ├── xiaozhi_opus_encoder.c / _decoder.c   Opus 编解码
├── internet/              网络链路
│   ├── xiaozhi_wifi.c     配网、重连、心跳
│   ├── xiaozhi_active.c   设备激活 / 鉴权
│   └── xiaozhi_ws.c       WebSocket 长连接（JSON 控制帧 + Opus 二进制帧）
├── display/
│   ├── xiaozhi_lcd.c      ST7789 SPI DMA 刷屏
│   └── xiaozhi_display.c  LVGL 界面与状态显示
├── cam/
│   └── xiaozhi_cam.c      OV2640 初始化、取帧、JPEG 硬件解码为 RGB565、预览任务
├── http/
│   └── http.c             本地 HTTP 服务：GET / 与 GET /capture
├── button/
└── pre_data/              协议提示文本
```

### 数据流

```
唤醒(esp-sr) ─→ 录音(I2S) ─→ Opus 编码 ─→ WS 上行 ─┐
                                                   ├─→ 云端 ASR/LLM/TTS
屏幕状态(LVGL) ←─ 显示任务 ←────────────── Opus 下行 ←┘
                                    ↑
                              I2S 播放(ES8311)

外部工具 ──HTTP GET /capture──→ 摄像头取帧(JPEG) ──→ 云端视觉模型 ──→ 结果回传
```

### 关键设计决策

1. **按 RMS 给任务定优先级**：音频采集/播放是硬实时，UI 渲染是可丢帧的软实时。优先级从高到低：
   `音频采集 > 音频播放 > WS 收发 > 摄像头预览 > LVGL 刷新`。
2. **双核隔离绑定**：核 0 跑网络与采集，核 1 跑解码与渲染。目的是让音频任务永远有核可用，不被 Wi-Fi 协议栈或刷屏长时间抢占。
3. **分块推屏 + 主动让步**：整屏刷新的 DMA 传输会长时间占住 SPI，必须拆块，并在块间 `vTaskDelay` 主动让出 CPU。
4. **摄像头无帧时降级**：`/capture` 在摄像头未就绪时返回烧录在 Flash 里的占位图，保证外部工具不会因为设备没接摄像头而超时。

---

## 4. 构建与烧录

```bash
# 环境：ESP-IDF v5.x
idf.py set-target esp32s3
idf.py menuconfig          # 按板子实际情况配置 PSRAM、Flash 容量与分区表
idf.py build
idf.py -p COMx flash monitor
```

### 分区表

```csv
nvs,      data, nvs,     , 0x4000
otadata,  data, ota,     , 0x2000
phy_init, data, phy,     , 0x1000
factory,  app,  factory, , 6M
model,    data,        , , 300K      # 唤醒词模型
```

### 主要依赖

```yaml
espressif/button, espressif/qrcode, espressif/esp_lvgl_port,
78/xiaozhi-fonts, espressif/esp_codec_dev, espressif/esp-sr,
espressif/esp_audio_codec, espressif/esp_websocket_client
```

---

## 5. 复现步骤（别人拿到这台设备怎么验）

1. 上电，屏幕提示配网 → 手机连设备热点完成配网。
2. 说唤醒词，屏幕进入「聆听」状态 → 说一句话 → 设备播报回答。
3. 浏览器访问 `http://<设备IP>/capture`，应返回一张 JPEG 照片。
4. 浏览器访问 `http://<设备IP>/`，应显示服务运行页。

---

## 6. 故障分析与修复记录

> 这一节是整份 README 最值钱的部分。面试官看的不是"你做了什么"，是**你怎么定位问题**。
> 每条按「现象 → 定位手段 → 根因 → 修复 → 验证」写，缺一项就补一项。

### 6.1 SPI 总线抢占导致看门狗复位

- **现象**：界面刷新时随机重启，串口日志只有 `Task watchdog got triggered`，没有异常堆栈。
- **定位**：用逻辑分析仪同时抓 SPI CLK 与两路 CS。观察到刷屏 DMA 传输未结束时，摄像头推屏的 DMA 已启动，两路争用同一 SPI 外设，队列溢出。
- **根因**：LVGL 刷新与摄像头预览两个任务各自调用 SPI，没有互斥；且整屏推送的传输时间过长。
- **修复**：
  1. 用状态机把「刷屏」与「推摄像头帧」隔离开，同一时刻只允许一路持有 SPI；
  2. 整屏改为按固定行数分块推送（行数随分辨率调整）；
  3. 每块之间 `vTaskDelay(1)` 主动让步，给音频任务腾出 CPU。
- **验证**：修复后长时间连续运行，串口日志中再未出现该复位；修复前后可用逻辑分析仪对比 SPI 占用。

### 6.2 TLS 握手阶段 OOM（Panic）

- **现象**：建立 WSS 连接时偶发 `Guru Meditation Error` / heap 分配失败重启。
- **定位**：在 `esp_get_free_heap_size()` 与 `heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)` 打点，发现握手瞬间内部 SRAM 最大连续块跌破阈值。
- **根因**：TLS 握手需要大块连续内部 RAM；音频与摄像头缓冲占用了太多内部 SRAM，且碎片化严重。
- **修复**：
  1. 把音频收发缓冲与摄像头帧缓冲迁移到 PSRAM（`heap_caps_malloc(..., MALLOC_CAP_SPIRAM)`）；
  2. 裁剪 mbedTLS 配置，关闭用不到的密码套件与特性，降低握手峰值内存；
  3. 握手前预留连续内存，避免与音频缓冲初始化抢同一时间窗。
- **验证**：连续建立连接未再出现 OOM；heap 水位打点可复现。

### 6.3 弱网下音频缓冲级联阻塞

- **现象**：网络抖动时设备卡住，唤醒无响应，最终复位。
- **定位**：抓任务状态，确认发送任务阻塞在 ringbuffer 写满的循环里。
- **根因**：发送侧阻塞式等待，网络一慢就把上游采集任务一起拖死。
- **修复**：发送改为带超时，超时丢帧并记录计数，不让网络问题反压到采集链路。
- **验证**：人为限速与断网测试，观察丢帧计数与恢复时间。

### 6.4 摄像头初始化失败（I2C 冲突）

- **现象**：偶发 `cam_hal: SCCB init failed`。
- **根因**：`xiaozhi_cam_init()` 早于 `xiaozhi_sr_init()` 执行，I2C0 尚未初始化。
- **修复**：调整初始化顺序，并在 `xiaozhi_cam_init()` 里断言 I2C0 已就绪。

---

## 7. 已知限制 / 下一步

- [ ] 摄像头与音频的 SPI/I2S 资源仍靠约定顺序保证，没有抽象成统一的总线管理模块。
- [ ] 视觉链路依赖外部工具取图，设备端尚未做本地推理（下一步：上 esp-dl 跑轻量检测）。
- [ ] 配网失败后的重试策略偏简单。

---

## 8. 我负责了什么

> 一句话版本：**除 xiaozhi 协议与云端服务外，设备端全部由我独立完成。**

- 硬件：选型、原理图核对、板级调试（示波器 / 万用表 / 逻辑分析仪）。
- 驱动：ES8311（I2S）、OV2640（DVP + JPEG 解码）、ST7789（SPI DMA）、按键。
- 系统：FreeRTOS 任务划分与优先级、双核绑定、内存分级调度。
- 应用：语音链路、WebSocket 协议对接、本地 HTTP 服务、LVGL 界面。
- 工程：上述三个故障的定位与修复、测试记录整理。

---

## 9. 许可与致谢

语音协议与云端服务沿用 [xiaozhi-esp32](https://github.com/78/xiaozhi-esp32) 开源实现（MIT）；
设备端驱动、摄像头链路、HTTP 服务与稳定性修复为本项目自有代码。
