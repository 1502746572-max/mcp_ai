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

### 关键 menuconfig 项（这两个值改了才不再复位）

| 配置项 | 值 | 作用 |
| --- | --- | --- |
| `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL` | `16384` | ≤16KB 的分配强制落在内部 RAM，保证小对象不会掉进 PSRAM |
| `CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL` | `32768` | 预留 32KB 内部 RAM，专门给"DMA / 必须内部"的数据用 |

**为什么这两个值是关键**：PSRAM 的 DMA 弹跳缓冲（PSRAM→SRAM）、LVGL flush 缓冲、Wi-Fi 协议栈
全都在抢内部 SRAM。一旦内部连续块不够，`esp_lcd_panel_io_tx_color()` 入队就直接失败
（`queue color failed`），LVGL 收不到 `flush_ready` 会一直等，界面就此挂死，最终触发看门狗复位。
显式调大这两个值之后，复位问题消失。

另外 `Component config → ESP PSRAM` 里确认 **Support for external, SPI-connected RAM** 已勾选，
Camera 侧 **Enable PSRAM DMA mode by default** 也勾上。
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

> 按严重程度排列，每条：现象 → 定位 → 根因 → 修复。这一节比功能列表更能说明问题。

### 7.1 `spi transmit (queue) color failed` 刷屏、界面永久卡住

- **现象**：云端触发「分析图片」后，串口在收到 HTTP 拍照请求约 30ms 后开始爆发同一条错误，每 10ms 一次，
  持续到图片发完；屏幕停在一帧再也不刷新。
- **关键认知**：这**不是「SPI 发数据失败」，而是事务入队被拒**。`esp_lcd_panel_io_tx_color()`
  把颜色传输放进队列就返回，真正的发送由 DMA 在后台完成；返回 `ESP_ERR_INVALID_STATE` 说明队列满了。
- **定位**：对照时间线（拍照请求 → 30ms 后报错），锁定 `http.c` 的 `capture_handler` 在 HTTP 任务里
  直接调 `esp_lcd_panel_draw_bitmap` 推屏，绕过了 LVGL 的刷新队列，与 LVGL 自身的 flush 抢同一个 SPI；
  而 `trans_queue_depth = 1`，队列同一时刻只能挂一个事务。
- **根因**：多个任务并发访问共享外设（SPI）却没有串行化；队列深度只有 1、`max_transfer_sz` 偏小
  导致事务碎；Wi-Fi、摄像头同时占用内部 SRAM 时，PSRAM→SRAM 的 DMA 弹跳缓冲也可能分配失败。
- **修复**：
  1. **删除 HTTP 侧的手动推屏**，图像只交给 LVGL（`lv_image_set_src`，让 LVGL 自己刷）；
  2. 分块推屏：每次 16 行，与循环步进保持一致；
  3. 调大 `trans_queue_depth`，给 LVGL 留缓冲；
  4. 兜底：flush 回调里检查 `draw_bitmap` 返回值，失败时主动 `lv_display_flush_ready()`——
     丢一帧也比整个界面挂死好。
  5. **调整 SPIRAM 的两个 Kconfig 值**（`MALLOC_ALWAYSINTERNAL=16384`、`MALLOC_RESERVE_INTERNAL=32768`，见 §4）——
     保证 DMA 需要的内部内存始终有预留，这一条才是彻底解决复位的地方。

### 7.2 摄像头初始化失败 / 看门狗重启：I2C 新旧驱动冲突

- **现象**：`cam_hal: SCCB init failed`，偶发直接重启。
- **根因**：音频（ES8311）走的是**新版 I2C 驱动** `driver/i2c_master.h`（`i2c_new_master_bus`，占用 I2C_NUM_0）；
  而 ESP32-Camera 组件用的仍是**旧版** `driver/i2c.h`。摄像头配置写成 `sccb_i2c_port = 0` 且 SDA/SCL = -1，
  等于让摄像头驱动去接管一个已被新驱动初始化的端口——两套 API 不能在同一端口共存。
- **修复**：摄像头使用独立的 I2C 引脚与端口；或全局统一到同一种 I2C 驱动。不能靠"共用一根总线"省事。

### 7.3 HTTP 服务栈溢出导致 Panic

- **现象**：拍照请求偶发直接把系统打重启。
- **根因**：`httpd_config_t.stack_size = 3072`（3KB），而 `capture_handler` 里还要跑 JPEG 硬件解码，
  解码调用链吃栈，3KB 极易 Stack Overflow。
- **修复**：提高到 8192（`4096 * 2`）。

### 7.4 Opus 解码死循环：网络一卡就重启

- **现象**：弱网时卡死，看门狗触发复位。
- **根因**：`esp_opus_dec_decode()` 失败时 `consumed` 返回 0，而循环靠 `len -= consumed` 推进，
  `len` 不变 → 死循环。
- **修复**：`if (consumed == 0) break;`，失败帧直接丢弃而不是原地重试。
- **同族问题**：还有一次解码器收到根本不是 Opus 的数据（`input buffer length (340)` 与
  `xiaozhi_sr: sr输出数据的大小:1024` 同时出现），根因是唤醒链路的 PCM 被误送进解码器。
  结论一样——**解码器必须假设输入可能是垃圾**。

