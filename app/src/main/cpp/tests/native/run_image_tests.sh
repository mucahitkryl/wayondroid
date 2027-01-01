#!/bin/sh
# The ext4 and EROFS extractors against images made from one tree. No root
# needed. Needs gcc, python3, mke2fs, mkfs.erofs with LZ4.
set -e
here="$(cd "$(dirname "$0")" && pwd)"
cpp="$here/../.."
out="${VINE_TEST_OUT:-$(mktemp -d)}"
mkdir -p "$out"
gcc -std=c11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -DVINE_IMAGE_EXTRACT_MAIN \
    -I"$cpp/../../../../tawcroot/include" "$cpp/rootless/erofs_extract.c" "$cpp/rootless/ext4_extract.c" -o "$out/imgextract"
python3 "$here/test_images.py" "$out/imgextract"
