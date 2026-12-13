#!/bin/sh
# Downloads CafeGLSL (Exzap, MIT), the GLSL compiler the projectM 4 experiment uses to build shaders on the
# console, as its prebuilt Wii U release, into libpm4/cafeglsl (include/cafeglsl, lib/libcafeglsl.a).
set -e
VER=1.0.0-rc1
NAME=cafeglsl-$VER-wiiu-ppc
SHA256=4c18928e9f0c56d041352d6b676c8bdd5b9f89a9c0f61b25fa56207a45aec0fc
URL=https://github.com/Exzap/CafeGLSL/releases/download/v$VER/$NAME.tar.xz

cd "$(dirname "$0")/.."
DEST=libpm4/cafeglsl
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
echo "Fetching CafeGLSL $VER"
curl -fsSL --retry 3 -o "$TMP/cafeglsl.tar.xz" "$URL"
echo "$SHA256  $TMP/cafeglsl.tar.xz" | sha256sum -c -
tar -xJf "$TMP/cafeglsl.tar.xz" -C "$TMP"
rm -rf "$DEST"
mkdir -p "$DEST"
cp -r "$TMP/$NAME/include" "$TMP/$NAME/lib" "$DEST/"
[ -f "$TMP/$NAME/LICENSE" ] && cp "$TMP/$NAME/LICENSE" "$DEST/" || true
echo "CafeGLSL is in $DEST"
