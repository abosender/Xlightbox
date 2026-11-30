"""PlatformIO post action exporting reproducible flash segments and checksums."""
from pathlib import Path
import hashlib
import shutil
import zipfile

Import("env")


def package(source, target, env):
    root = Path(env.subst("$PROJECT_DIR"))
    build = Path(env.subst("$BUILD_DIR"))
    framework = Path(env.PioPlatform().get_package_dir("framework-arduinoespressif32"))
    output = root / "dist/firmware"
    output.mkdir(parents=True, exist_ok=True)
    for name in ("bootloader.bin", "partitions.bin", "firmware.bin"):
        shutil.copy2(build / name, output / name)
    shutil.copy2(framework / "tools/partitions/boot_app0.bin", output / "boot_app0.bin")
    shutil.copy2(root / "scripts/flash.py", output / "flash.py")
    shutil.copy2(root / "docs/flashing.md", output / "README.md")
    names = ("bootloader.bin", "partitions.bin", "boot_app0.bin", "firmware.bin")
    (output / "SHA256SUMS.txt").write_text("".join(
        hashlib.sha256((output / name).read_bytes()).hexdigest() + "  " + name + "\n" for name in names), encoding="ascii")
    with zipfile.ZipFile(root / "dist/Xlightbox-firmware.zip", "w", zipfile.ZIP_DEFLATED) as archive:
        for path in output.iterdir():
            if path.is_file():
                archive.write(path, path.name)
    print("Packaged dist/Xlightbox-firmware.zip (contains configured Wi-Fi credentials)")


env.AddPostAction("$BUILD_DIR/${PROGNAME}.bin", package)
