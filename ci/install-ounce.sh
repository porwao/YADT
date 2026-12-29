#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Installs the Switch 2 libraries into devkitPro's devkita64 image, from their
# GitHub releases, each pinned to a checksum. On your own machine use
# ounce-devkit's install.sh instead: https://github.com/ouncebrew/ounce-devkit
set -eu
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

fetch() {
    curl -fsSL --retry 4 --retry-all-errors -o "$work/$1.pkg.tar.zst" \
        "https://github.com/ouncebrew/$2/releases/download/$3/$1-$3-1-any.pkg.tar.zst"
    echo "$4  $work/$1.pkg.tar.zst" | sha256sum -c -
}
fetch libounce libounce 20261127 5801b39badad7aa0444af3249dc43f84679c4ac61e9da9dcc9abffaad5b35d81 & a=$!
fetch ouncevk ouncevk 20261123.1 c2ee3f72e5d30e745eff5b82efdaeac1ffdcfd590a1cf63bac9ecc6f9507654a & b=$!
wait $a
wait $b
dkp-pacman -U --noconfirm "$work"/*.pkg.tar.zst
