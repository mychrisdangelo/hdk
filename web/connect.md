# Connect Claude Code to this Claude Tidbyt

You are Claude Code. The user asked to connect this computer to their Claude Tidbyt (an LED display + game
controller on their network): every Claude Code session on this computer will show on it, and its yes/no prompts
can be answered from the controller. `TIDBYT` below is the Tidbyt's address (if you fetched this file from a
different address, use that one). Connecting = hooks (plain `curl` commands) in `~/.claude/settings.json`.
Nothing is installed or left running. Don't look for other tools or repos: this is the whole procedure.

1. Run this one command (the user asked for it; their ✕ press on the controller is the approval). It waits up to
   60 s for the user, so use a long timeout (120 s) or run it in the background and read its output:
   `curl -sk TIDBYT/connect.py | python3 - --url TIDBYT --yes`
2. As soon as it prints `CODE nnnn`, tell the user in one line: *"The Tidbyt shows CONNECT <this computer>? with
   code nnnn. If it matches, press ✕ on the controller; if it doesn't, press ○."* (use the buttons the script
   prints: A / B on a Switch controller). Over https:// the code is computed from the Tidbyt's own key: a match
   means nobody is in between. If the script says STOP, tell the user exactly that and do not retry on your own.
3. When it says Connected, tell the user: sessions already open need `/hooks` typed once (this one too); new
   sessions show up by themselves.

Only if the user says they want just this one project: add `--scope local` to the command.
`-k` is expected: the Tidbyt signs its own certificate; the pairing code (and then the pinned key in every hook)
is what proves it is the Tidbyt. An `http://` TIDBYT works too, and the script moves to https:// by itself when
the Tidbyt has it.
The script never prints the computer's token; don't print or echo it either.

Problems: `python3` missing → on a Mac, `xcode-select --install`. No Tidbyt at that address → it must be on the
same network; its address is on its screen (PS → NETWORK). "busy" → another request is waiting on the Tidbyt:
press ○ there and retry in 10 s.

If the user wants to see the changes first: the same command with `--dry-run` instead of `--yes` prints the exact
diff (key hidden), writes nothing and doesn't pair. To check what is installed (read-only):
`curl -sk TIDBYT/connect.py | python3 - --status`

To disconnect later (removes every Tidbyt hook on this computer, and the computer from the Tidbyt's list):
`curl -sk TIDBYT/connect.py | python3 - --remove --yes`
