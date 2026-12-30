#!/usr/bin/env bash
# Shows the built site (npm run build) on this computer only: scripts/serve.sh [PORT]
cd "$(dirname "$0")/.." && port="${1:-8800}" && echo "http://localhost:$port/" && exec python3 scripts/serve.py "$port"
