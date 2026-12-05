# 基于 ESP32-S3 的 AI 语音视觉终端

> 一台能「听懂、回答、看见」的端侧设备：离线语音唤醒 → 云端大模型对话 → TTS 播报 → 摄像头抓图 → 云端视觉模型理解。
> 硬件基于 ESP32-S3（240×240 屏 + OV2640 + ES8311），软件基于 ESP-IDF + FreeRTOS，语音协议沿用 xiaozhi，
> 视觉侧由一个本地 MCP 工具把设备画面接进大模型。

---

## 1. 它做了什么

| 能力 | 实现方式 |
| --- | --- |
| 离线唤醒 | esp-sr 唤醒词检测，本地跑，不依赖网络 |
| 语音对话 | 录音 → Opus 编码 → WebSocket 上行 → 云端 ASR/LLM/TTS → Opus 下行 → 播放 |
| 屏幕交互 | LVGL 渲染状态与提示，240×240 |
| 视觉问答 | 设备起本地 HTTP 服务暴露 `/capture`；电脑上的 MCP 工具取图后交给云端视觉模型（Qwen-VL） |
| 配网 | Wi-Fi 配网 + 断线重连 + 心跳保活 |

一句话：**把「语音」和「视觉」两条链路塞进一颗只有 512KB 内部 SRAM 的 MCU 里，并让它稳定跑住。**

---

## 2. 硬件

| 部件 | 型号 | 连接 |
| --- | --- | --- |
| 主控 | ESP32-S3（双核 LX7） | — |
| 音频 Codec | ES8311 | I2S + I2C0 |
| 摄像头 | OV2640（DVP 并口） | 见下方引脚表 |
| 显示屏 | ST7789 240×240 | SPI（DMA 刷屏） |
| 存储 | 外置 PSRAM（容量与频率见 `sdkconfig`） | SPI |

### 摄像头引脚（与原理图第 4 页一一对应）

```c
XCLK=P37  SIOD=P0  SIOC=P1  VSYNC=P41  HREF=P39  PCLK=P34
D0=P9  D1=P11  D2=P12  D3=P10  D4=P33  D5=P35  D6=P36  D7=P38
PWDN/RESET 未接 GPIO（硬件上拉）
```

⚠️ **两个必须记住的坑**：
1. **SIOD/SIOC 与 ES8311 共用 I2C0**，所以 `xiaozhi_cam_init()` 必须在 `xiaozhi_sr_init()` 之后调用，否则 I2C 仲裁冲突、摄像头初始化失败。
2. 摄像头 D0~D7 在模块上标的是 CAM_D2~CAM_D9，接线时按**实际排针编号**对，别按丝印序号对。

---

## 3. 软件架构

```
main/
├── main.c                 应用入口：初始化顺序、任务创建、主状态机
├── audio/
│   ├── xiaozhi_sr.c       唤醒词检测（esp-sr），同时负责初始化 I2C0
│   ├── xiaozhi_hard_codec.c  ES8311 驱动封装（I2S 采集/播放）
│   └── xiaozhi_opus_encoder.c / _decoder.c   Opus 编解码
├── internet/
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
└── button/

mcp/                       ← 电脑端（Python），不属于固件
├── vision_tool.py         FastMCP 工具：取图 → 调 Qwen-VL → 返回文字
├── mcp_pipe.py            MCP 管道 / 桥接
├── calculator.py          示例工具
├── mcp_config.json        MCP 客户端配置
├── requirements.txt
└── .env.example           环境变量模板（真实 .env 不入库）
```

### 语音数据流

```
唤醒(esp-sr) ─→ 录音(I2S) ─→ Opus 编码 ─→ WS 上行 ─┐
                                                   ├─→ 云端 ASR/LLM/TTS
屏幕状态(LVGL) ←─ 显示任务 ←──────────────── Opus 下行 ←┘
                                    ↑
                              I2S 播放(ES8311)
```

### 视觉数据流

```
小智(云端) 发起工具调用
        │
        ▼
vision_tool.py  analyze_image()          ← 电脑上跑
        │  HTTP GET http://<ESP32_IP>/capture
        ▼
ESP32 HTTP Server  ─→ OV2640 取帧(JPEG) ─→ 直接回 JPEG 字节流
        │
        ▼
Base64 编码 ─→ 阿里云 DashScope qwen3-vl-plus ─→ 一句话描述 ─→ 回给小智播报
```

### 关键设计决策

1. **按 RMS 给任务定优先级**：音频采集/播放是硬实时，UI 渲染是可丢帧的软实时。优先级
   `音频采集 > 音频播放 > WS 收发 > 摄像头预览 > LVGL 刷新`。
