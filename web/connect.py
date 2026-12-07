#!/usr/bin/env python3
"""Connect this computer's Claude Code to a Claude Tidbyt (served by the Tidbyt at /connect.py).

Asks the Tidbyt to pair (you approve with ✕ on its controller), then writes Claude Code hooks (curl commands)
into ~/.claude/settings.json (every project) or one project's .claude/settings.local.json. Standard library
only. Never prints the token. Dry run unless --yes (--dry-run: the exact changes as a diff, key hidden, writes
nothing, doesn't pair). --remove takes every Tidbyt hook off this computer (all settings files) and removes the
computer from the Tidbyt's list. --status (read-only) lists the settings files with Tidbyt hooks, where they point,
and whether that Tidbyt answers and still knows this computer.
  curl -s http://claude-tidbyt-2374.local/connect.py | python3 - --url http://claude-tidbyt-2374.local --yes
  … | python3 - --url http://claude-tidbyt-2374.local --dry-run   (show the changes, write nothing)
  … | python3 - --status              (what is installed here, read-only)
  … | python3 - --remove --yes        (disconnect)
"""
import argparse, difflib, json, os, re, shlex, shutil, socket, sys, tempfile, time, urllib.error, urllib.request
from pathlib import Path

STATUS_EVENTS = ["SessionStart", "UserPromptSubmit", "Notification", "SubagentStart", "SubagentStop", "StopFailure"]
TOOL_STATUS_EVENTS = ["PreToolUse", "PostToolUse", "PostToolUseFailure", "PermissionDenied"]
# Status hooks give up connecting after 1 s (an unreachable Tidbyt costs <= 1 s per hook, not 5); decide hooks
# after 3 s (then -m holds the answer up to 300 s). --connect-timeout includes the .local name lookup.
STATUS_CONNECT_TIMEOUT, DECIDE_CONNECT_TIMEOUT = 1, 3
DECIDE_STATUS_MESSAGE = "Waiting on the Tidbyt…"  # Claude Code's spinner text while a decide hook is held
# DONE · NEXT?: a second Stop hook, asyncRewake (runs in the background, Claude finishes at once). curl long-polls
# /hooks/next; a reply picked on the Tidbyt comes back as text → printed to stderr + exit 2 → Claude wakes with it.
# Empty answer / Tidbyt unreachable → exit 0, silent. The device answers first (APP_POLL_TIMEOUT_MS 3500 s).
NEXT_TIMEOUT = 3600
# SessionStart / UserPromptSubmit also send the git branch (read from .git/HEAD, no git binary) and Claude Code's own
# AI title for the session (its transcript's latest "aiTitle"), so the Tidbyt can show REPO:BRANCH and the title.
# Same as tools/tb.py ENRICH_SH (a test keeps them equal); anything missing → "" and the hook still posts.
ENRICH_EVENTS = ("SessionStart", "UserPromptSubmit")
ENRICH_SH = (
    "j=$(cat); d=${CLAUDE_PROJECT_DIR:-$PWD}; "
    "while [ \"$d\" != / ] && [ ! -e \"$d/.git\" ]; do d=$(dirname \"$d\"); done; "
    "g=$d/.git; [ -f \"$g\" ] && g=$(sed -n 's/^gitdir: *//p' \"$g\") && case $g in /*) ;; *) g=$d/$g;; esac; "
    "b=$(sed -n 's|^ref: refs/heads/||p' \"$g/HEAD\" 2>/dev/null | tr -cd 'A-Za-z0-9._/+-' | cut -c1-31); "
    "t=$(printf '%s' \"$j\" | sed -n 's/.*\"transcript_path\" *: *\"\\([^\"]*\\)\".*/\\1/p' | head -n 1); "
    "a=$([ -f \"$t\" ] && tail -c 262144 \"$t\" | grep -o '\"aiTitle\":\"[^\"]*\"' | tail -n 1 | cut -d '\"' -f 4 "
    "| tr -cd 'A-Za-z0-9 ._,:()/+-' | tr -s ' ' | cut -c1-63); "
    "printf '%s' \"$j\" | sed \"1s|^{|{\\\"tidbyt_branch\\\":\\\"$b\\\",\\\"tidbyt_title\\\":\\\"$a\\\",|\" | "
)
# PreToolUse also sends Claude's latest words from the transcript (the narration between tool calls) for the
# Tidbyt's READ view. Same as tools/tb.py SAY_SH (a test keeps them equal).
SAY_EVENTS = ("PreToolUse",)
SAY_SH = (
    r"""j=$(cat); t=$(printf '%s' "$j" | sed -n 's/.*"transcript_path" *: *"\([^"]*\)".*/\1/p' | head -n 1); """
    r"""m=$([ -f "$t" ] && tail -c 262144 "$t" | grep '"role":"assistant"' | grep -v '"isSidechain":true' """
    r"""| grep -E -o '"type":"text","text":"([^"\\]|\\.)*"' | tail -n 1 | cut -c23- """
    r"""| sed -e 's/"$//' -e 's/\\\\/\//g' -e 's/\\[nrtbf]/ /g' -e 's/\\u[0-9a-fA-F]\{4\}//g' -e 's/\\"/"/g' """
    r"""| tr -d '\134' | tr '\042' '\047' | tr -s ' ' | cut -c1-300 | sed -e 's/[&|]/\\&/g'); """
    r"""printf '%s' "$j" | sed "1s|^{|{\"tidbyt_say\":\"$m\",|" | """
)


