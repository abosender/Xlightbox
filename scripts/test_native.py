"""Execute the same model and JSON validator used in firmware on the host.
Prerequisites: pio run (fetches ArduinoJson), pip install ziglang==0.13.0
"""
from pathlib import Path
import subprocess
import sys
import ziglang

root = Path(__file__).resolve().parents[1]
compiler = Path(ziglang.__file__).parent / ("zig.exe" if sys.platform == "win32" else "zig")
library = root / ".pio/libdeps/xlightbox/ArduinoJson/src"
if not library.exists():
    raise SystemExit("Run pio run first to install ArduinoJson")
output = root / "test-results"
output.mkdir(exist_ok=True)
binary = output / ("test-light.exe" if sys.platform == "win32" else "test-light")
subprocess.run([str(compiler), "c++", "-std=c++11", "-Wall", "-Wextra", "-O0",
                "-I", str(root / "include"), "-I", str(library),
                str(root / "tests/test_light.cpp"), "-o", str(binary)], check=True)
subprocess.run([str(binary)], check=True)
