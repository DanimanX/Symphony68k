#!/usr/bin/env bash
# Package an aarch64 build as a PortMaster-style folder + zip (no ROM inside; the user adds bublbob2.zip).
#   tools/package_portmaster.sh path/to/aarch64/symphony68k [out_dir]
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
bin="${1:?usage: package_portmaster.sh path/to/aarch64/symphony68k [out_dir]}"; out="${2:-$here/dist}"
if command -v file >/dev/null; then file "$bin" | grep -qi 'aarch64' || echo "warning: $bin does not look like an aarch64 binary" >&2; fi
rm -rf "$out/Symphony68k"; mkdir -p "$out/Symphony68k/symphony68k/conf"
cp "$here/ports/portmaster/Symphony68k.sh" "$out/Symphony68k/"
cp "$here/ports/portmaster/symphony68k.gptk" "$here/ports/portmaster/gamecontrollerdb.txt" "$bin" "$out/Symphony68k/symphony68k/"
# The 16:9 bezel side panels; without them the bezel falls back to procedural panels.
mkdir -p "$out/Symphony68k/symphony68k/assets"
cp "$here"/assets/bezel-*.bmp "$out/Symphony68k/symphony68k/assets/"
cp "$here/THIRD_PARTY_LICENSES.md" "$here/README.md" "$out/Symphony68k/symphony68k/"
printf 'Put your own bublbob2.zip (MAME romset) in this folder.\n' > "$out/Symphony68k/symphony68k/PUT_bublbob2.zip_HERE.txt"
# PortMaster zips have the launcher script and the game folder at the archive root (extracted into ports/).
(cd "$out/Symphony68k" && rm -f ../Symphony68k-portmaster.zip && { command -v zip >/dev/null && zip -qr ../Symphony68k-portmaster.zip . || cmake -E tar cf ../Symphony68k-portmaster.zip --format=zip Symphony68k.sh symphony68k; })
echo "$out/Symphony68k-portmaster.zip"
