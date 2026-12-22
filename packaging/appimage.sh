#!/bin/sh
# Makes CrossPad-Linux-x86_64.AppImage from a configured and built release tree,
# with what `cmake --install` lays out and the libraries linuxdeploy collects.
#
#   packaging/appimage.sh BUILDDIR OUTDIR
set -eu
build=$(realpath "$1")
mkdir -p "$2"
out=$(realpath "$2")
work=$build/appimage

tool=$work/linuxdeploy-x86_64.AppImage
url=https://github.com/linuxdeploy/linuxdeploy/releases/download/1-alpha-20251107-1/linuxdeploy-x86_64.AppImage
sha=c20cd71e3a4e3b80c3483cef793cda3f4e990aca14014d23c544ca3ce1270b4d

rm -rf "$work/AppDir"
mkdir -p "$work"
[ -x "$tool" ] || curl -fsSL -o "$tool" "$url"
echo "$sha  $tool" | sha256sum -c -
chmod +x "$tool"

cmake --install "$build" --component app --prefix "$work/AppDir/usr"

cd "$work"
# Runs itself unpacked, so no FUSE is needed to build.
APPIMAGE_EXTRACT_AND_RUN=1 OUTPUT="$out/CrossPad-Linux-x86_64.AppImage" "$tool" \
    --appdir="$work/AppDir" \
    --desktop-file="$work/AppDir/usr/share/applications/CrossPad.desktop" \
    --icon-file="$work/AppDir/usr/share/icons/hicolor/256x256/apps/CrossPad.png" \
    --output=appimage
