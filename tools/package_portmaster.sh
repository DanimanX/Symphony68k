#!/usr/bin/env bash
# Package an aarch64 build as a PortMaster-style folder + zip (no ROM inside; the user adds bublbob2.zip).
#   tools/package_portmaster.sh path/to/aarch64/bubblesymphony [out_dir]
set -euo pipefail
here="$(cd "$(dirname "$0")/.." && pwd)"
bin="${1:?usage: package_portmaster.sh path/to/aarch64/bubblesymphony [out_dir]}"; out="${2:-$here/dist}"
if command -v file >/dev/null; then file "$bin" | grep -qi 'aarch64' || echo "warning: $bin does not look like an aarch64 binary" >&2; fi
rm -rf "$out/BubbleSymphony"; mkdir -p "$out/BubbleSymphony/bubblesymphony/conf"
cp "$here/ports/portmaster/BubbleSymphony.sh" "$out/BubbleSymphony/"
cp "$here/ports/portmaster/bubblesymphony.gptk" "$here/ports/portmaster/gamecontrollerdb.txt" "$bin" "$out/BubbleSymphony/bubblesymphony/"
# The 16:9 bezel side panels; without them the bezel falls back to procedural panels.
mkdir -p "$out/BubbleSymphony/bubblesymphony/assets"
cp "$here"/assets/bezel-*.bmp "$out/BubbleSymphony/bubblesymphony/assets/"
cp "$here/THIRD_PARTY_LICENSES.md" "$here/README.md" "$out/BubbleSymphony/bubblesymphony/"
printf 'Put your own bublbob2.zip (MAME romset) in this folder.\n' > "$out/BubbleSymphony/bubblesymphony/PUT_bublbob2.zip_HERE.txt"
# PortMaster zips have the launcher script and the game folder at the archive root (extracted into ports/).
(cd "$out/BubbleSymphony" && rm -f ../BubbleSymphony-portmaster.zip && { command -v zip >/dev/null && zip -qr ../BubbleSymphony-portmaster.zip . || cmake -E tar cf ../BubbleSymphony-portmaster.zip --format=zip BubbleSymphony.sh bubblesymphony; })
echo "$out/BubbleSymphony-portmaster.zip"
