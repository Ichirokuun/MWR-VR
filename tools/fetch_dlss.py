"""Download the parts of the NVIDIA DLSS SDK that the client build uses.

Usage: python tools/fetch_dlss.py [target folder]
Target: ../ext/dlss beside the repository, where premake5.lua expects it. Files
that are already correct stay. See licenses/NVIDIA-DLSS.txt for the terms.
"""
from __future__ import annotations

import hashlib
from pathlib import Path
import sys
import time
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
# Release v310.7.0.
SOURCE = "https://raw.githubusercontent.com/NVIDIA/DLSS/a291cc7d2cc642a51566f3dfd5376f635cd1b284/"
# Path in the SDK, folder in the target, Git blob ID of the content.
FILES = [
    ("include/nvsdk_ngx.h", "include", "97c87dc41a59a91d79702a95cbfb2691d3a7da2f"),
    ("include/nvsdk_ngx_defs.h", "include", "807fa2475e90214f6846b9b4840be92e7bd66b5b"),
    ("include/nvsdk_ngx_defs_dlssd.h", "include", "989e315623f70bf8f503e9b23d3043ee5dff8a66"),
    ("include/nvsdk_ngx_defs_dlssg.h", "include", "8b2eeae0f3065aa94012bd3816d4ae85a05cd0cd"),
    ("include/nvsdk_ngx_defs_vk.h", "include", "f02503e1ce90e5320053ca10883883ae71100136"),
    ("include/nvsdk_ngx_helpers.h", "include", "039c0799e94d037d57b84cb772db7f857b625bfc"),
    ("include/nvsdk_ngx_helpers_dlssd.h", "include", "4e9c30f036be43bfe51c91e8a5d6a24bc218bfeb"),
    ("include/nvsdk_ngx_helpers_dlssd_cuda.h", "include", "cebba04f16e581bafe3d94d46b865f9b55e37147"),
    ("include/nvsdk_ngx_helpers_dlssd_vk.h", "include", "2fda1bbb62ba1b5b60010cf3949cef6fad61d2a2"),
    ("include/nvsdk_ngx_helpers_dlssg.h", "include", "354314d9d4b3aaec1fe1ac6cd56663f3968500db"),
    ("include/nvsdk_ngx_helpers_dlssg_vk.h", "include", "6aff83b8ac6a37c8fec71c61935a12f285036bf4"),
    ("include/nvsdk_ngx_helpers_vk.h", "include", "664ac5302ea62cb57cd03a3779cbe2fc0a418397"),
    ("include/nvsdk_ngx_params.h", "include", "014d9f4adec600ea3677947b7f98258da9f9c7fc"),
    ("include/nvsdk_ngx_params_dlssd.h", "include", "6950ed305ba4d2eba1a2eab3c6463fec9ce10e6d"),
    ("include/nvsdk_ngx_params_dlssg.h", "include", "69c6715e28456380a92e658a482d243f6c96b43e"),
    ("include/nvsdk_ngx_vk.h", "include", "70d895409132b68eff0d6027fb1ea2552d8c749b"),
    ("lib/Windows_x86_64/rel/nvngx_dlss.dll", "bin", "dc5f2058fe755d10765514b7a4a33b45e0702992"),
    ("lib/Windows_x86_64/x64/nvsdk_ngx_s.lib", "lib", "3a6fe22cddaf8e0b961d0b2e48b3596db80b0632"),
]


def blob_id(data: bytes) -> str:
    return hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest()


def download(path: str, expected: str) -> bytes:
    for attempt in range(4):
        if attempt:
            time.sleep(2 ** attempt)
        try:
            with urllib.request.urlopen(SOURCE + path, timeout=120) as response:
                data = response.read()
            if blob_id(data) == expected:
                return data
            problem = "unexpected content"
        except OSError as error:
            problem = str(error)
        print(f"{path}: {problem}", file=sys.stderr)
    raise SystemExit(f"could not download {path}")


def main() -> None:
    target = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT.parent / "ext/dlss"
    for path, folder, expected in FILES:
        output = target / folder / Path(path).name
        if output.is_file() and blob_id(output.read_bytes()) == expected:
            continue
        data = download(path, expected)
        output.parent.mkdir(parents=True, exist_ok=True)
        output.write_bytes(data)
        print(f"{output} ({len(data)} bytes)")


if __name__ == "__main__":
    main()
