"""vision_tool.analyze_image 的单元测试。

覆盖路径：
- 正常流程：拍照 → Base64 编码 → 调用 Qwen-VL → 返回描述文本
- 接口契约：ESP32 URL、超时时间、模型名、data URI、提示词、API Key 来源
- 边界：空图片、含全部字节值的二进制图片、模型返回空描述
- 错误与异常：ESP32 非 200、缺少 Key、空 Key、视觉接口失败、
  请求超时、连接失败、未知异常、响应结构异常
"""

import base64
import re

import pytest

import vision_tool

EXPECTED_URL = f"http://{vision_tool.ESP32_IP}/capture"
EXPECTED_MODEL = "qwen-vl-plus"


# ---------------------------------------------------------------------------
# 正常流程
# ---------------------------------------------------------------------------
def test_success_returns_vision_description(analyze, esp32, vision_api):
    """正常流程：返回视觉模型给出的一句话描述。"""
    esp32["content"] = b"fake-jpeg-bytes"
    vision_api["text"] = "A white cat is sleeping on a wooden table."

    result = analyze()

    assert result == "A white cat is sleeping on a wooden table."
    assert isinstance(result, str)


def test_success_calls_camera_then_vision_once(analyze, esp32, vision_api):
    """正常流程：摄像头与视觉模型各被调用一次。"""
    analyze()

    assert len(esp32["calls"]) == 1
    assert len(vision_api["calls"]) == 1


def test_api_key_is_read_from_environment(analyze, esp32, vision_api, monkeypatch):
    """API Key 应从环境变量 DASHSCOPE_API_KEY 读取并写入 dashscope。"""
    monkeypatch.setenv("DASHSCOPE_API_KEY", "sk-unit-test-key")

    analyze()

    assert vision_tool.dashscope.api_key == "sk-unit-test-key"


# ---------------------------------------------------------------------------
# 请求契约
# ---------------------------------------------------------------------------
def test_capture_request_uses_esp32_endpoint_and_timeout(analyze, esp32, vision_api):
    """摄像头请求必须指向 {ESP32_IP}/capture，且超时为 10 秒。"""
    analyze()

    assert esp32["calls"][0]["url"] == EXPECTED_URL
    assert esp32["calls"][0]["timeout"] == 10


def test_esp32_ip_is_a_valid_ipv4_address():
    """ESP32_IP 必须是可配置的合法 IPv4 字符串。"""
    assert isinstance(vision_tool.ESP32_IP, str)
    assert re.match(r"^\d{1,3}(\.\d{1,3}){3}$", vision_tool.ESP32_IP)


def test_vision_request_uses_qwen_vl_plus(analyze, esp32, vision_api):
    """视觉请求必须使用 qwen-vl-plus 模型。"""
    analyze()

    assert vision_api["calls"][0]["model"] == EXPECTED_MODEL


def test_vision_request_message_structure(analyze, esp32, vision_api):
    """视觉请求消息结构为 user 角色，content 含 image + text 两部分。"""
    analyze()

    messages = vision_api["calls"][0]["messages"]
    assert isinstance(messages, list) and len(messages) == 1
    assert messages[0]["role"] == "user"

    content = messages[0]["content"]
    assert "image" in content[0]
    assert isinstance(content[1]["text"], str)
    assert content[1]["text"].strip(), "提示词不应为空"


def test_image_is_forwarded_as_base64_data_uri(analyze, esp32, vision_api):
    """图片必须以 data:image/jpeg;base64, 形式传递，且可还原为原始字节。"""
    raw = bytes(range(256))  # 覆盖全部字节值，验证二进制安全
    esp32["content"] = raw

    analyze()

    image_part = vision_api["calls"][0]["messages"][0]["content"][0]["image"]
    prefix = "data:image/jpeg;base64,"
    assert image_part.startswith(prefix)
    assert base64.b64decode(image_part[len(prefix):]) == raw


# ---------------------------------------------------------------------------
# 边界场景
# ---------------------------------------------------------------------------
def test_empty_image_payload_is_still_forwarded(analyze, esp32, vision_api):
    """边界：摄像头返回 0 字节时仍继续调用视觉模型，不应崩溃。"""
    esp32["content"] = b""
    vision_api["text"] = "Nothing visible."

    result = analyze()

    image_part = vision_api["calls"][0]["messages"][0]["content"][0]["image"]
    assert image_part == "data:image/jpeg;base64,"
    assert result == "Nothing visible."


