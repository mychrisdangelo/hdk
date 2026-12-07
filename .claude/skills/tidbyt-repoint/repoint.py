#!/usr/bin/env python3
"""Point every Claude Code connection to the Tidbyt at its current address.

Standalone (stdlib only, no repo needed) so the skill folder can be copied to ~/.claude/skills on any Mac.
Finds Tidbyt hooks (X-Tidbyt-Host) and the Tidbyt MCP server in:
  ~/.claude/settings.json, ~/.claude.json (user + per-project MCP servers), and for every project Claude Code
  knows: <project>/.claude/settings.json, settings.local.json, .mcp.json.
Rewrites only their base URL. Dry run by default; --yes writes (a .bak-tidbyt copy first). Never prints the token.

  repoint.py                       → http://claude-tidbyt.local (the name follows the Tidbyt if its IP changes)
  repoint.py --to 192.168.4.97     → an IP read off the Tidbyt's screen (PS → NETWORK), for networks without mDNS
"""
import argparse, json, logging, os, re, shutil, sys, tempfile, urllib.request
from pathlib import Path
from urllib.parse import urlparse

log = logging.getLogger("repoint")
DEFAULT = "http://claude-tidbyt.local"
BRIDGE_PORT = 8064  # USB bridge (127.0.0.1:8064) entries are left alone: they follow the cable, not the network


def is_bridge(base: str) -> bool:
    u = urlparse(base)
    return u.hostname in ("127.0.0.1", "localhost", "::1") and u.port == BRIDGE_PORT


def hook_base(h: dict):
    """(base, token) of a Tidbyt hook (curl command or older http hook), else None."""
    if not isinstance(h, dict):
        return None
    if "X-Tidbyt-Host" in (h.get("headers") or {}):
        m = re.match(r"(https?://[^/]+)", h.get("url", ""))
        return (m.group(1), (h.get("headers") or {}).get("X-Tidbyt-Token", "")) if m else None
    cmd = h.get("command", "")
    if "X-Tidbyt-Host:" not in cmd:
        return None
    m = re.search(r"(https?://[^/' ]+)/hooks", cmd)
    t = re.search(r"X-Tidbyt-Token: ([^'\"]+)", cmd)
    return (m.group(1), t.group(1) if t else "") if m else None


def mcp_is_tidbyt(name: str, srv: dict) -> bool:
    return isinstance(srv, dict) and srv.get("url", "").endswith("/mcp") and (
        name == "tidbyt" or "X-Tidbyt-Token" in (srv.get("headers") or {}))


def check(base: str, token: str) -> None:
    """The target must be a Claude Tidbyt that accepts this Mac's token."""
    req = urllib.request.Request(base + "/api/v1/health", headers={"X-Tidbyt-Token": token} if token else {})
    try:
        h = json.loads(urllib.request.urlopen(req, timeout=6).read())
    except OSError as e:
        sys.exit(f"[repoint] ERROR: no Tidbyt answering at {base} ({e}). Is it on this network? Read its address on "
                 f"the Tidbyt (PS → NETWORK) and pass --to <ip>.")
    if h.get("name") != "claude-tidbyt":
        sys.exit(f"[repoint] ERROR: {base} is not a Claude Tidbyt")
    if token and not h.get("authed"):
        sys.exit(f"[repoint] ERROR: the Tidbyt at {base} doesn't accept this Mac's token (re-flashed or a different "
                 f"Tidbyt?): reconnect with tidbyt-connect instead")
    log.info("found Claude Tidbyt %s at %s (token %s)", h.get("version", "?"), base, "accepted" if token else "not checked")


