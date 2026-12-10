"""Archive public source deliverables, excluding local credentials and generated files."""
from pathlib import Path
import zipfile

root = Path(__file__).resolve().parents[1]
output = root / "dist/Xlightbox-source.zip"
output.parent.mkdir(exist_ok=True)
paths = [root / "README.md", root / "platformio.ini", root / ".gitignore", root / ".gitattributes"]
for folder in ("src", "include", "web", "hardware", "docs", "scripts", "tests", "examples"):
    paths += [p for p in (root / folder).rglob("*")
              if p.is_file() and "__pycache__" not in p.parts
              and p.relative_to(root).as_posix() not in ("include/secrets.h", "include/web_page.h")]
with zipfile.ZipFile(output, "w", zipfile.ZIP_DEFLATED) as archive:
    for path in paths:
        archive.write(path, Path("Xlightbox") / path.relative_to(root))
print(f"Created {output.name}: {len(paths)} files")
