#!/usr/bin/env bash
# Opens the Game Packer on this computer (Linux or Mac). Needs Python 3; nothing leaves this computer.
cd "$(dirname "$0")/web" || exit 1
port=${1:-8790}; url="http://localhost:$port/"
command -v python3 >/dev/null || { echo "Python 3 is missing. Install it and try again."; exit 1; }
echo "Game Packer: $url"
echo "Keep this window open while you pack. Press Ctrl+C when you are done."
if [ -z "${NO_BROWSER:-}" ]; then
  open=xdg-open; [ "$(uname)" = Darwin ] && open=open
  (sleep 1; "$open" "$url" >/dev/null 2>&1) &
fi
exec python3 -m http.server "$port" --bind 127.0.0.1
