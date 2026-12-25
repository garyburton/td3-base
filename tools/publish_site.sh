#!/bin/sh
# Build the td3-base GitHub Pages site (landing + /emu/) and force-push gh-pages.
set -eu
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
REPO="garyburton/td3-base"
REMOTE="https://github.com/$REPO.git"
OUT="$ROOT/build/site"

"$ROOT/build.sh" --web >/dev/null
rm -rf "$OUT"
mkdir -p "$OUT/emu/audio" "$OUT/emu/fonts"
cp "$ROOT/site/index.html" "$OUT/index.html"
cp "$ROOT/web/ui/index.html" "$ROOT/web/ui/panel.css" "$ROOT/web/ui/panel.js" "$ROOT/web/ui/handlers.js" "$OUT/emu/"
SHA="$(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null || echo dev)"
python3 - "$OUT/emu/index.html" "$SHA" <<'PY'
import sys
p, v = sys.argv[1], sys.argv[2]
s = open(p).read()
for f in ("panel.css", "handlers.js", "panel.js"):
    s = s.replace(f'"{f}"', f'"{f}?v={v}"')
open(p, "w").write(s)
PY
python3 - "$OUT/emu/handlers.js" "$SHA" <<'PY'
import sys
p, v = sys.argv[1], sys.argv[2]
s = open(p).read()
for f in ("td3-engine.js", "td3-web.mjs"):
    s = s.replace(f'"{f}"', f'"{f}?v={v}"')
open(p, "w").write(s)
PY
cp "$ROOT/web/ui/fonts/"* "$OUT/emu/fonts/"
cp "$ROOT/build/td3-web.mjs" "$ROOT/build/td3-web.wasm" "$ROOT/web/td3-engine.js" "$OUT/emu/"
cp "$ROOT/web/audio/td3-voice.js" "$ROOT/web/audio/td3-audio-worklet.js" "$ROOT/web/audio/td3-audio-engine.js" "$OUT/emu/audio/"
touch "$OUT/.nojekyll"

SHA="$(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null || echo dev)"
cd "$OUT"
git init -q -b gh-pages
git config user.name "Gary Burton"
git config user.email "garyburton@protonmail.com"
git add -A
git commit -q -m "Publish site from main@$SHA"
git push -q -f "$REMOTE" gh-pages
rm -rf "$OUT/.git"
echo "pushed gh-pages ($SHA) to $REPO"
