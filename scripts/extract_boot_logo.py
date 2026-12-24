import pathlib
import zipfile

root = pathlib.Path(__file__).resolve().parent.parent
target = root / "image" / "system" / "media"
target.mkdir(parents=True, exist_ok=True)
with zipfile.ZipFile(root / "image" / "system" / "framework" / "framework-res.apk") as resources:
    for name in ("android-logo-mask.png", "android-logo-shine.png"):
        (target / name).write_bytes(resources.read("assets/images/" + name))