def write_json(path: Path, data: dict) -> None:
    shutil.copy2(path, path.with_name(path.name + ".bak-tidbyt"))
    fd, tmp = tempfile.mkstemp(dir=path.parent, prefix=path.name + ".")
    with os.fdopen(fd, "w") as f:
        json.dump(data, f, indent=2)
        f.write("\n")
    os.chmod(tmp, path.stat().st_mode & 0o777)
    os.replace(tmp, path)  # atomic: Claude Code rewrites ~/.claude.json often


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--to", default=DEFAULT, help="new address: a name or IP, with or without http:// (default %(default)s)")
    p.add_argument("--yes", action="store_true", help="write the changes (default: show them only)")
    p.add_argument("--home", default=str(Path.home()), help=argparse.SUPPRESS)  # tests
    p.add_argument("--project", action="append", default=[], help="extra project dir to check (default: cwd + known projects)")
    a = p.parse_args()
    logging.basicConfig(level=logging.INFO, format="%(asctime)s [repoint] %(levelname)s %(message)s", datefmt="%H:%M:%S")
    new = a.to if "://" in a.to else "http://" + a.to
    new = new.rstrip("/")
    home = Path(a.home)
    claude_json = home / ".claude.json"
    cj = json.loads(claude_json.read_text()) if claude_json.exists() else {}
    projects = {str(Path(x).resolve()) for x in [os.getcwd(), *a.project, *(cj.get("projects") or {}).keys()]}

    changes, token = [], ""  # (path, data, description)

    # Hooks in settings files
    files = [home / ".claude" / "settings.json"]
    for pr in sorted(projects):
        files += [Path(pr) / ".claude" / "settings.json", Path(pr) / ".claude" / "settings.local.json"]
    for f in files:
        try:
            data = json.loads(f.read_text()) if f.exists() else None
        except (ValueError, OSError) as e:
            log.warning("skip %s: %s", f, e)
            continue
        if not data:
            continue
        n, olds = 0, set()
        for groups in (data.get("hooks") or {}).values():
            for g in groups:
                for h in g.get("hooks", []):
                    hb = hook_base(h)
                    if not hb or is_bridge(hb[0]) or hb[0] == new:
                        continue
                    old, tok = hb
                    token = token or tok
                    if "command" in h:
                        h["command"] = h["command"].replace(old + "/", new + "/")
                    if "url" in h:
                        h["url"] = h["url"].replace(old + "/", new + "/")
                    n += 1
                    olds.add(old)
        if n:
            changes.append((f, data, f"{n} hooks: {', '.join(sorted(olds))} → {new}"))

    # MCP servers: ~/.claude.json (user scope + per-project local scope) and <project>/.mcp.json
    def fix_mcp(servers: dict, where: str) -> list:
        out = []
        nonlocal token
        for name, srv in (servers or {}).items():
            if mcp_is_tidbyt(name, srv) and not srv["url"].startswith(new + "/"):
                old = srv["url"]
                token = token or (srv.get("headers") or {}).get("X-Tidbyt-Token", "")
                srv["url"] = new + "/mcp"
                out.append(f"MCP '{name}' ({where}): {old} → {srv['url']}")
        return out
    desc = fix_mcp(cj.get("mcpServers"), "user")
    for pr, pv in (cj.get("projects") or {}).items():
        desc += fix_mcp(pv.get("mcpServers"), f"project {pr}")
    if desc:
        changes.append((claude_json, cj, "; ".join(desc)))
    for pr in sorted(projects):
        f = Path(pr) / ".mcp.json"
        if f.exists():
            try:
                data = json.loads(f.read_text())
            except ValueError:
                continue
            d = fix_mcp(data.get("mcpServers"), str(f))
            if d:
                changes.append((f, data, "; ".join(d)))

    if not changes:
        log.info("nothing to change: no Tidbyt connections found, or all already at %s (checked %d settings files, "
                 "%d projects)", new, len(files), len(projects))
        print(f"Nothing to change (already {new}, or not connected: use tidbyt-connect).")
        return
    check(new, token)
    for path, _, d in changes:
        print(f"{path}\n    {d}")
    if not a.yes:
        print("\nNot written. Re-run with --yes to apply.")
        log.info("dry run: %d file(s) would change", len(changes))
        return
    for path, data, _ in changes:
        write_json(path, data)
        log.info("updated %s (backup .bak-tidbyt)", path)
    print("\nDone. Running sessions: type /hooks to reload hooks; restart them (or /mcp → reconnect) for the MCP server.")


if __name__ == "__main__":
    main()