### 7.5 TLS 握手阶段 OOM

- **现象**：建立 WSS 连接时偶发 Panic / heap 分配失败。
- **定位**：周期性打印 `esp_get_free_heap_size()` 与
  `heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)`，发现空闲总量有余、但**最大连续块**不够。
- **根因**：碎片化，不是总量不足；TLS 握手要的恰恰是一大块连续内部 RAM。
- **修复**：音频收发缓冲、摄像头帧缓冲迁到 PSRAM；内部 SRAM 留给协议栈与实时任务；
  裁剪 mbedTLS 配置关闭用不到的密码套件与特性，压低握手峰值。
- **代价**：PSRAM 更慢，所以只迁"大而整"的缓冲区，音频 DMA 缓冲仍留在内部 RAM。

### 7.6 拍照时界面冻结 1 秒 + 花屏撕裂

- **现象**：一拍照屏幕就不动了；偶尔整屏花掉。
- **根因**（三个叠在一起）：
  1. `capture_handler` 持有 `lvgl_port_lock(1000)` 还在里面 `vTaskDelay`，把 LVGL 任务锁死约 1 秒；
  2. 推屏循环写的是 `y += 10` 却每次画 16 行，行与行重叠，画面撕裂；
  3. 摄像头任务在 `buffer[0]` / `buffer[1]` 之间乒乓写，HTTP 固定读 `buffer[0]`，没有互斥锁 → 读写撞车。
- **修复**：HTTP 不再直接碰屏幕（交给 LVGL）；步进与块大小统一为 16；给摄像头缓冲加互斥锁，
  并**统一锁顺序（先 cam_buf 再 LVGL 锁）避免死锁**；快速方案是拍照前先暂停预览。

### 7.7 内存泄漏：激活流程里的两处

- `cJSON_PrintUnformatted()` 返回的字符串用完没有 `free`；
- `esp_http_client` 用完没有 `esp_http_client_cleanup()`。
- 两处都是"跑一会儿没事、跑久了必死"的典型，长时间稳定性测试才暴露。

### 7.8 回声与自打断：用状态机做成"半双工"

- **现象**（不做处理时）：扬声器播报时麦克风把自己的声音收进去，VAD 被自激，设备不停把"自己说的话"
  又传回服务器，出现自问自答、互相抢话。
- **为什么不用 AEC**：`afe_config->aec_init = false`——板子上没有回环参考通道，硬开 AEC 反而会出问题。
- **实际方案（状态机 + 发送门槛）**：
  1. 服务端 TTS 的 `state: "start"` 到达时把状态切到 `SPEAKING`，`state: "stop"` 回到 `IDLE`；
  2. `ws_send_audio_task` 只有在 `LISTENING` 状态才把编码后的音频发出去——
     **`SPEAKING` 期间产生的音频数据直接丢弃**，自己说的话永远回不到服务器；
  3. `vad_changed_cb` 在 `SPEAKING` 时不发 `stop_listen`，避免自激噪声去打断服务端状态机；
  4. `wake_cb`：`IDLE` 时收到唤醒词才建连；**`SPEAKING` 时收到唤醒词就发 `abort`**——
     播报中唯一合法的打断方式就是唤醒词。
- **代价**：本质是半双工的取舍。播报期间说别的不会被打断（除唤醒词），体验不如真正的全双工；
  换来的是不自激、不回声、服务端状态干净。
- **后续**：若硬件加上回环参考，可以开 `aec_init = true` 做成真全双工。
### 7.9 其余两个坑（细节见代码注释）

- **RGB 屏接口用在 SPI 屏上**：LVGL 适配层误调 `lvgl_port_add_disp_rgb()`，该函数死等不存在的 VSYNC，
  卡死 CPU0 → 喂不了狗 → 5 秒复位。改用 SPI 路径并打通 `esp_lcd_panel_io_handle_t` 后解决。
- **LVGL 先对齐后设宽度**：对齐基于对象当前尺寸计算，宽度还是默认值时对齐会失效。必须**先定宽、再对齐**。

---

## 8. 已知限制 / 下一步

- [ ] 回声目前靠状态机做半双工规避（见 7.8），未启用硬件 AEC；加回环参考后可升级为全双工。
- [ ] SPI/I2S 的访问仍靠"初始化顺序 + 约定"保证，没有抽象成统一的总线管理层。
- [ ] 视觉链路依赖外部电脑跑 MCP，设备端尚未做本地推理（下一步：esp-dl 跑轻量检测）。
- [ ] 设备 IP 靠 DHCP，重连后会变；需要静态绑定或在工具里自动发现。
- [ ] 配网失败后的重试策略偏简单。
- [ ] LVGL 的 flush 缓冲仍在 PSRAM（`buff_spiram = true`），每次 flush 都要 PSRAM→SRAM 弹跳；
      内部 SRAM 有余量时可改到内部 DMA 内存，减少一次拷贝。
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
