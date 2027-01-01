#!/usr/bin/env python3
"""Verify the pinned Waydroid ARM64-only Android 13 ZIPs and build an importable .vrom."""

import argparse
import shutil
import sys
import tempfile
import zipfile
from pathlib import Path

from package_vrom import build, sha256_of


CHECKSUMS = {
    # LineageOS 20 VANILLA system (2026-09-27) and MAINLINE vendor (2026-10-22).
    "system.img": "a7806741ea8ca5be917d0c66b031d97a60abb7a95031ca5b35c40620b6273ccd",
    "vendor.img": "b634f6376cd20accfa835a78381e16f076057f8ca9a538a17282f25af04b44cc",
}


def prepare(system: Path, vendor: Path, output: Path) -> Path:
    archives = {"system.img": system, "vendor.img": vendor}
    for name, path in archives.items():
        if sha256_of(path) != CHECKSUMS[name]:
            raise ValueError(f"SHA-256 verification failed for {path}")

    with tempfile.TemporaryDirectory(prefix="waydroid13-", dir=output.parent) as directory:
        stage = Path(directory)
        for name, path in archives.items():
            with zipfile.ZipFile(path) as archive:
                matches = [entry for entry in archive.infolist() if entry.filename == name]
                if len(matches) != 1 or matches[0].file_size <= 0:
                    raise ValueError(f"Expected one nonempty {name} in {path}")
                with archive.open(matches[0]) as source, (stage / name).open("wb") as image:
                    shutil.copyfileobj(source, image, length=1 << 20)

        packed = build(argparse.Namespace(
            images=stage,
            output=stage / "waydroid13.vrom",
            kind="waydroid",
            name="Waydroid LineageOS 20 VANILLA",
            android_version="13",
            api_level=33,
            abis=["arm64-v8a"],
            description="Waydroid ARM64-only Android 13 baseline",
        ))
        packed.replace(output)
    return output


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("system_zip", type=Path)
    parser.add_argument("vendor_zip", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        output = prepare(args.system_zip, args.vendor_zip, args.output)
    except (OSError, ValueError, zipfile.BadZipFile) as error:
        parser.exit(1, f"{error}\n")
    print(f"Wrote {output} ({output.stat().st_size} bytes)", file=sys.stderr)


if __name__ == "__main__":
    main()
