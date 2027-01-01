#!/usr/bin/env python3
"""Extracts ext4 and EROFS images of a generated tree and compares the
result with it. Also feeds damaged images to the extractor, which must
refuse or extract them without a sanitizer report.

Usage: test_images.py IMGEXTRACT"""
import os
import random
import shutil
import stat
import subprocess
import sys
import tempfile

tool = sys.argv[1]
checks = failures = 0


def check(cond, msg):
    global checks, failures
    checks += 1
    if not cond:
        failures += 1
        print("FAIL", msg)


def build_tree(top):
    rnd = random.Random(7)
    words = [rnd.randbytes(rnd.randint(2, 12)) for _ in range(300)]
    text = lambda n: b"".join(rnd.choice(words) for _ in range(n // 6 + 1))[:n]
    os.makedirs(os.path.join(top, "many"))
    files = {"empty": b"", "byte": b"x", "zeros": bytes(3 << 20), "random": rnd.randbytes(300001)}
    for n in (4095, 4096, 4097, 8192, 65536, 1000003, 5 << 20):
        files[f"text{n}"] = text(n)
    # Stored and compressed extents in turn
    files["mixed"] = b"".join(rnd.randbytes(rnd.randint(1, 30000)) + text(rnd.randint(1, 90000)) for _ in range(40))
    for i in range(700):
        files[f"many/{'n' * (i % 90)}{i}"] = text(i * 7)
    for name, data in files.items():
        with open(os.path.join(top, name), "wb") as f:
            f.write(data)
    os.chmod(os.path.join(top, "byte"), 0o4755)
    os.chmod(os.path.join(top, "many"), 0o711)
    os.symlink("/system_ext", os.path.join(top, "link"))
    os.symlink("x" * 200, os.path.join(top, "longlink"))
    os.link(os.path.join(top, "text4097"), os.path.join(top, "many/hardlink"))


def listing(top):
    found = {}
    for base, dirs, names in os.walk(top):
        for n in dirs + names:
            p = os.path.join(base, n)
            rel = os.path.relpath(p, top)
            st = os.lstat(p)
            if rel == "lost+found":
                continue
            if stat.S_ISLNK(st.st_mode):
                found[rel] = ("link", os.readlink(p))
            elif stat.S_ISDIR(st.st_mode):
                found[rel] = ("dir", stat.S_IMODE(st.st_mode))
            else:
                with open(p, "rb") as f:
                    found[rel] = ("file", stat.S_IMODE(st.st_mode), f.read())
    return found


def extract(img, dest):
    shutil.rmtree(dest, ignore_errors=True)
    return subprocess.run([tool, img, dest], capture_output=True, text=True, timeout=120)


def main():
    top = tempfile.mkdtemp(prefix="vine-images-")
    tree, dest = os.path.join(top, "tree"), os.path.join(top, "out")
    os.makedirs(tree)
    build_tree(tree)
    want = listing(tree)
    erofs = ["mkfs.erofs", "--quiet"]
    kinds = {
        "ext4": ["mke2fs", "-q", "-F", "-t", "ext4", "-d", tree, "IMG", "64M"],
        "erofs plain": erofs + ["IMG", tree],
        "erofs lz4": erofs + ["-zlz4", "IMG", tree],
        "erofs lz4hc 64K": erofs + ["-zlz4hc", "-C65536", "IMG", tree],
        "erofs full index": erofs + ["-zlz4hc", "-C16384", "-Elegacy-compress", "IMG", tree],
    }
    for kind, cmd in kinds.items():
        img = os.path.join(top, kind.replace(" ", "-") + ".img")
        made = subprocess.run([img if a == "IMG" else a for a in cmd], capture_output=True, text=True)
        check(made.returncode == 0, f"{kind}: make image: {made.stderr}")
        if made.returncode:
            continue
        r = extract(img, dest)
        got = listing(dest) if r.returncode == 0 else {}
        bad = sorted(k for k in want.keys() | got.keys() if want.get(k) != got.get(k))
        check(r.returncode == 0 or "unsupported" in r.stderr, f"{kind}: {r.stderr[-2000:]}")
        check(not bad, f"{kind}: {len(bad)} entries differ: {bad[:5]} {r.stderr[-300:]}")
        print(f"[{kind}] {len(got)} entries, {os.path.getsize(img) >> 10} KB")
        if kind != "erofs lz4hc 64K":
            continue
        # Damage: any outcome but a crash or a sanitizer report
        data = open(img, "rb").read()
        rnd = random.Random(11)
        for i in range(40):
            d = bytearray(data)
            limit = len(d) if i % 2 else min(len(d), 1 << 17)
            for _ in range(30):
                d[rnd.randrange(1024 if i % 4 else 1100, limit)] = rnd.randrange(256)
            broken = os.path.join(top, "broken.img")
            with open(broken, "wb") as f:
                f.write(d[:len(d) - rnd.randrange(1 << 16)] if i % 5 == 0 else d)
            r = extract(broken, dest)
            check(r.returncode in (0, 1) and "Sanitizer" not in r.stderr and "runtime error" not in r.stderr,
                  f"damaged image {i}: {r.returncode} {r.stderr[-1500:]}")
    subprocess.run(["chmod", "-R", "u+rwX", top])
    shutil.rmtree(top, ignore_errors=True)
    print(f"{checks} checks, {failures} failed")
    sys.exit(1 if failures else 0)


main()
