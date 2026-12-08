---
name: tidbyt-restore
description: Back up or restore the Tidbyt's full flash (return to stock firmware). Use when asked to back up, restore, unbrick, or put the Tidbyt back to normal.
---
# Backup / restore

- Backup (read-only, ~2 min): `python3 tools/tb.py backup` → `backups/flash-<ts>.bin`
- Known-good stock image: `backups/stock-gen1-v31953-20261206.bin` (sha256 3397c7c3…cb86c09)
- Restore — ALWAYS confirm with the user first, it overwrites all 8MB:
  `python3 tools/tb.py restore --image backups/stock-gen1-v31953-20261206.bin --yes`
- Alternative (Tidbyt's official prod image): `pio run -e tidbyt -t reset`

Backups contain the device's WiFi creds and Tidbyt keys — never commit or upload them (`backups/` is gitignored).
