import subprocess
import tempfile
from pathlib import Path

import build_worker as mw

ROOT = Path(__file__).resolve().parents[2]
STAGE = ROOT / "src/win32/installer/mitsume"


def run(*args):
    subprocess.run(args, cwd=ROOT, check=True)


def download_model(model, revision, files, dest):
    dest.mkdir(parents=True, exist_ok=True)

    for name in files:
        url = (
            f"https://huggingface.co/sizumita/{model}"
            f"/resolve/{revision}/{name}"
        )
        run(
            "curl.exe", "-q", "-fsSL",
            "--proto", "=https",
            "--proto-redir", "=https",
            "--retry", "3",
            "-o", str(dest / name),
            url,
        )


def main():
    STAGE.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        engine = work / "mitsume-engine"
        medium = work / "medium-original"

        # Mitsumeエンジンの取得
        run(
            "git", "clone",
            "https://github.com/sizumita/mitsume-engine.git",
            str(engine),
        )
        run(
            "git", "-C", str(engine),
            "checkout", "--detach", mw.ENGINE,
        )
        run(
            "git", "-C", str(engine),
            "submodule", "update", "--init",
            "--", "third_party/ggml",
        )

        # Rust依存ライブラリを事前取得
        run(
            "cargo", "fetch", "--locked",
            "--manifest-path",
            str(engine / "Cargo.toml"),
        )

        # Nanoモデルの取得
        download_model(
            "mitsume-v1-nano",
            mw.NANO,
            mw.NANO_FILES,
            STAGE / "nano",
        )

        # Mediumモデルの取得
        download_model(
            "mitsume-v1-medium",
            mw.MEDIUM,
            mw.MEDIUM_FILES,
            medium,
        )

        # Workerのビルド・Mediumの量子化
        run(
            "python",
            str(ROOT / "tools/mitsume/build_worker.py"),
            "--engine", str(engine),
            "--nano", str(STAGE / "nano"),
            "--medium", str(medium),
            "--packed-medium-out", str(STAGE / "medium"),
            "--licenses", str(STAGE / "licenses"),
            "--output", str(
                STAGE / "mozkey_mitsume_worker_direct_16.exe"
            ),
        )


if __name__ == "__main__":
    main()
