# SPDX-License-Identifier: GPL-3.0-or-later
"""python tools/make_release.py : after build.bat, writes the archive for players and the source into dist/"""
import pathlib
import re
import shutil
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent


def main():
    version = re.search(r"VERSION (\d+\.\d+\.\d+)", (ROOT / "CMakeLists.txt").read_text("utf8"))[1]
    dist = ROOT / "dist"
    dist.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        out = pathlib.Path(tmp)
        plugins = out / "SKSE" / "Plugins"
        plugins.mkdir(parents=True)
        shutil.copy(ROOT / "build/Release/FluggegecheimenCore.dll", plugins)
        for f in (ROOT / "DataCore/SKSE/Plugins").iterdir():
            shutil.copy(f, plugins)
        shutil.copytree(ROOT / "Data/Scripts", out / "Scripts")
        docs = out / "docs" / "FluggegecheimenCore"
        docs.mkdir(parents=True)
        for f in ("docs/API.md", "docs/CHANGELOG.md", "include/FluggegecheimenAPI.h", "LICENSE", "THIRD_PARTY_LICENSES.txt"):
            shutil.copy(ROOT / f, docs)
        shutil.copy(ROOT / "docs/README_Core.md", docs / "README.md")
        print(shutil.make_archive(str(dist / f"FluggegecheimenCore-{version}"), "zip", out))
    source = dist / f"FluggegecheimenCore-{version}-source.zip"
    subprocess.run(["git", "archive", "--format=zip", f"--prefix=Fluggegecheimen-{version}/", "-o", str(source), "HEAD"], cwd=ROOT, check=True)
    print(source)


if __name__ == "__main__":
    main()