def log(msg):
    print(f"[tidbyt-connect] {msg}", file=sys.stderr, flush=True)


def hooks_config(base, host, token, decide_timeout=300):
    """Same hooks as the repo's tools/tb.py: silent curl (`|| true`) so an unreachable Tidbyt never bothers you."""
    def h(path, timeout):
        decide = path.endswith("/decide")
        hdr = ["-H", "Content-Type: application/json", "-H", f"X-Tidbyt-Host: {host}",
               "-H", f"X-Tidbyt-Token: {token}"]
        ct = DECIDE_CONNECT_TIMEOUT if decide else STATUS_CONNECT_TIMEOUT
        cmd = (f"curl -sf --connect-timeout {ct} -m {timeout} -X POST {' '.join(shlex.quote(x) for x in hdr)} "
               f"--data-binary @- {shlex.quote(base + path)} || true")
        hook = {"type": "command", "command": cmd, "timeout": timeout + 2}
        if decide:
            hook["statusMessage"] = DECIDE_STATUS_MESSAGE
        return hook

    def next_hook():
        curl = h("/hooks/next", NEXT_TIMEOUT)["command"][: -len(" || true")]
        cmd = f'r=$({curl}) && [ -n "$r" ] && [ "$r" != "{{}}" ] && {{ printf \'%s\\n\' "$r" >&2; exit 2; }}; exit 0'
        return {"type": "command", "command": cmd, "timeout": NEXT_TIMEOUT + 10, "asyncRewake": True}
    hooks = {ev: [{"hooks": [h("/hooks", 5)]}] for ev in STATUS_EVENTS}
    for ev in ENRICH_EVENTS:  # + branch and AI title (see ENRICH_SH)
        hooks[ev][0]["hooks"][0]["command"] = ENRICH_SH + hooks[ev][0]["hooks"][0]["command"]
    for ev in TOOL_STATUS_EVENTS:
        hooks[ev] = [{"matcher": "*", "hooks": [h("/hooks", 5)]}]
    for ev in SAY_EVENTS:  # + what Claude last said (see SAY_SH)
        hooks[ev][0]["hooks"][0]["command"] = SAY_SH + hooks[ev][0]["hooks"][0]["command"]
    hooks["PreToolUse"].append({"matcher": "AskUserQuestion", "hooks": [h("/hooks/decide", decide_timeout)]})
    hooks["PermissionRequest"] = [{"matcher": "*", "hooks": [h("/hooks/decide", decide_timeout)]}]
    hooks["Stop"] = [{"hooks": [h("/hooks", 5), next_hook()]}]
    hooks["SessionEnd"] = [{"hooks": [h("/hooks", 2)]}]
    return hooks


