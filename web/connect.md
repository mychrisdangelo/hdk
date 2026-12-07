# Connect Claude Code to this Claude Tidbyt

You are Claude Code. The user wants this computer's Claude Code sessions to show up on their Claude Tidbyt (an LED
display + game controller on their network) so they can watch progress and answer yes/no questions from across the
room. `TIDBYT` below is the Tidbyt's address (if you fetched this file from a different address, use that one).
Connecting = Claude Code hooks (plain `curl` commands) in a settings file. Nothing is installed or left running.

1. Download the helper (Python 3 standard library only) to a temporary file and show the user what it is:
   `curl -s TIDBYT/connect.py -o "${TMPDIR:-/tmp}/tidbyt_connect.py" && head -20 "${TMPDIR:-/tmp}/tidbyt_connect.py"`
2. Ask the user which sessions to connect:
   - **every project on this computer** (recommended): `--scope user` (writes `~/.claude/settings.json`)
   - **only this project**: `--scope local` (writes `.claude/settings.local.json` here)
3. Dry run (changes nothing, shows the file and the hooks it would add):
   `python3 "${TMPDIR:-/tmp}/tidbyt_connect.py" --url TIDBYT --scope SCOPE`
4. With the user's OK, connect. Run it **in the background or with a long timeout** (it waits up to 60 s for the user):
   `python3 "${TMPDIR:-/tmp}/tidbyt_connect.py" --url TIDBYT --scope SCOPE --yes`
   It prints a 4-digit code. Tell the user right away: *"The Tidbyt shows CONNECT <this computer>? with code NNNN. If
   it matches, press ✕ on the controller."* The computer then gets its own token, written straight into the settings
   file (never printed; don't print or echo it either).
5. Tell the user: sessions that are already running need `/hooks` typed once; new sessions connect by themselves. The
   Tidbyt's page `TIDBYT` lists connected computers (Admin), and a computer can be removed there or on the Tidbyt
   (PS → COMPUTERS).

Notes: `python3` missing → on a Mac, `xcode-select --install`. The Tidbyt unreachable → it must be on the same
network; its address is on its screen (PS → NETWORK). To disconnect later: run the helper with `--remove --yes`.
