# Connect Claude Code to this Claude Tidbyt

You are Claude Code. The user asked to connect this computer to their Claude Tidbyt (an LED display + game
controller on their network): every Claude Code session on this computer will show on it, and its yes/no prompts
can be answered from the controller. `TIDBYT` below is the Tidbyt's address (if you fetched this file from a
different address, use that one). Connecting = hooks (plain `curl` commands) in `~/.claude/settings.json`.
Nothing is installed or left running. Don't look for other tools or repos: this is the whole procedure.

1. Run this one command (the user asked for it; their ✕ press on the controller is the approval). It waits up to
   a few minutes for the user, so run it in the background and read its output as it comes:
   `curl -sk TIDBYT/connect.py | python3 - --url TIDBYT --yes`
2. Over https:// it prints `ENTER CODE <path>`. Ask the user exactly: *"What 4-digit code does the Tidbyt show?"*
   and write their answer (just the 4 digits) to that path, e.g. `printf 1234 > <path>`. **Never guess, compute or
   copy the code from anywhere else**, not from the script's output, not from the network: the person reading it off
   the Tidbyt's screen is the whole check. Then tell them to press ✕ on the controller (the script prints which
   button: A on a Switch controller).
   If the script says STOP (the code didn't match: someone may be impersonating the Tidbyt), tell the user exactly
   that and do not retry on your own; nothing was written and no key was sent.
   Over plain http:// (old firmware) it prints `CODE nnnn` instead: tell the user *"The Tidbyt shows CONNECT <this
   computer>? with code nnnn. If it matches, press ✕; if not, press ○."*
3. When it says Connected, tell the user: sessions already open need `/hooks` typed once (this one too); new
   sessions show up by themselves.

Only if the user says they want just this one project: add `--scope local` to the command.
`-k` is expected: the Tidbyt signs its own certificate; the code the user reads off the Tidbyt (and then the pinned
key in every hook) is what proves it is the Tidbyt. An `http://` TIDBYT works too, and the script moves to https://
by itself when the Tidbyt has it. If this computer already has the Tidbyt's key and the Tidbyt answers without HTTPS,
the script waits and then stops rather than fall back to plain HTTP.

Be honest with the user about one gap: this script itself is downloaded without verification (`curl -sk`, or plain
http). On a network where someone can tamper with traffic, they could hand over a different script. The code check
protects the pairing only if the script is genuine. On a network you don't trust, get `connect.py` from the
project's repository (or a computer already paired) instead, and run it with `--url TIDBYT --yes`.
The script never prints the computer's token; don't print or echo it either.

Problems: `python3` missing → on a Mac, `xcode-select --install`. No Tidbyt at that address → it must be on the
same network; its address is on its screen (PS → NETWORK). "busy" → another request is waiting on the Tidbyt:
press ○ there and retry in 10 s.

If the user wants to see the changes first: the same command with `--dry-run` instead of `--yes` prints the exact
diff (key hidden), writes nothing and doesn't pair. To check what is installed (read-only):
`curl -sk TIDBYT/connect.py | python3 - --status`

To disconnect later (removes every Tidbyt hook on this computer, and the computer from the Tidbyt's list):
`curl -sk TIDBYT/connect.py | python3 - --remove --yes`
