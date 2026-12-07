#!/usr/bin/env python3
"""Connect this computer's Claude Code to a Claude Tidbyt (served by the Tidbyt at /connect.py).

Asks the Tidbyt to pair (you approve with ✕ on its controller), then writes Claude Code hooks (curl commands)
into a settings file. Standard library only. Never prints the token. Dry run unless --yes.
  curl -s http://claude-tidbyt.local/connect.py | python3 - --url http://claude-tidbyt.local --yes
  … | python3 - --remove --yes        (disconnect)
"""
import argparse, json, os, shlex, shutil, socket, sys, tempfile, time, urllib.error, urllib.request
from pathlib import Path

STATUS_EVENTS = ["SessionStart", "UserPromptSubmit", "Notification", "SubagentStart", "SubagentStop"]
TOOL_STATUS_EVENTS = ["PreToolUse", "PostToolUse", "PostToolUseFailure"]


def log(msg):
    print(f"[tidbyt-connect] {msg}", file=sys.stderr, flush=True)


def hooks_config(base, host, token, decide_timeout=300):
    """Same hooks as the repo's tools/tb.py: silent curl (`|| true`) so an unreachable Tidbyt never bothers you."""
    def h(path, timeout):
        hdr = ["-H", "Content-Type: application/json", "-H", f"X-Tidbyt-Host: {host}",
               "-H", f"X-Tidbyt-Token: {token}"]
        cmd = (f"curl -sf -m {timeout} -X POST {' '.join(shlex.quote(x) for x in hdr)} --data-binary @- "
               f"{shlex.quote(base + path)} || true")
        return {"type": "command", "command": cmd, "timeout": timeout + 2}
    hooks = {ev: [{"hooks": [h("/hooks", 5)]}] for ev in STATUS_EVENTS}
    for ev in TOOL_STATUS_EVENTS:
        hooks[ev] = [{"matcher": "*", "hooks": [h("/hooks", 5)]}]
    hooks["PreToolUse"].append({"matcher": "AskUserQuestion", "hooks": [h("/hooks/decide", decide_timeout)]})
    hooks["PermissionRequest"] = [{"matcher": "*", "hooks": [h("/hooks/decide", decide_timeout)]}]
    hooks["Stop"] = [{"hooks": [h("/hooks/decide", decide_timeout)]}]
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
          f"If the code matches, press ✕ on the controller (○ refuses). Waiting up to {r.get('expires_s', 60)} s…\n",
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


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--url", default="http://claude-tidbyt.local")
    p.add_argument("--scope", choices=["user", "local"], default="user",
                   help="user = every project on this computer; local = this project only")
    p.add_argument("--dir", default=os.getcwd(), help="project directory for --scope local")
    p.add_argument("--host", default=socket.gethostname().split(".")[0], help="name shown on the Tidbyt")
    p.add_argument("--yes", action="store_true", help="pair and write (default: dry run)")
    p.add_argument("--remove", action="store_true", help="remove the Tidbyt hooks from that settings file")
    p.add_argument("--home", default=str(Path.home()), help=argparse.SUPPRESS)  # tests
    a = p.parse_args()
    base = a.url.rstrip("/")
    home = Path(a.home)
    path = home / ".claude" / "settings.json" if a.scope == "user" else Path(a.dir) / ".claude" / "settings.local.json"
    cfg = json.loads(path.read_text()) if path.exists() and path.read_text().strip() else {}
    old = strip(cfg)

    if a.remove:
        print(f"{path}: {old} Tidbyt hook(s) {'removed' if a.yes else 'would be removed'}")
        if a.yes and old:
            write_json(path, cfg)
            log("hooks removed; this computer's sessions stop showing on the Tidbyt")
        cj = home / ".claude.json"  # older versions also added an MCP server: drop it
        try:
            data = json.loads(cj.read_text())
            if (data.get("mcpServers") or {}).get("tidbyt", {}).get("url", "").endswith("/mcp"):
                print(f"{cj}: old Tidbyt MCP server {'removed' if a.yes else 'would be removed'}")
                if a.yes:
                    del data["mcpServers"]["tidbyt"]
                    write_json(cj, data)
        except (OSError, ValueError, AttributeError):
            pass
        return

    try:
        health = get(base + "/api/v1/health")
    except OSError as e:
        sys.exit(f"[tidbyt-connect] no Tidbyt at {base} ({e}). Same network? Its address is on its screen (PS → NETWORK).")
    if health.get("name") != "claude-tidbyt" or not health.get("pair"):
        sys.exit(f"[tidbyt-connect] {base} is not a Claude Tidbyt that can pair (firmware too old?)")
    log(f"found Claude Tidbyt {health.get('version')} at {base}")

    n_new = sum(len(g["hooks"]) for gs in hooks_config(base, a.host, "x").values() for g in gs)
    print(f"{path}\n  {'replace ' + str(old) + ' old Tidbyt hook(s), ' if old else ''}add {n_new} Tidbyt hooks "
          f"(curl to {base}, as '{a.host}', with this computer's own token)\n  everything else in the file is kept"
          )
    if not a.yes:
        print("\nDry run: nothing changed. Re-run with --yes to pair and connect.")
        return

    token = pair(base, a.host)
    if not get(base + "/api/v1/health", token).get("authed"):
        sys.exit("[tidbyt-connect] the new token was not accepted (removed on the Tidbyt already?)")
    for ev, groups in hooks_config(base, a.host, token).items():
        cfg.setdefault("hooks", {}).setdefault(ev, []).extend(groups)
    write_json(path, cfg)
    log(f"hooks written to {path} (backup: .bak-tidbyt)")
    print(f"\nConnected '{a.host}' to the Tidbyt. Running sessions: type /hooks once. New sessions connect by themselves.")


if __name__ == "__main__":
    main()