2. **双核隔离绑定**：核 0 跑网络与采集，核 1 跑解码与渲染，让音频任务永远有核可用。
3. **分块推屏 + 主动让步**：整屏刷新的 DMA 会长时间占住 SPI，必须拆块，块间 `vTaskDelay` 让出 CPU。
4. **摄像头无帧时降级**：`/capture` 在摄像头未就绪时返回烧录在 Flash 里的占位图，保证上游不超时。

---

## 4. 构建与烧录（固件）

```bash
# ESP-IDF v5.x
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

## 5. 运行（电脑端 MCP 视觉链路）

> ⚠️ **前提：ESP32 和运行 MCP 的电脑必须在同一个局域网（同一 Wi-Fi）。**

```bash
cd mcp
pip install -r requirements.txt

# 复制模板并填入你自己的 Key
copy .env.example .env        # Windows
# 然后编辑 .env：DASHSCOPE_API_KEY=sk-xxxx

python vision_tool.py
```

启动前**必须改一处**：`vision_tool.py` 里的

```python
ESP32_IP = "172.20.10.11"   # 改成串口日志里 esp32 实际拿到的 IP
```

设备 IP 在串口日志里能看到，形如 `xiaozhi_wifi: got ip:192.168.1.23`。

---

## 6. 为什么必须「同一个 Wi-Fi」

这是整套视觉链路的硬约束，不是配置麻烦：

1. **设备的 HTTP 服务只在内网可达**。ESP32 从路由器（或手机热点）拿到的是 `192.168.x.x` / `172.20.10.x`
   这类私有地址，公网根本路由不到。`vision_tool.py` 里的 `requests.get("http://<ESP32_IP>/capture")`
   是从电脑直接连设备，两者不在一个二层网络里就必然连不上。
2. **没有做端口映射或内网穿透**。要让公网访问，得在路由器上把设备的 80 端口映射出去，
   或者用 frp / ngrok 之类的隧道——本项目都没做，也不建议做（把摄像头接口暴露到公网是安全问题）。
3. **所以正确的用法是**：手机开热点或家里路由器 → ESP32 和电脑连同一个 → 电脑跑 `vision_tool.py`
   → 小智触发工具调用 → 电脑取图 → 云端识别 → 结果回到设备播报。

**常见坑**：
- 设备重连后 IP 会变（DHCP），`vision_tool.py` 里写死的 IP 就失效了 → 建议在路由器里给设备绑定静态 IP；
- 手机热点下电脑和设备都能上网但互相 ping 不通 → 部分热点开了「AP 隔离」，关掉即可；
- Windows 防火墙拦截 Python 的入站？注意这里是电脑**出站**请求，不受影响；但如果反向让设备连电脑，
  就要放行入站。

---

## 7. 故障与修复记录

> 每条按「现象 → 定位手段 → 根因 → 修复 → 验证」写。这一节比功能列表更能说明问题。

### 7.1 屏幕不亮且每 5 秒复位：LVGL 适配层用错了屏接口

- **现象**：屏不亮，系统反复重启，串口只有 `Task watchdog got triggered`，没有堆栈。
- **定位**：先做对照实验（只开屏 / 只开摄像头 / 两者同开）排除并发；再对照 ESP-IDF 的屏驱动结构，
  发现 LVGL 适配层调用的是 `lvgl_port_add_disp_rgb()`。
- **根因**：`lvgl_port_add_disp_rgb()` 是给**并行 RGB 屏**用的——那类屏没有显存，必须靠 VSYNC 同步，
  所以函数内部会**死等一个同步信号**。而 ST7789 是 **SPI 屏**，自带 GRAM，根本不产生 VSYNC。
  死等期间它占着 SPI 临界区锁，CPU0 被长时间阻塞，空闲任务跑不了 → 喂不了狗 → 5 秒复位。
- **修复**：`xiaozhi_lcd.c` 里把 `esp_lcd_panel_io_handle_t` 提升为全局句柄，保证控制权能传给上层；
  `xiaozhi_display.c` 改用标准 SPI 接入路径。
- **验证**：修复后长时间连续运行，串口日志中再未出现该复位。

### 7.2 TLS 握手阶段 OOM

- **现象**：建立 WSS 连接时偶发 Panic / heap 分配失败。
- **定位**：周期性打印 `esp_get_free_heap_size()` 与
  `heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)`，发现空闲总量还有余量、
  但**最大连续块**不够——TLS 握手要的恰恰是一大块连续内部 RAM。
- **根因**：碎片化，不是总容量不足；音频与摄像头缓冲占用了太多内部 SRAM。
- **修复**：音频收发缓冲、摄像头帧缓冲迁到 PSRAM；内部 SRAM 留给协议栈与实时任务；
  裁剪 mbedTLS 配置，关闭用不到的密码套件与特性，降低握手峰值。
- **代价**：PSRAM 更慢，所以只迁"大而整"的缓冲区，音频 DMA 缓冲仍留在内部 RAM。

### 7.3 Opus 解码器收到非 Opus 数据

- **现象**：日志刷 `ESP_OPUS_DEC: Failed to decode opus frame. input buffer length (340) ... error:-4`。
- **定位**：同一时刻日志里有 `xiaozhi_sr: sr输出数据的大小:1024`，而 340 字节并不是任何合法的 Opus 包长。
- **根因**：数据来源与消费者格式不匹配——唤醒/识别链路的 PCM 数据被送进了解码器。
- **修复**：在音频分发入口按数据标记与包长先校验再路由，PCM 与 Opus 各走各的通路。
- **一句话**：编码格式是一条链路的契约，跨链路复用缓冲迟早出事。

### 7.4 LVGL 里「先对齐、后设宽度」，对齐不生效

- **现象**：控件怎么调都不居中，`lv_obj_align_to()` 写了跟没写一样。
- **根因**：LVGL 的对齐是基于对象的**当前尺寸**计算的。宽度还是默认值（或 `LV_SIZE_CONTENT`）时先对齐，
  等后面内容变了、宽度变了，位置不会重算。
- **修复**：先 `lv_obj_set_style_width(obj, 240, LV_PART_MAIN)` 定死宽度，再 `lv_obj_align_to(...)`；
  文字居中另用 `lv_obj_set_style_text_align(obj, LV_TEXT_ALIGN_CENTER, ...)`。
- **一句话**：布局是有时序的——先定尺寸，再定位置。

### 7.5 摄像头初始化失败：I2C0 尚未就绪

- **现象**：偶发 `cam_hal: SCCB init failed`。
- **根因**：`xiaozhi_cam_init()` 早于 `xiaozhi_sr_init()` 执行，而 SCCB 复用的 I2C0 是在后者里初始化的。
- **修复**：调整初始化顺序，并在 `xiaozhi_cam_init()` 里断言 I2C0 已就绪。

### 7.6 设备身份（uuid）未持久化，重启后像换了一台设备

- **现象**：串口同时出现「当前用的是新生成的 uuid」与「当前用的是上一次的 uuid」；激活上报的
  `Device-Id` 与 uuid 关系混乱，配网成功后 BLE 仍在广播。
- **根因**：身份标识应当**首次上电生成一次、写入 NVS，之后只读不写**；读取判据写错会走回"读不到就新建"，
  每次启动都换身份，服务端会把设备当新设备，绑定与记忆全丢。
- **修复**：读 NVS → 有则用，无则生成并落盘 → 再读回校验；BLE 配网完成后主动停止广播。

---

## 8. 已知限制 / 下一步

- [ ] SPI/I2S 的访问仍靠"初始化顺序 + 约定"保证，没有抽象成统一的总线管理层。
- [ ] 视觉链路依赖外部电脑跑 MCP，设备端尚未做本地推理（下一步：esp-dl 跑轻量检测）。
- [ ] 设备 IP 靠 DHCP，重连后会变；需要静态绑定或在工具里自动发现。
- [ ] 配网失败后的重试策略偏简单。

---

## 9. 我负责了什么

> 一句话：**除 xiaozhi 协议与云端服务外，设备端全部由我独立完成。**

- 硬件：选型、原理图核对、板级调试（示波器 / 万用表 / 逻辑分析仪）。
- 驱动：ES8311（I2S）、OV2640（DVP + JPEG 解码）、ST7789（SPI DMA）、按键。
- 系统：FreeRTOS 任务划分与优先级、双核绑定、内存分级调度。
- 应用：语音链路、WebSocket 协议对接、本地 HTTP 服务、LVGL 界面。
- 工程：上面 6 个故障的定位与修复、测试记录整理。

---

## 10. 许可与致谢

语音协议与云端服务沿用 [xiaozhi-esp32](https://github.com/78/xiaozhi-esp32) 开源实现（MIT）；
视觉工具基于 Model Context Protocol Python SDK（FastMCP）；
设备端驱动、摄像头链路、HTTP 服务与稳定性修复为本项目自有代码，见 [LICENSE](LICENSE)。