def test_empty_description_from_model_is_returned_as_is(analyze, esp32, vision_api):
    """边界：模型返回空字符串时原样返回。"""
    vision_api["text"] = ""

    assert analyze() == ""


# ---------------------------------------------------------------------------
# 错误与异常路径
# ---------------------------------------------------------------------------
def test_esp32_non_200_returns_error_and_skips_vision(analyze, esp32, vision_api):
    """ESP32 返回非 200：直接返回错误且不调用视觉模型。"""
    esp32["status_code"] = 500

    assert analyze() == "Failed to take photo: ESP32 returned an error."
    assert vision_api["calls"] == []


def test_esp32_404_returns_error(analyze, esp32, vision_api):
    """ESP32 返回 404（未找到 /capture）时同样返回拍照失败。"""
    esp32["status_code"] = 404

    assert analyze() == "Failed to take photo: ESP32 returned an error."


def test_missing_api_key_returns_system_error(analyze, esp32, vision_api, no_api_key):
    """缺少 DASHSCOPE_API_KEY：返回系统错误且不调用视觉模型。"""
    assert analyze() == "System error: Missing API Key."
    assert vision_api["calls"] == []


def test_blank_api_key_treated_as_missing(analyze, esp32, vision_api, monkeypatch):
    """边界：API Key 为空字符串应视作缺失。"""
    monkeypatch.setenv("DASHSCOPE_API_KEY", "")

    assert analyze() == "System error: Missing API Key."
    assert vision_api["calls"] == []


def test_vision_api_failure_returns_processing_failed(analyze, esp32, vision_api):
    """视觉模型返回非 200（如配额/鉴权失败）时返回处理失败。"""
    vision_api["status_code"] = 400
    vision_api["code"] = "InvalidApiKey"

    assert analyze() == "Vision model processing failed."


def test_camera_timeout_returns_timeout_message(analyze, esp32, vision_api):
    """摄像头请求超时：返回超时提示且不调用视觉模型。"""
    esp32["exc"] = vision_tool.requests.exceptions.Timeout()

    assert analyze() == "Timeout while waiting for camera."
    assert vision_api["calls"] == []


def test_camera_connection_error_returns_network_message(analyze, esp32, vision_api):
    """无法连接 ESP32：返回网络检查提示。"""
    esp32["exc"] = vision_tool.requests.exceptions.ConnectionError()

    assert analyze() == "Cannot connect to device. Check network."


def test_unexpected_exception_is_swallowed(analyze, esp32, vision_api):
    """摄像头请求抛出未知异常：被兜底捕获，不向调用方抛出。"""
    esp32["exc"] = RuntimeError("unexpected hardware failure")

    assert analyze() == "An exception occurred while processing image."


def test_vision_api_exception_is_swallowed(analyze, esp32, vision_api):
    """视觉接口自身抛异常：同样走兜底分支。"""
    vision_api["exc"] = RuntimeError("sdk crashed")

    assert analyze() == "An exception occurred while processing image."


def test_malformed_vision_response_is_handled(analyze, esp32, vision_api):
    """视觉响应结构异常（content 中缺少 text）时不崩溃，返回兜底信息。"""
    vision_api["content"] = [{"image": "data:image/jpeg;base64,xxx"}]

    assert analyze() == "An exception occurred while processing image."


# ---------------------------------------------------------------------------
# MCP 工具注册
# ---------------------------------------------------------------------------
def test_analyze_image_is_registered_as_mcp_tool():
    """analyze_image 应注册到 MCP server，便于小智云端发现。"""
    registry = getattr(vision_tool.mcp, "tools", None)
    if isinstance(registry, dict) and registry:
        assert "analyze_image" in registry
    else:
        pytest.skip("当前 FastMCP 实现不支持直接内省工具注册表")


def test_tool_has_non_empty_description(analyze):
    """工具必须有非空 docstring，否则 LLM 无法判断何时调用。"""
    assert analyze.__doc__ and analyze.__doc__.strip()