def is_tidbyt(h):
    return isinstance(h, dict) and ("X-Tidbyt-Host" in (h.get("headers") or {}) or "X-Tidbyt-Host:" in h.get("command", ""))


def strip(cfg):
    n = 0
    hooks = cfg.get("hooks") or {}
    for ev in list(hooks):
        groups = []
        for g in hooks[ev]:
            keep = [h for h in g.get("hooks", []) if not is_tidbyt(h)]
            n += len(g.get("hooks", [])) - len(keep)
            if keep:
                groups.append({**g, "hooks": keep})
        if groups:
            hooks[ev] = groups
        else:
            del hooks[ev]
    if "hooks" in cfg and not cfg["hooks"]:
        del cfg["hooks"]
    return n


def write_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.exists():
        shutil.copy2(path, path.with_name(path.name + ".bak-tidbyt"))
    fd, tmp = tempfile.mkstemp(dir=path.parent, prefix=path.name + ".")
    with os.fdopen(fd, "w") as f:
        json.dump(data, f, indent=2)
        f.write("\n")
    os.chmod(tmp, 0o600)
    os.replace(tmp, path)


def get(url, token=None, timeout=6):
    req = urllib.request.Request(url, headers={"X-Tidbyt-Token": token} if token else {})
    return json.loads(urllib.request.urlopen(req, timeout=timeout).read())


def pair(base, name):
    req = urllib.request.Request(base + "/api/v1/pair", data=json.dumps({"name": name}).encode(), method="POST",
                                 headers={"Content-Type": "application/json"})
    try:
        r = json.loads(urllib.request.urlopen(req, timeout=6).read())
    except urllib.error.HTTPError as e:
        sys.exit(f"[tidbyt-connect] the Tidbyt refused to pair: HTTP {e.code} {e.read().decode()[:160]}")
    print(f"\nThe Tidbyt shows: CONNECT {name.upper()}?  CODE {r['code']}\n"
          f"If the code matches, press {r.get('yes', '✕')} on the controller ({r.get('no', '○')} refuses). Waiting up to {r.get('expires_s', 60)} s…\n",
          flush=True)
    end = time.time() + 75
    while time.time() < end:
        try:
            st = get(f"{base}/api/v1/pair/{r['pair_id']}")
        except urllib.error.HTTPError as e:
            sys.exit(f"[tidbyt-connect] pairing lost (HTTP {e.code}): run again")
        except OSError as e:
            log(f"poll failed ({e}); retrying")
            time.sleep(1)
            continue
        if st.get("state") == "approved":
            log("approved on the Tidbyt: this computer has its own token now (not shown)")
            return st["token"]
        if st.get("state") in ("denied", "expired"):
            sys.exit(f"[tidbyt-connect] not connected: {st['state']} on the Tidbyt")
        time.sleep(1)
    sys.exit("[tidbyt-connect] timed out waiting for ✕ on the Tidbyt")


def tidbyt_files(home, extra=()):
    """Every Claude Code settings file on this computer that can hold hooks: user scope, plus each project Claude
    Code knows (~/.claude.json "projects") and any extra project dirs."""
    files = [home / ".claude" / "settings.json"]
    try:
        projects = list((json.loads((home / ".claude.json").read_text()).get("projects") or {}).keys())
    except (OSError, ValueError, AttributeError):
        projects = []
    for d in list(projects) + [str(x) for x in extra]:
        for name in ("settings.local.json", "settings.json"):
            f = Path(d) / ".claude" / name
            if f not in files:
                files.append(f)
    return files


def load(path):
    try:
        return json.loads(path.read_text()) if path.read_text().strip() else {}
    except FileNotFoundError:
        return None
    except (OSError, ValueError) as e:
        log(f"skipping {path}: {e}")
        return None


