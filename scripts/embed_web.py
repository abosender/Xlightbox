"""PlatformIO pre-build hook: embed the offline page into flash (no FS upload)."""
from pathlib import Path

Import("env")
root = Path(env.subst("$PROJECT_DIR"))
html = (root / "web/index.html").read_text(encoding="utf-8")
assert ')XLIGHTBOX"' not in html
output = '#pragma once\n#include <Arduino.h>\nstatic const char kIndexHtml[] PROGMEM = R"XLIGHTBOX(' + html + ')XLIGHTBOX";\n'
target = root / "include/web_page.h"
if not target.exists() or target.read_text(encoding="utf-8") != output:
    target.write_text(output, encoding="utf-8")
