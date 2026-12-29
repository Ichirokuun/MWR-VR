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
# Release v310.9.16; nvsdk_ngx_helpers_d3d.h needs at least v310.9.1.
SOURCE = "https://raw.githubusercontent.com/NVIDIA/DLSS/9981c6350dc58c0ce21f024fd65e31e851c31689/"
# Path in the SDK, folder in the target, Git blob ID of the content.
FILES = [
    ("include/nvsdk_ngx.h", "include", "ae6b49174049eed69cc377b2fffd3c901651f764"),
    ("include/nvsdk_ngx_defs.h", "include", "807fa2475e90214f6846b9b4840be92e7bd66b5b"),
    ("include/nvsdk_ngx_defs_dlssd.h", "include", "8b73e3f347fab4f315443869ad57eeeb61168d7f"),
    ("include/nvsdk_ngx_defs_dlssg.h", "include", "367a3a05c952e6de062797490979fd4616de83e2"),
    ("include/nvsdk_ngx_defs_vk.h", "include", "f02503e1ce90e5320053ca10883883ae71100136"),
    ("include/nvsdk_ngx_helpers.h", "include", "e6a0f2581e1586240821afa7523a65a75654e847"),
    ("include/nvsdk_ngx_helpers_cuda.h", "include", "251ba9d5fcf0800bbc3fbb5e8870c61739c6d98a"),
    ("include/nvsdk_ngx_helpers_d3d.h", "include", "664f99d95d3f8375304dc558ec601a66635ade7b"),
    ("include/nvsdk_ngx_helpers_dlssd.h", "include", "479c949ade46e1fcbef05f5e49ba8f5e6b359a03"),
    ("include/nvsdk_ngx_helpers_dlssd_cuda.h", "include", "cebba04f16e581bafe3d94d46b865f9b55e37147"),
    ("include/nvsdk_ngx_helpers_dlssd_d3d.h", "include", "4e9c30f036be43bfe51c91e8a5d6a24bc218bfeb"),
    ("include/nvsdk_ngx_helpers_dlssd_vk.h", "include", "2fda1bbb62ba1b5b60010cf3949cef6fad61d2a2"),
    ("include/nvsdk_ngx_helpers_dlssg.h", "include", "45d7815ae1c0b79aa2fff88d543e6c5e22ebb8cf"),
    ("include/nvsdk_ngx_helpers_dlssg_d3d.h", "include", "351245357a197aefb8c16189703ccc7656ded261"),
    ("include/nvsdk_ngx_helpers_dlssg_vk.h", "include", "9db4ff7de4209495adceb56ab1c759d868200418"),
    ("include/nvsdk_ngx_helpers_vk.h", "include", "664ac5302ea62cb57cd03a3779cbe2fc0a418397"),
    ("include/nvsdk_ngx_loader.h", "include", "13756a449673327b08dfc9e6715937636de4ca48"),
    ("include/nvsdk_ngx_params.h", "include", "014d9f4adec600ea3677947b7f98258da9f9c7fc"),
    ("include/nvsdk_ngx_params_dlssd.h", "include", "6950ed305ba4d2eba1a2eab3c6463fec9ce10e6d"),
    ("include/nvsdk_ngx_params_dlssg.h", "include", "69c6715e28456380a92e658a482d243f6c96b43e"),
    ("include/nvsdk_ngx_standalone_common.h", "include", "e765305ff16f92714269410a76c2bac3ffdb76f8"),
    ("include/nvsdk_ngx_standalone_cuda.h", "include", "98c248bbac9ec263564ae5fe7735db4a6afac1c5"),
    ("include/nvsdk_ngx_vk.h", "include", "70d895409132b68eff0d6027fb1ea2552d8c749b"),
    ("lib/Windows_x86_64/rel/nvngx_dlss.dll", "bin", "23c4672e4a31ef303e8f98ff4f0d146bd1718ccf"),
    ("lib/Windows_x86_64/x64/nvsdk_ngx_s.lib", "lib", "dc416cf7c8c863dd2b3f0edc5f701fcd85c3f4f9"),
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