def found_tokens_and_urls(cfg):
    out = []
    for gs in (cfg.get("hooks") or {}).values():
        for g in gs:
            for h in g.get("hooks", []):
                if is_tidbyt(h):
                    t = re.search(r"X-Tidbyt-Token: ([0-9a-f]{32})", h.get("command", ""))
                    u = re.search(r"'?(https?://[^ /']+)/hooks", h.get("command", ""))
                    if t and u and (u.group(1), t.group(1)) not in out:
                        out.append((u.group(1), t.group(1)))
    return out


def strip_everywhere(files, yes, keep=None):
    """Take Tidbyt hooks out of every file except `keep`. Returns [(url, token)] seen in them."""
    seen = []
    for f in files:
        if keep is not None and f == keep:
            continue
        cfg = load(f)
        if not cfg:
            continue
        seen += found_tokens_and_urls(cfg)
        n = strip(cfg)
        if n:
            print(f"  {f}: {n} Tidbyt hook(s) {'removed' if yes else 'would be removed'}")
            if yes:
                write_json(f, cfg)
    return seen


def drop_old_mcp(home, yes):
    cj = home / ".claude.json"  # older versions also added an MCP server
    data = load(cj)
    try:
        if data and data["mcpServers"]["tidbyt"]["url"].endswith("/mcp"):
            print(f"  {cj}: old Tidbyt MCP server {'removed' if yes else 'would be removed'}")
            if yes:
                del data["mcpServers"]["tidbyt"]
                write_json(cj, data)
    except (KeyError, TypeError, AttributeError):
        pass


def forget_me(url, token):
    req = urllib.request.Request(url + "/api/v1/computers/forget", data=b'{"self":true}', method="POST",
                                 headers={"Content-Type": "application/json", "X-Tidbyt-Token": token})
    try:
        urllib.request.urlopen(req, timeout=5)
        log(f"the Tidbyt at {url} forgot this computer")
    except urllib.error.HTTPError as e:
        log(f"the Tidbyt at {url} said {e.code} (already removed?)")
    except OSError as e:
        log(f"couldn't reach the Tidbyt at {url} ({e}); remove this computer on its Admin page if it's still listed")


REDACTED = "KEY-HIDDEN-made-when-you-press-X"  # stands in for the token in --dry-run output


def show_diff(path, before, after):
    """Unified diff of a settings file, as JSON text (keys never shown: they're redacted before this)."""
    a = json.dumps(before, indent=2).splitlines() if before is not None else []
    b = json.dumps(after, indent=2).splitlines()
    print(f"\n--- {path} (now{'' if before is not None else ': does not exist'})\n+++ {path} (after)")
    for line in list(difflib.unified_diff(a, b, lineterm="", n=1))[2:]:
        print("  " + line)


