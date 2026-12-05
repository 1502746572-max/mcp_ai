import os
import sys
import requests
import base64
import dashscope
from mcp.server.fastmcp import FastMCP

# 强制使用 utf-8
sys.stdout.reconfigure(encoding='utf-8')
sys.stderr.reconfigure(encoding='utf-8')

mcp = FastMCP("VisionTool")

# ⚠️ 这里必须填你 ESP32 串口打印的真实 IP
ESP32_IP = "172.20.10.11" 

def log(msg):
    sys.stderr.write(f"\n{msg}\n")
    sys.stderr.flush()

@mcp.tool()
def analyze_image() -> str:
    log("[Cloud] 收到小智指令！正在向 ESP32 获取图片...")
    
    # 1. 从 ESP32 请求图片
    try:
        esp32_url = f"http://{ESP32_IP}/capture"
        response = requests.get(esp32_url, timeout=15)
        
        if response.status_code != 200:
            log(f"[Error] ESP32 HTTP 请求失败，状态码: {response.status_code}")
            return "无法连接设备摄像头。"
            
        img_data = response.content
        log(f"[Camera] 成功从 ESP32 获取数据，大小: {len(img_data)} 字节")

        save_filename = "esp32_capture.jpg"
        with open(save_filename, "wb") as f:
            f.write(img_data)
        log(f"[Debug] ✅ 图片已保存到本地：{save_filename}，快去 VS Code 左侧看看！")
        
    except Exception as e:
        log(f"[Error] 连接 ESP32 失败: {str(e)}")
        return "无法连接设备摄像头。"

    # 2. 判断图片格式并转 Base64
    # ESP32 烧录的是 png，所以判断一下文件头
    mime_type = "image/png" if img_data.startswith(b'\x89PNG') else "image/jpeg"
    img_b64 = base64.b64encode(img_data).decode('utf-8')
    
    # 3. 发送给阿里云
    log(f"[Vision] 正在发送 {mime_type} 图片给阿里云 Qwen-VL...")
    dashscope.api_key = os.environ.get("DASHSCOPE_API_KEY")
    
    if not dashscope.api_key:
        log("[Error] 没配置 DASHSCOPE_API_KEY 环境变量！")
        return "电脑端没配置阿里云 API Key。"

    messages = [
        {"role": "user", "content": [
            {"image": f"data:{mime_type};base64,{img_b64}"},
            {"text": "请用一句简短的话告诉我这张图片里有什么。"}
        ]}
    ]
    
    try:
        result = dashscope.MultiModalConversation.call(model="qwen3-vl-plus", messages=messages)
        if result.status_code == 200:
            text = result.output.choices[0].message.content[0]["text"]
            log(f"[Vision] 阿里云识别成功: {text}")
            return text
        else:
            log(f"[Error] 阿里云报错: {result.code} - {result.message}")
            return f"阿里云识别出错了: {result.code}"
    except Exception as e:
        log(f"[Error] 发生异常: {str(e)}")
        return "视觉模型内部异常。"

if __name__ == "__main__":
    log("[System] 启动 Vision MCP Server...")
    mcp.run()