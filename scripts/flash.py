"""Flash exported binary segments without erasing NVS. Requires esptool==4.5.1."""
import argparse
from pathlib import Path
import subprocess
import sys

parser = argparse.ArgumentParser(description="Flash Xlightbox to ESP32-C3 (disconnect external power/LED harness first)")
parser.add_argument("--port", required=True, help="Example: COM5")
parser.add_argument("--baud", default="460800")
args = parser.parse_args()
root = Path(__file__).resolve().parent
segments = [("0x0", "bootloader.bin"), ("0x8000", "partitions.bin"),
            ("0xe000", "boot_app0.bin"), ("0x10000", "firmware.bin")]
command = [sys.executable, "-m", "esptool", "--chip", "esp32c3", "--port", args.port,
           "--baud", args.baud, "--before", "default_reset", "--after", "hard_reset",
           "write_flash", "-z", "--flash_mode", "dio", "--flash_freq", "40m", "--flash_size", "4MB"]
for address, filename in segments:
    path = root / filename
    if not path.is_file():
        parser.error("Run the copy of flash.py inside dist/firmware, after packaging the firmware.")
    command += [address, str(path)]
subprocess.run(command, check=True)