def status(files, home):
    """Read-only: which settings files have Tidbyt hooks, where they point, is that Tidbyt there, does it know us."""
    print("Tidbyt hooks on this computer (read-only check; nothing is changed):")
    found = []
    for f in files:
        cfg = load(f)
        if not cfg:
            continue
        pairs = found_tokens_and_urls(cfg)
        n = sum(1 for gs in (cfg.get("hooks") or {}).values() for g in gs for h in g.get("hooks", []) if is_tidbyt(h))
        if not n:
            continue
        print(f"  {f}: {n} Tidbyt hook(s)")
        for url, tok in pairs:
            found.append(url)
            try:
                h = get(url + "/api/v1/health", tok, timeout=4)
                unit = h.get("unit") or "a Claude Tidbyt"
                known = "knows this computer" if h.get("authed") else "does NOT know this computer any more (removed there): run --remove"
                print(f"    → {url}: {unit} answers, {known}")
            except (OSError, ValueError) as e:
                print(f"    → {url}: not reachable ({getattr(e, 'reason', e)}); hooks fail silently until it is")
    if not found:
        print("  none: this computer is not connected to a Tidbyt")
    cj = home / ".claude.json"
    data = load(cj)
    if isinstance(data, dict) and isinstance(data.get("mcpServers"), dict) and "tidbyt" in data["mcpServers"]:
        print(f"  {cj}: an old Tidbyt MCP server entry (connect or --remove clears it)")
    return found


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--url", default="http://claude-tidbyt.local")
    p.add_argument("--scope", choices=["user", "local"], default="user",
                   help="user = every project on this computer (default); local = this project only")
    p.add_argument("--dir", default=os.getcwd(), help="project directory for --scope local")
    p.add_argument("--host", default=socket.gethostname().split(".")[0], help="name shown on the Tidbyt")
    p.add_argument("--yes", action="store_true", help="do it (default: dry run)")
    p.add_argument("--remove", action="store_true", help="disconnect: remove every Tidbyt hook on this computer")
    p.add_argument("--dry-run", action="store_true", help="show the exact changes (diff, key hidden); write nothing, don't pair")
    p.add_argument("--status", action="store_true", help="read-only: list Tidbyt hooks on this computer and check them")
    p.add_argument("--home", default=str(Path.home()), help=argparse.SUPPRESS)  # tests
    a = p.parse_args()
    base = a.url.rstrip("/")
    home = Path(a.home)
    files = tidbyt_files(home, [a.dir])
    path = files[0] if a.scope == "user" else Path(a.dir) / ".claude" / "settings.local.json"
    if a.dry_run:
        a.yes = False
        log("dry run: nothing will be written")
    if a.status:
        status(files, home)
        return

    if a.remove:
        print("Disconnect this computer from the Tidbyt:")
        seen = strip_everywhere(files, a.yes)
        drop_old_mcp(home, a.yes)
        if not seen:
            print("  no Tidbyt hooks found")
        if a.yes:
            for url, tok in dict(seen).items():  # one call per Tidbyt
                forget_me(url, tok)
            print("Done. Running sessions: type /hooks (or restart them).")
        else:
            print("Dry run: nothing changed. Add --yes to disconnect.")
        return

    try:
        health = get(base + "/api/v1/health")
    except OSError as e:
        sys.exit(f"[tidbyt-connect] no Tidbyt at {base} ({e}). Same network? Its address is on its screen (PS → NETWORK).")
    if health.get("name") != "claude-tidbyt" or not health.get("pair"):
        sys.exit(f"[tidbyt-connect] {base} is not a Claude Tidbyt that can pair (firmware too old?)")
    log(f"found Claude Tidbyt {health.get('unit') or ''} {health.get('version')} at {base}")

    print(f"Connect '{a.host}' to the Tidbyt at {base}:")
    print(f"  {path}: Tidbyt hooks ({'every project' if a.scope == 'user' else 'this project'}), everything else kept")
    # one set of hooks per session: user scope replaces per-project ones (they would report every prompt twice)
    if a.scope == "user":
        strip_everywhere(files, False, keep=path)
    else:
        u = load(files[0]) or {}
        if found_tokens_and_urls(u):
            print(f"  note: {files[0]} already connects every project; this project needs nothing more")
            return
    drop_old_mcp(home, False)
    if not a.yes:
        before = load(path)
        after = json.loads(json.dumps(before or {}))
        strip(after)
        for ev, groups in hooks_config(base, a.host, REDACTED).items():
            after.setdefault("hooks", {}).setdefault(ev, []).extend(groups)
        show_diff(path, before, after)
        print("\nDry run: nothing changed, nothing paired. Run with --yes to pair (✕ on the Tidbyt) and write this.")
        return

    token = pair(base, a.host)
    if not get(base + "/api/v1/health", token).get("authed"):
        sys.exit("[tidbyt-connect] the new token was not accepted (removed on the Tidbyt already?)")
    if a.scope == "user":
        strip_everywhere(files, True, keep=path)
    drop_old_mcp(home, True)
    cfg = load(path) or {}
    strip(cfg)
    for ev, groups in hooks_config(base, a.host, token).items():
        cfg.setdefault("hooks", {}).setdefault(ev, []).extend(groups)
    write_json(path, cfg)
    log(f"hooks written to {path} (backup: .bak-tidbyt)")
    print(f"\nConnected '{a.host}'. New Claude Code sessions show up on the Tidbyt by themselves; "
          "sessions already open: type /hooks once.")


if __name__ == "__main__":
    main()
