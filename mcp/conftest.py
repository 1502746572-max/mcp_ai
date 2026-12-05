"""pytest 测试脚手架：为 vision_tool 提供零外部依赖的运行环境。

被测模块 `vision_tool.py` 在导入时会：
1. 调用 `sys.stdout/stderr.reconfigure()` 做 Windows 编码修复；
2. `import requests / dashscope / mcp.server.fastmcp`（均为外部依赖）。

本文件保证这两点在“依赖缺失”或“stdout 被 pytest 捕获”的情况下依然成立，
使单元测试无需真实网络、ESP32 摄像头和阿里云密钥即可运行。
被测源码不会被修改。
"""

import importlib
import io
import sys
import types
from pathlib import Path

import pytest

PROJECT_ROOT = Path(__file__).resolve().parent
if str(PROJECT_ROOT) not in sys.path:
    sys.path.insert(0, str(PROJECT_ROOT))


# ---------------------------------------------------------------------------
# 1. 依赖桩（仅在真实依赖不可用时安装）
# ---------------------------------------------------------------------------
class _StubFastMCP:
    """FastMCP 的最小替身：注册工具时保留原始函数对象，便于直接调用测试。"""

    def __init__(self, name=None, **kwargs):
        self.name = name
        self.tools = {}

    def tool(self, *args, **kwargs):
        def decorator(fn):
            self.tools[fn.__name__] = fn
            return fn

        return decorator

    def run(self, *args, **kwargs):
        return None


class _StubMultiModalConversation:
    @staticmethod
    def call(*args, **kwargs):
        raise AssertionError("dashscope 未打桩：用例请请求 vision_api fixture")


def _install_stub_requests():
    mod = types.ModuleType("requests")
    exceptions = types.ModuleType("requests.exceptions")

    class Timeout(Exception):
        pass

    class ConnectionError(Exception):
        pass

    exceptions.Timeout = Timeout
    exceptions.ConnectionError = ConnectionError

    def get(*args, **kwargs):
        raise AssertionError("requests 未打桩：用例请请求 esp32 fixture")

    mod.exceptions = exceptions
    mod.get = get
    sys.modules["requests"] = mod
    sys.modules["requests.exceptions"] = exceptions


def _install_stub_dashscope():
    mod = types.ModuleType("dashscope")
    mod.api_key = None
    mod.MultiModalConversation = _StubMultiModalConversation
    sys.modules["dashscope"] = mod


def _install_stub_mcp():
    mcp_mod = types.ModuleType("mcp")
    server_mod = types.ModuleType("mcp.server")
    fastmcp_mod = types.ModuleType("mcp.server.fastmcp")
    fastmcp_mod.FastMCP = _StubFastMCP
    server_mod.fastmcp = fastmcp_mod
    mcp_mod.server = server_mod
    sys.modules["mcp"] = mcp_mod
    sys.modules["mcp.server"] = server_mod
    sys.modules["mcp.server.fastmcp"] = fastmcp_mod


for _dep, _installer in (
    ("requests", _install_stub_requests),
    ("dashscope", _install_stub_dashscope),
    ("mcp.server.fastmcp", _install_stub_mcp),
):
    try:
        importlib.import_module(_dep)
    except Exception:
        _installer()


# ---------------------------------------------------------------------------
# 2. 保证 stdout/stderr 可 reconfigure（pytest 捕获场景下的兜底）
# ---------------------------------------------------------------------------
def _ensure_reconfigurable_streams():
    for name in ("stdout", "stderr"):
        stream = getattr(sys, name, None)
        if stream is not None and not hasattr(stream, "reconfigure"):
            setattr(
                sys,
                name,
                io.TextIOWrapper(io.BytesIO(), encoding="utf-8", write_through=True),
            )


_ensure_reconfigurable_streams()

# 供测试模块直接使用：from conftest import vision_tool 或 import vision_tool
vision_tool = importlib.import_module("vision_tool")


# ---------------------------------------------------------------------------
# 3. 公共 fixture
# ---------------------------------------------------------------------------
DEFAULT_API_KEY = "test-dashscope-key"


@pytest.fixture(autouse=True)
def _default_api_key(monkeypatch):
    """默认提供合法 API Key；需要缺失场景的用例再请求 no_api_key。"""
    monkeypatch.setenv("DASHSCOPE_API_KEY", DEFAULT_API_KEY)


@pytest.fixture
def no_api_key(monkeypatch):
    """模拟环境变量中完全没有 DASHSCOPE_API_KEY。"""
    monkeypatch.delenv("DASHSCOPE_API_KEY", raising=False)


@pytest.fixture
def analyze():
    """返回未包装的 analyze_image 可调用对象（兼容真实 FastMCP 的装饰器包装）。"""
    fn = vision_tool.analyze_image
    fn = getattr(fn, "fn", fn)           # fastmcp FunctionTool
    fn = getattr(fn, "__wrapped__", fn)  # functools.wraps 包装
    return fn


@pytest.fixture
def esp32(monkeypatch):
    """替换 requests.get，模拟 ESP32 摄像头接口。

    返回可变的 state 字典，用例可在调用前调整：
    - status_code：HTTP 状态码
    - content：图片字节
    - exc：需要抛出的异常实例
    调用后 state["calls"] 记录每次请求参数。
    """
    state = {
        "calls": [],
        "status_code": 200,
        "content": b"fake-jpeg-bytes",
        "exc": None,
    }

    def _get(url, timeout=None, **kwargs):
        state["calls"].append({"url": url, "timeout": timeout})
        if state["exc"] is not None:
            raise state["exc"]
        return types.SimpleNamespace(
            status_code=state["status_code"], content=state["content"]
        )

    monkeypatch.setattr(vision_tool.requests, "get", _get)
    return state


@pytest.fixture
def vision_api(monkeypatch):
    """替换 dashscope.MultiModalConversation.call，模拟阿里云 Qwen-VL。

    返回可变的 state 字典，用例可在调用前调整：
    - status_code / code：响应状态
    - text：模型返回的描述文本
    - content：自定义 message.content（用于异常结构场景）
    - exc：需要抛出的异常实例
    调用后 state["calls"] 记录每次请求参数。
    """
    state = {
        "calls": [],
        "status_code": 200,
        "code": None,
        "text": "A white cat is sleeping on a wooden table.",
        "content": None,
        "exc": None,
    }

    def _build_result():
        message = types.SimpleNamespace(
            content=state["content"]
            if state["content"] is not None
            else [{"text": state["text"]}]
        )
        choice = types.SimpleNamespace(message=message)
        output = types.SimpleNamespace(choices=[choice])
        return types.SimpleNamespace(
            status_code=state["status_code"], output=output, code=state["code"]
        )

    def _call(model=None, messages=None, **kwargs):
        state["calls"].append({"model": model, "messages": messages, "kwargs": kwargs})
        if state["exc"] is not None:
            raise state["exc"]
        return _build_result()

    monkeypatch.setattr(vision_tool.dashscope.MultiModalConversation, "call", _call)
    return state
