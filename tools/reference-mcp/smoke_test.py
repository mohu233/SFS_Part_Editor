"""Exercise the MCP stdio client and Qt pipe using a synthetic reference in Qt."""

import argparse
import base64
import json
from pathlib import Path
import struct
import sys

import anyio
from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client


def check(result):
    if result.isError:
        raise RuntimeError(next((c.text for c in result.content if c.type == "text"), "Tool failed"))
    return result


async def smoke(session: Path | None):
    args = [str(Path(__file__).resolve().with_name("bridge.py"))]
    if session is not None:
        args.extend(["--session", str(session.resolve())])
    params = StdioServerParameters(command=sys.executable, args=args)
    async with stdio_client(params) as (reader, writer), ClientSession(reader, writer) as client:
        await client.initialize()
        tools = (await client.list_tools()).tools
        assert {t.name for t in tools} == {"sfs_get_reference", "sfs_preview_placement"}
        assert all(t.inputSchema.get("additionalProperties") is False for t in tools)
        invalid = await client.call_tool("sfs_get_reference", {"path": "unauthorized.png"})
        assert invalid.isError

        ref = check(await client.call_tool("sfs_get_reference", {}))
        assert len(ref.content) == 2
        meta, image = ref.content
        assert meta.type == "text" and image.type == "image" and image.mimeType == "image/png"
        info = json.loads(meta.text)
        assert set(info) == {"scope", "width_px", "height_px", "width_m", "height_m", "rotation_deg"}
        png = base64.b64decode(image.data, validate=True)
        assert png.startswith(b"\x89PNG\r\n\x1a\n")
        assert struct.unpack(">II", png[16:24]) == (info["width_px"], info["height_px"])
        print(f"PASS reference PNG {info['width_px']}x{info['height_px']}")

        tank = dict(kind="tank", left=.4, top=.3, right=.6, bottom=.8, name="测试油箱")
        nose = dict(kind="fairing", left=.4, top=.1, right=.6, bottom=.3, top_ratio=.5)
        tool = "sfs_preview_placement"
        payload = {"scope": info["scope"], "parts": [tank, nose]}
        for invalid in (
            payload | {"apply": True},
            payload | {"parts": []},
            payload | {"parts": [tank] * 11},
            payload | {"parts": [tank | {"left": .6}]},
            payload | {"parts": [tank | {"left": False}]},
            payload | {"parts": [tank | {"name": None}]},
            payload | {"parts": [tank | {"file": "test.png"}]},
            payload | {"parts": [nose | {"kind": "panel"}]},
        ):
            result = await client.call_tool(tool, invalid)
            assert result.isError, "Invalid arguments were accepted"
        print("PASS rejected invalid inputs")
        result = check(await client.call_tool(tool, payload))
        assert result.structuredContent == {"status": "preview_only", "count": 2}
        print("PASS preview_only count=2 (no apply or save)")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--session", type=Path)
    anyio.run(smoke, parser.parse_args().session)
