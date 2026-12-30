#!/usr/bin/env bash
# Shows the page on this computer only: http://localhost:8790/
cd "$(dirname "$0")" && exec python3 -m http.server "${1:-8790}" --bind 127.0.0.1
