#!/usr/bin/env python3
"""Connect this computer's Claude Code to a Claude Tidbyt (served by the Tidbyt at /connect.py).

Asks the Tidbyt to pair (you approve with ✕ on its controller), then writes Claude Code hooks (curl commands)
over HTTPS pinned to the Tidbyt's own key (curl --pinnedpubkey), when its firmware has one; plain HTTP otherwise
into ~/.claude/settings.json (every project) or one project's .claude/settings.local.json. Standard library
only. Never prints the token. Dry run unless --yes (--dry-run: the exact changes as a diff, key hidden, writes
nothing, doesn't pair). --remove takes every Tidbyt hook off this computer (all settings files) and removes the
computer from the Tidbyt's list. --status (read-only) lists the settings files with Tidbyt hooks, where they point,
and whether that Tidbyt answers and still knows this computer.
  curl -sk https://claude-tidbyt-2374.local/connect.py | python3 - --url https://claude-tidbyt-2374.local --yes
  … | python3 - --url https://claude-tidbyt-2374.local --dry-run   (show the changes, write nothing)
(-k: the Tidbyt signs its own certificate. What makes it safe is the pairing code: it is computed from the key this
computer saw AND the key the Tidbyt has, so a machine in the middle can't make the two codes match.)
  … | python3 - --status              (what is installed here, read-only)
  … | python3 - --remove --yes        (disconnect)
"""
import argparse, base64, difflib, hashlib, hmac, http.client, json, os, re, secrets, shlex, shutil, socket, ssl, sys, tempfile, time
import urllib.error, urllib.parse, urllib.request
from pathlib import Path

STATUS_EVENTS = ["SessionStart", "UserPromptSubmit", "Notification", "SubagentStart", "SubagentStop", "StopFailure"]
TOOL_STATUS_EVENTS = ["PreToolUse", "PostToolUse", "PostToolUseFailure", "PermissionDenied"]
# Status hooks give up connecting after 1 s (an unreachable Tidbyt costs <= 1 s per hook, not 5); decide hooks
# after 3 s (then -m holds the answer up to 300 s). --connect-timeout includes the .local name lookup.
STATUS_CONNECT_TIMEOUT, DECIDE_CONNECT_TIMEOUT = 1, 3
# Over HTTPS the connect phase includes the TLS handshake: each hook is a new curl, so a full ECDHE-ECDSA P-256
# handshake on the Tidbyt's ESP32 (~0.2-0.6 s, see docs) before the request. Give it room.
TLS_STATUS_CONNECT_TIMEOUT, TLS_DECIDE_CONNECT_TIMEOUT = 2, 4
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


def curl_tls_args(base, pin):
    """https:// with a pin → curl checks the Tidbyt's key, nothing else (-k: no CA signs a Tidbyt). Same as tb.py."""
    if not base.startswith("https://"):
        return ""
    if not pin:
        raise ValueError("an https:// Tidbyt URL needs its key pin")
    return f"-k --pinnedpubkey sha256//{pin} "


