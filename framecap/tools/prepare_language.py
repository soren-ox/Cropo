"""Prepare offline English to Chinese translation and extra OCR data for Windows x64."""
import argparse
import hashlib
import shutil
import subprocess
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CACHE = ROOT / "work" / "translation-cache"
WHEELS = {
    "ctranslate2-4.6.0": "511cdf810a5bf6a2cec735799e5cd47966e63f8f7688fdee1b97fed621abda00",
    "sentencepiece-0.2.1": "4cdc7c36234fda305e85c32949c5211faaf8dd886096c7cea289ddc12a2d02de",
    "numpy-2.2.6": "c1f9540be57940698ed329904db803cf7a402f3fc200bfe599334c9bd84a40b2",
    "pyyaml-6.0.3": "5fcd34e47f6e0b794d17de1b4ff496c00986e1c83f7ab2fb8fcfe9616ff7477b",
}
WHEEL_PATHS = {
    "ctranslate2": "ec/4c/0ecd260233290bee4b2facec4d8e755e57d8781d68f276e1248433993c9f",
    "sentencepiece": "2d/81/92df5673c067148c2545b1bfe49adfd775bcc3a169a047f5a0e6575ddaca",
    "numpy": "36/fa/8c9210162ca1b88529ab76b41ba02d433fd54fecaf6feb70ef9f124683f1",
    "pyyaml": "86/bf/899e81e4cce32febab4fb42bb97dcdf66bc135272882d1987881a4b519e9",
}
MODELS = {
    "en_zh": "433e7c4f034d87fbe2353161e05f18646d7999452f801a4e1f0378522b9850ab",
}
OCR = {
    "eng": "7d4322bd2a7749724879683fc3912cb542f19906c83bcc1a52132556427170b2",
    "jpn": "1f5de9236d2e85f5fdf4b3c500f2d4926f8d9449f28f5394472d9e8d83b91b4d",
    "kor": "6b85e11d9bbf07863b97b3523b1b112844c43e713df8b66418a081fd1060b3b2",
}


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def fetch(name, url, expected):
    archive = CACHE / name
    if archive.is_file() and digest(archive) == expected:
        return archive
    print("Downloading", name, flush=True)
    with tempfile.TemporaryDirectory(dir=CACHE) as tmp:
        part = Path(tmp) / name
        subprocess.run(["curl.exe", "-fsSL", "--proto", "=https", "--retry", "2",
                        "--max-time", "300", "-o", str(part), url], check=True)
        if digest(part) != expected:
            raise ValueError("Unexpected SHA-256 for " + name)
        part.replace(archive)
    return archive


def prepare(dest):
    CACHE.mkdir(exist_ok=True, parents=True)
    dest.mkdir(exist_ok=True, parents=True)
    py = "python-3.12.10-embed-amd64.zip"
    runtime = fetch(py, "https://www.python.org/ftp/python/3.12.10/" + py,
                    "4acbed6dd1c744b0376e3b1cf57ce906f9dc9e95e68824584c8099a63025a3c3")
    with zipfile.ZipFile(runtime) as z:
        z.extractall(dest)
    name = "setuptools-78.1.1-py3-none-any.whl"
    wheel = fetch(name, "https://files.pythonhosted.org/packages/90/99/"
                  "158ad0609729111163fc1f674a5a42f2605371a4cf036d0441070e2f7455/" + name,
                  "c3a9c4211ff4c309edb8b8c4f1cbfa7ae324c4ba9f91ff254e3d305b9fd54561")
    with zipfile.ZipFile(wheel) as z:
        z.extractall(dest)
    # Python's isolated ._pth includes the executable directory, never system site-packages.
    for package, sha in WHEELS.items():
        name = package + "-cp312-cp312-win_amd64.whl"
        url = f"https://files.pythonhosted.org/packages/{WHEEL_PATHS[package.split('-')[0]]}/{name}"
        wheel = fetch(name, url, sha)
        with zipfile.ZipFile(wheel) as z:
            z.extractall(dest)
    for pair, sha in MODELS.items():
        base = "translate-" + pair + "-1_9"
        archive = fetch(base + ".argosmodel", f"https://argos-net.com/v1/{base}.argosmodel", sha)
        with zipfile.ZipFile(archive) as z:
            for item in ("metadata.json", "README.md", "sentencepiece.model", "model/config.json",
                         "model/shared_vocabulary.json", "model/model.bin"):
                target = dest / pair / item
                target.parent.mkdir(exist_ok=True, parents=True)
                with z.open(f"{base}/{item}") as src, target.open("wb") as out:
                    shutil.copyfileobj(src, out)
    data = dest / "tessdata"
    data.mkdir(exist_ok=True)
    for lang, sha in OCR.items():
        name = lang + ".traineddata"
        f = fetch(name, "https://raw.githubusercontent.com/tesseract-ocr/tessdata_fast/4.1.0/" + name, sha)
        shutil.copyfile(f, data / name)
    subprocess.run([str(dest / "python.exe"), "-IB", "-c",
                    "import ctranslate2, sentencepiece; print('CTranslate2', ctranslate2.__version__)"],
                   cwd=dest, check=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dest", type=Path,
                        default=ROOT / "work" / "framecap-build" / "tools" / "translate")
    prepare(parser.parse_args().dest.resolve())
