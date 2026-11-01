#!/usr/bin/env bash
# Builds the firmware for both boards and assembles the web flasher in ./site
# for local testing.
# Usage: tools/make_site.sh && python3 -m http.server -d site 8000
# Then open http://localhost:8000 in Chrome or Edge (localhost is allowed over http).
set -euo pipefail
cd "$(dirname "$0")/.."

pio run
tools/assemble_site.sh "local-$(date -u +%Y%m%d%H%M)"