def hooks_config(base, host, token, decide_timeout=300, pin=None):
    """Same hooks as the repo's tools/tb.py: silent curl (`|| true`) so an unreachable Tidbyt never bothers you."""
    tls = curl_tls_args(base, pin)

    def h(path, timeout):
        decide = path.endswith("/decide")
        hdr = ["-H", "Content-Type: application/json", "-H", f"X-Tidbyt-Host: {host}",
               "-H", f"X-Tidbyt-Token: {token}"]
        if tls:
            ct = TLS_DECIDE_CONNECT_TIMEOUT if decide else TLS_STATUS_CONNECT_TIMEOUT
        else:
            ct = DECIDE_CONNECT_TIMEOUT if decide else STATUS_CONNECT_TIMEOUT
        cmd = (f"curl -sf {tls}--connect-timeout {ct} -m {timeout} -X POST {' '.join(shlex.quote(x) for x in hdr)} "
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


def get(url, token=None, timeout=6, pin=None):
    if url.startswith("https://"):
        st, data, _ = pinned_request(url, pin, headers={"X-Tidbyt-Token": token} if token else {}, timeout=timeout)
        if st >= 400:
            raise urllib.error.HTTPError(url, st, data.decode(errors="replace")[:160], None, None)
        return json.loads(data)
    req = urllib.request.Request(url, headers={"X-Tidbyt-Token": token} if token else {})
    return json.loads(urllib.request.urlopen(req, timeout=timeout).read())


# ---- pinned HTTPS (stdlib only; tools/tb.py loads these from this file) ----

class PinMismatch(OSError):
    pass


def _der(b, i):
    """One DER element at b[i]: (tag, content start, content end)."""
    tag, ln = b[i], b[i + 1]
    i += 2
    if ln & 0x80:
        n = ln & 0x7F
        ln = int.from_bytes(b[i:i + n], "big")
        i += n
    return tag, i, i + ln


def spki_pin(cert_der):
    """base64 SHA-256 of the certificate's SubjectPublicKeyInfo: what curl's --pinnedpubkey sha256// compares."""
    _, s, _ = _der(cert_der, 0)       # Certificate
    _, i, _ = _der(cert_der, s)       # tbsCertificate
    if cert_der[i] == 0xA0:           # [0] version
        i = _der(cert_der, i)[2]
    for _ in range(5):                # serial, signature, issuer, validity, subject
        i = _der(cert_der, i)[2]
    _, _, end = _der(cert_der, i)     # subjectPublicKeyInfo
    return base64.b64encode(hashlib.sha256(cert_der[i:end]).digest()).decode()


def pinned_request(url, pin, method="GET", body=None, headers=None, timeout=6):
    """One HTTPS request; the connection is used only if the Tidbyt's key matches `pin` (None: take any key and
    report it — pairing then proves it). Returns (status, body, pin seen)."""
    u = urllib.parse.urlparse(url)
    ctx = ssl.create_default_context()
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE  # no CA signs a Tidbyt: the pin (checked below, before any byte is sent) does
    conn = http.client.HTTPSConnection(u.hostname, u.port or 443, timeout=timeout, context=ctx)
    try:
        t0 = time.time()
        conn.connect()
        seen = spki_pin(conn.sock.getpeercert(binary_form=True))
        if pin and seen != pin:
            raise PinMismatch(f"the Tidbyt at {u.hostname} presented a different key ({seen[:12]}…, expected "
                              f"{pin[:12]}…): rotated on the Tidbyt, or someone in the middle. Connect again to pair.")
        hs_ms = (time.time() - t0) * 1000
        conn.request(method, u.path + (f"?{u.query}" if u.query else ""), body=body, headers=headers or {})
        r = conn.getresponse()
        data = r.read()
        if os.environ.get("TIDBYT_TLS_DEBUG"):
            log(f"{method} {u.path} → {r.status} (connect + TLS {hs_ms:.0f} ms)")
        return r.status, data, seen
    finally:
        conn.close()


def pair_code(pin, nc, nd):
    """The 4 digits both screens show: SHA-256("tidbyt-pair-v1|pin|nc|nd"), first 4 bytes big-endian mod 10000.
    Same as the firmware's pair_code_pinned (core/pairing.c)."""
    d = hashlib.sha256(f"tidbyt-pair-v1|{pin}|{nc}|{nd}".encode()).digest()
    return f"{int.from_bytes(d[:4], 'big') % 10000:04d}"


CODE_WAIT = 120  # seconds to wait for the code shown on the Tidbyt (typed, or written to the code file)


def read_tidbyt_code(code_file=None, wait=CODE_WAIT, say=print):
    """The 4 digits the TIDBYT shows, from the person, never from the network. In order:
      --code-file PATH   poll that file (written by whoever reads the Tidbyt's screen)
      a terminal         ask on /dev/tty (stdin is this script itself in `curl … | python3 -`)
      neither            (Claude Code's Bash tool) make a private dir, print `ENTER CODE <path>`, poll <path>
    Returns the 4 digits, or None on timeout."""
    def poll(path):
        end = time.time() + wait
        while time.time() < end:
            try:
                txt = Path(path).read_text().strip()
            except OSError:
                txt = ""
            if re.fullmatch(r"\d{4}", txt):
                return txt
            if txt and len(txt) >= 4:
                log("the code file holds something that isn't 4 digits; waiting for 4 digits")
            time.sleep(0.3)
        return None

    if code_file:
        log(f"waiting up to {wait} s for the Tidbyt's code in {code_file}")
        return poll(code_file)
    try:
        tty = open("/dev/tty", "r+")
    except OSError:
        tty = None
    if tty:
        with tty:
            for _ in range(3):
                tty.write("Type the 4-digit code the TIDBYT shows (look at its screen), then Enter: ")
                tty.flush()
                txt = tty.readline().strip()
                if re.fullmatch(r"\d{4}", txt):
                    return txt
                tty.write("  that's not 4 digits.\n")
        return None
    d = tempfile.mkdtemp(prefix="tidbyt-code-")  # mode 700: only this user can write the answer
    path = os.path.join(d, "code")
    try:
        say(f"ENTER CODE {path}")
        say("(Ask the person: \"What 4-digit code does the Tidbyt show?\" and write their answer to that file. "
            "Never guess it.)")
        sys.stdout.flush()
        return poll(path)
    finally:
        shutil.rmtree(d, ignore_errors=True)


def pair_pinned(base, name, wait=75, say=print, code_file=None):
    """Pair over HTTPS, binding the code to the key this computer sees. Returns (token, pin). Never prints the token.
      1. learn the key (any key, for now) from the TLS handshake
      2. commit to a random nonce nc (send only its SHA-256), get the Tidbyt's nonce nd
      3. reveal nc; the TIDBYT computes the code from ITS key + nc + nd and shows it; this computer computes it from
         the key IT saw (and doesn't show it)
      4. the person reads the code off the Tidbyt into this computer: equal → the key we saw is the Tidbyt's.
         Different → someone in between presented their own key: stop, send nothing, write nothing.
      5. only then wait for ✕ and take the token, over a connection with that same key."""
    st, data, pin = pinned_request(base + "/api/v1/health", None)
    if st != 200:
        raise OSError(f"health over HTTPS: HTTP {st}")
    nc = secrets.token_hex(16)
    commit = hashlib.sha256(nc.encode()).hexdigest()
    hdr = {"Content-Type": "application/json"}
    st, data, _ = pinned_request(base + "/api/v1/pair", pin, "POST", json.dumps({"name": name, "commit": commit}).encode(), hdr)
    if st != 202:
        sys.exit(f"[tidbyt-connect] the Tidbyt refused to pair: HTTP {st} {data.decode(errors='replace')[:160]}")
    r = json.loads(data)
    pid, nd = r.get("pair_id", ""), r.get("nonce", "")
    if not re.fullmatch(r"[0-9a-f]{16}", pid) or not re.fullmatch(r"[0-9a-f]{32}", nd):
        sys.exit("[tidbyt-connect] the Tidbyt's answer is malformed: not pairing")
    mine = pair_code(pin, nc, nd)  # never printed: the person must bring the Tidbyt's code here, not the other way
    st, data, _ = pinned_request(f"{base}/api/v1/pair/{pid}", pin, "POST", json.dumps({"reveal": nc}).encode(), hdr)
    if st != 200:
        sys.exit(f"[tidbyt-connect] pairing failed at the reveal: HTTP {st} {data.decode(errors='replace')[:160]}")

    def withdraw(why):
        try:
            pinned_request(f"{base}/api/v1/pair/{pid}", pin, "DELETE", None, hdr, timeout=4)
        except OSError:
            pass
        sys.exit(why)

    yes, no = r.get("yes", "✕"), r.get("no", "○")
    say(f"\nThe Tidbyt shows: CONNECT {name.upper()}?  CODE ????  (TLS)\n"
        f"Read the 4-digit CODE off the Tidbyt's screen and give it to this computer. If they match, press {yes} on "
        f"the controller as well ({no} refuses).\n")
    log(f"pairing over HTTPS; the key this computer sees has pin {pin}; waiting for the code shown on the Tidbyt")
    typed = read_tidbyt_code(code_file, say=say)
    if typed is None:
        withdraw("[tidbyt-connect] no code from the Tidbyt's screen in time: nothing written. Press "
                 f"{no} on the Tidbyt and run again.")
    if not hmac.compare_digest(typed, mine):
        log("the code from the Tidbyt's screen does NOT match the code for the key this computer sees")
        withdraw("[tidbyt-connect] STOP: the code on the Tidbyt is not the code this computer expects. Someone may be "
                 "impersonating your Tidbyt on this network (presenting their own key). Nothing was written and no key "
                 f"was sent. Press {no} on the Tidbyt. If you mistyped, run again.")
    log("the Tidbyt's code matches: the key this computer sees is the Tidbyt's own")
    say(f"Code matches. Press {yes} on the Tidbyt if you haven't. Waiting up to {r.get('expires_s', 60)} s…", )
    end = time.time() + wait
    while time.time() < end:
        try:
            st, data, _ = pinned_request(f"{base}/api/v1/pair/{pid}", pin)
        except PinMismatch:
            raise
        except OSError as e:
            log(f"poll failed ({e}); retrying")
            time.sleep(1)
            continue
        if st != 200:
            sys.exit(f"[tidbyt-connect] pairing lost (HTTP {st}): run again")
        s = json.loads(data)
        if s.get("state") == "approved":
            log("approved on the Tidbyt: this computer has its own token now (not shown), pinned to the Tidbyt's key")
            return s["token"], pin
        if s.get("state") in ("denied", "expired"):
            sys.exit(f"[tidbyt-connect] not connected: {s['state']} on the Tidbyt")
        time.sleep(1)
    sys.exit("[tidbyt-connect] timed out waiting for ✕ on the Tidbyt")


def https_base(base, health):
    """The https:// address of the Tidbyt at `base` when its firmware serves HTTPS (health "https": port), else None."""
    port = health.get("https") or 0
    if not port:
        return None
    u = urllib.parse.urlparse(base)
    if u.scheme == "https":
        return base
    return f"https://{u.hostname}" + ("" if port == 443 else f":{port}")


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


def pinned_hosts(files):
    """{hostname: pin} for every Tidbyt this computer already reaches over pinned HTTPS (its hooks say so)."""
    out = {}
    for f in files:
        cfg = load(f) or {}
        for gs in (cfg.get("hooks") or {}).values():
            for g in gs:
                for h in g.get("hooks", []):
                    c = h.get("command", "") if isinstance(h, dict) else ""
                    m = re.search(r"--pinnedpubkey sha256//([A-Za-z0-9+/=]{44})", c)
                    u = re.search(r"'?(https://[^ /']+)/hooks", c)
                    if is_tidbyt(h) and m and u:
                        out.setdefault(urllib.parse.urlparse(u.group(1)).hostname, m.group(1))
    return out


HTTPS_WAIT = int(os.environ.get("TIDBYT_HTTPS_WAIT", "30"))  # a Tidbyt that just booted starts HTTPS within ~10 s


def found_pin(cfg, url):
    """The key pin the hooks for `url` carry (--pinnedpubkey sha256//…), or None."""
    for gs in (cfg.get("hooks") or {}).values():
        for g in gs:
            for h in g.get("hooks", []):
                c = h.get("command", "") if isinstance(h, dict) else ""
                if is_tidbyt(h) and url + "/hooks" in c:
                    m = re.search(r"--pinnedpubkey sha256//([A-Za-z0-9+/=]{44})", c)
                    if m:
                        return m.group(1)
    return None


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


def forget_me(url, token, pin=None):
    hdr = {"Content-Type": "application/json", "X-Tidbyt-Token": token}
    try:
        if url.startswith("https://"):
            if not pin:
                log(f"not sending the key to {url} without its pin; remove this computer on its Admin page")
                return
            st, _, _ = pinned_request(url + "/api/v1/computers/forget", pin, "POST", b'{"self":true}', hdr, timeout=5)
            if st >= 400:
                raise urllib.error.HTTPError(url, st, "", None, None)
        else:
            urllib.request.urlopen(urllib.request.Request(url + "/api/v1/computers/forget", data=b'{"self":true}',
                                                          method="POST", headers=hdr), timeout=5)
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
        pins = {url: found_pin(cfg, url) for url, _ in pairs}
        n = sum(1 for gs in (cfg.get("hooks") or {}).values() for g in gs for h in g.get("hooks", []) if is_tidbyt(h))
        if not n:
            continue
        print(f"  {f}: {n} Tidbyt hook(s)")
        for url, tok in pairs:
            found.append(url)
            try:
                if url.startswith("https://") and not pins.get(url):
                    print(f"    → {url}: https without a key pin: not checked (connect again)")
                    continue
                h = get(url + "/api/v1/health", tok, timeout=4, pin=pins.get(url))
                unit = h.get("unit") or "a Claude Tidbyt"
                known = "knows this computer" if h.get("authed") else "does NOT know this computer any more (removed there): run --remove"
                link = "HTTPS, key pinned" if url.startswith("https://") else "plain HTTP"
                print(f"    → {url}: {unit} answers, {known} ({link})")
            except PinMismatch as e:
                print(f"    → {url}: {e}")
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
    p.add_argument("--http", action="store_true", help="plain HTTP even if the Tidbyt has HTTPS (not recommended)")
    p.add_argument("--code-file", help="read the code shown on the Tidbyt from this file (default: ask on the terminal, "
                                        "or print ENTER CODE <path> and wait for it there)")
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
        pins = {}
        for f in files:
            cfg = load(f) or {}
            for url, _ in found_tokens_and_urls(cfg):
                pins[url] = pins.get(url) or found_pin(cfg, url)
        seen = strip_everywhere(files, a.yes)
        drop_old_mcp(home, a.yes)
        if not seen:
            print("  no Tidbyt hooks found")
        if a.yes:
            for url, tok in dict(seen).items():  # one call per Tidbyt
                forget_me(url, tok, pins.get(url))
            print("Done. Running sessions: type /hooks (or restart them).")
        else:
            print("Dry run: nothing changed. Add --yes to disconnect.")
        return

    try:
        if base.startswith("https://"):
            st, data, _ = pinned_request(base + "/api/v1/health", None)  # public facts only; nothing sent
            health = json.loads(data)
        else:
            health = get(base + "/api/v1/health")
    except OSError as e:
        sys.exit(f"[tidbyt-connect] no Tidbyt at {base} ({e}). Same network? Its address is on its screen (PS → NETWORK).")
    if health.get("name") != "claude-tidbyt" or not health.get("pair"):
        sys.exit(f"[tidbyt-connect] {base} is not a Claude Tidbyt that can pair (firmware too old?)")
    log(f"found Claude Tidbyt {health.get('unit') or ''} {health.get('version')} at {base}")
    hb = https_base(base, health) if health.get("pinned_pair") else None
    known = pinned_hosts(files).get(urllib.parse.urlparse(base).hostname)
    if known and (a.http or not hb):
        # This computer already trusts this Tidbyt's key. A Tidbyt that now answers "no HTTPS" over plain HTTP is
        # either restarting (HTTPS starts a few seconds after boot) or someone pretending: never fall back to HTTP.
        if a.http:
            sys.exit("[tidbyt-connect] this computer is connected to that Tidbyt over pinned HTTPS: not going back to "
                     "plain HTTP. Run --remove first if you really mean it.")
        end = time.time() + HTTPS_WAIT
        while not hb and time.time() < end:
            log("the Tidbyt answers without HTTPS, but this computer has its key: waiting (restarting?)")
            time.sleep(2)
            try:
                health = get(base + "/api/v1/health")
                hb = https_base(base, health) if health.get("pinned_pair") else None
            except OSError:
                pass
        if not hb:
            sys.exit("[tidbyt-connect] STOP: this computer knows that Tidbyt's HTTPS key, but whatever answers at "
                     f"{base} offers no HTTPS. It may still be starting up (try again in a minute), or something on "
                     "the network is impersonating it. Not falling back to plain HTTP; nothing was sent or written.")
    if hb and not a.http:
        if hb != base:
            log(f"the Tidbyt has HTTPS: using {hb} (hooks pinned to its key)")
        base = hb
    elif base.startswith("https://"):
        sys.exit("[tidbyt-connect] this Tidbyt can't pair over HTTPS (firmware too old?): use its http:// address")
    else:
        log("plain HTTP: anyone on this WiFi can read the key and the hooks" + (" (--http)" if a.http else
            " (this Tidbyt's firmware has no HTTPS)"))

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
        for ev, groups in hooks_config(base, a.host, REDACTED, pin="PIN-LEARNED-WHEN-PAIRING-AAAAAAAAAAAAAAAAAAA=").items():
            after.setdefault("hooks", {}).setdefault(ev, []).extend(groups)
        show_diff(path, before, after)
        print("\nDry run: nothing changed, nothing paired. Run with --yes to pair (✕ on the Tidbyt) and write this.")
        return

    pin = None
    if base.startswith("https://"):
        try:
            token, pin = pair_pinned(base, a.host, code_file=a.code_file)
        except PinMismatch as e:
            sys.exit(f"[tidbyt-connect] STOP: {e}")
        except OSError as e:
            sys.exit(f"[tidbyt-connect] pairing over HTTPS failed: {e}")
    else:
        token = pair(base, a.host)
    if not get(base + "/api/v1/health", token, pin=pin).get("authed"):
        sys.exit("[tidbyt-connect] the new token was not accepted (removed on the Tidbyt already?)")
    # Only now (the code from the Tidbyt's screen matched AND you pressed ✕): this computer's older keys for the same
    # Tidbyt (e.g. its plain-HTTP connection) are retired, over the verified pinned link.
    old = []
    host = urllib.parse.urlparse(base).hostname
    for f in files:
        cfg = load(f) or {}
        old += [t for u, t in found_tokens_and_urls(cfg) if urllib.parse.urlparse(u).hostname == host and t != token]
    if a.scope == "user":
        strip_everywhere(files, True, keep=path)
    drop_old_mcp(home, True)
    cfg = load(path) or {}
    strip(cfg)
    for ev, groups in hooks_config(base, a.host, token, pin=pin).items():
        cfg.setdefault("hooks", {}).setdefault(ev, []).extend(groups)
    write_json(path, cfg)
    log(f"hooks written to {path} (backup: .bak-tidbyt)" + (f", HTTPS pinned to {pin}" if pin else ", plain HTTP"))
    for t in dict.fromkeys(old):  # over the pinned link: the old key never travels in plain HTTP again
        log("retiring this computer's older key on the Tidbyt (it was replaced by the new one)")
        forget_me(base, t, pin)
    print(f"\nConnected '{a.host}'. New Claude Code sessions show up on the Tidbyt by themselves; "
          "sessions already open: type /hooks once.")


if __name__ == "__main__":
    main()
