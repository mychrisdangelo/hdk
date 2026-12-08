# Claude Tidbyt — planning

> A 10-foot, big-pixel console for Claude Code. The Tidbyt shows what every
> Claude Code session on your network is doing and lets you approve, deny,
> pick and continue from the couch with a PS5 DualSense.

Living doc. Update with the `tidbyt-docs` skill after each milestone.
Companions: [`docs/architecture.html`](docs/architecture.html) (how it fits together) ·
[`docs/presentation.html`](docs/presentation.html) (product overview, deep dive, quiz).

---

## 0. North star (set 2026-12-06)

**Drive Claude Code from the couch: one Tidbyt + one DualSense showing and controlling *multiple sessions on multiple computers*, via the device's HTTP API.** Everything else (Diagnostics beyond Controller, Arcade) is parked until this works end-to-end.

Implications:
- Multi-computer ⇒ the device must be reachable over the network: **device WiFi at home**; at work, the USB-tether **bridge can optionally listen on the LAN** and relay for other machines (subject to corporate network policy).
- Build order: hooks + multi-session model in `core/` (proven on the simulator with many concurrent sessions) → USB tether (+ optional LAN relay) → device WiFi. Spike S1's WiFi coexistence test is back on the critical path for home use.

## 0b. Your requests (running catalogue — newest last; tick when done)

Every ask from the conversation lands here so nothing gets lost. Status: ✅ done · 🔨 in progress · 💬 proposed, waiting for your go · 📌 later · ❌ dropped · 💤 parked.

### Where we stopped (2026-12-07, end of night)

Both units run **9ab55b2** on `spike/s1-bluepad32` (2374 on USB `/dev/cu.usbserial-110`, Joy-Con, `brg`; 2478 on WiFi 192.168.4.96, DualSense). Pick up here:

1. ✅ (fixed 2026-12-07, see log) ~~**Fix the bridge security findings first**~~ (`/security-review`, 2026-12-07, both verified 8/10, both in `tools/bridge.py` + the device's "USB = trusted" rule `shell.c:403` / `auth.c:18`):
   - **`--relay` = no auth for the whole LAN.** Relayed requests reach the device as trusted USB frames, so any LAN host can `POST /api/v1/answer`, `/api/v1/input` (✕ + R2 = ALWAYS), `/api/v1/say`, `/api/v1/wifi` without a token. Fix: a "relayed/untrusted" flag in the tether frame for non-loopback clients → device sets `trusted=false`; until then refuse non-loopback clients. Don't use `--relay` meanwhile.
   - **Any web page can approve permissions through 127.0.0.1:8064** (no Origin/Host/Content-Type checks; `text/plain` no-cors POSTs need no preflight; DNS rebinding can read `/api/v1/state`). Fix: allow only `Host: 127.0.0.1|localhost:<port>`, reject foreign `Origin`, require `Content-Type: application/json` on POST.
   - Not reported (6/10): mDNS spoofing of `claude-tidbyt-XXXX.local` can answer `/hooks/decide` with allow + `updatedInput` → the HTTPS branch below is the fix.
2. 🔨 **HTTPS with a pinned key** — branch `feat/https-pinned` (04b5003, from bff787f), pushed, **not merged, not flashed**. Device EC P-256 key + self-signed cert, HTTPS on 443 beside HTTP 80, pairing code derived from the key + both sides' nonces (MITM → codes differ), hooks `curl -k --pinnedpubkey`, "HTTPS only" switch, "New key…" (RESET EVERYTHING also rotates). Sim-tested incl. a fake-key impostor. Before merging: run `/security-review` on that branch, merge, flash, then measure (health `tls`: handshake ms avg/max, PSRAM per connection, internal heap ≈25 KB left est.). Main risk: +0.3–1 s per tool call (each hook = a new TLS handshake); connection slots drop to 5+5 until HTTPS only.
3. 💬 **Waiting for your go:** USB hardening (bridge tied to the device MAC, signed replies, `connect --usb-only`); SAY deck UI; "○ on home says THIS IS HOME"; remember names across restarts + age-out; hash computer tokens; rename "bridge"; hold-to-repeat; watch-only Tidbyts; RESET EVERYTHING should also wipe settings + the Tidbyt name (today it keeps them; offered); maybe rename THAT'S ALL → I'M DONE.
4. **You:** rerun `python3 tools/tb.py connect --scope user` (then `--yes`) on this Mac, and `/hooks` / reconnect the MacBook Pro, so hooks carry branch + title and mid-turn "⏺" lines reach READ.
5. **Docs:** `docs/architecture.html` + `docs/presentation.html` are behind (About, PRISM, Settings, NAME, READ exchange, web remote, HTTPS) — run skill `tidbyt-docs`.

### Open now (reconciled with the code + git log, 2026-12-06)

What is genuinely left. Everything else in this section is done, dropped or parked.

1. **Hardware checks (need your hands):** a DualSense press answering a real prompt end to end; Switch Pro + one Joy-Con (pair, Home = one press, A/B feel, layout survives reboot, player LEDs, reconnect); WiFi + BT together under load (`pad_hz` / max gap while hooks stream, HTTP RTT); the frame-pacer gains measured on the device (`frames_*`, `flip_us_max`); `AskUserQuestion` with a real interactive Claude session.
2. **WiFi day-2:** Forget WiFi in the menu, captive-portal pop-up, reconnect UI, a stable setup password per unit, a real join from a phone over the setup network, heap watch over hours.
3. **Two Tidbyts on one LAN:** unit 2 is flashed and running this build (panel order `brg`), but both still answer as `claude-tidbyt.local`: each unit needs its own name. (Unit identity / WiFi modes are being worked on in parallel: not done.)
4. **Interactive session screen** (watchOS model: underline → ✕ opens a screen → ○ back): mode picker from the footer, background-shell list, a details screen for the full command; prompt + question screens in the same terminal style.
5. **One controller per Claude session** (several pads paired, each bound to a session: lightbar, presses, rumble).
6. **Flash over WiFi (OTA)** with rollback, then the supervisor partition (§4d).
7. **Token count + thinking/effort** on the spinner line (not in hooks; needs the transcript).
8. **Memory & performance budget:** heap floor checked by device tests, firmware-size line in `tb.py build`, stack high-water marks (shell stack has only ~2.3 KB of 10 KB free), frame-time budget.
9. **Production hardening:** `/api/v1/input` off in production builds; computer tokens stored hashed (today: plain in NVS); TLS pinning later.
10. Smaller: QR code on the network screen; animations / idle screensaver; bridge `--relay` for other computers at work; check whether the terminal also shows its prompt while the Tidbyt holds one; arm64 `cmake` for PlatformIO; CI running `native` + `sim`; Switch 2 pads (blocked: no Bluepad32 support).

Being changed right now by other agents (don't treat as done): hooks (+ terminal-like DONE · NEXT? via asyncRewake), unit identity / WiFi modes + the one-page setup/teardown home page, test infrastructure. DUSTRUN (racing game) is merged.

**Controller & navigation**
- ✅ Prompt buttons get a focus underline; ←/→ move it, ✕ presses it (permission prompt). 📌 Same focus model on every screen.
- ✅ PS button = real **Home**: list of Claude sessions + apps (Controller test, future apps); ↑/↓ + ✕ to open, ○ back.
- ✅ Switch sessions with L1/R1 (PS5 "tabs") and ←/→ on the session screen.
- ✅ ○ = Esc: while Claude works → STOPPING, stops at the next step (`continue:false`); on a prompt → "no, and stop" (deny + `interrupt`). PS leaves a prompt unanswered. Verified with real Claude Code (sim + device), with a △ control run.
- ✅ Quick replies when Claude finishes, **without arming** (user: "□ arming is weird, behave like the terminal"; rebuilt 2026-12-06): Claude always stops at once; a second Stop hook (`asyncRewake`) long-polls `POST /hooks/next`. Every finished session shows a green ✕ by DONE → DONE - NEXT? (KEEP GOING · RUN THE TESTS · COMMIT IT · EXPLAIN · THAT'S ALL) → the hook prints "The user replied from the Tidbyt: …" to stderr and exits 2 → Claude wakes with it. □ arms nothing now. Details + limits under **Hooks** below. 📌 Verify by hand in an interactive session (the `-p` e2e can't: `-p` kills background hooks at teardown).
- ✅ Switch mode from a prompt: Claude Code already offers it (setMode acceptEdits on file writes) → the button says EDITS. Verified with real Claude: the next edit doesn't ask.
- ✅ Less dense lines 2–3 (user): Claude Code already sends a short summary for Bash (`tool_input.description`, e.g. "Run unit tests"). Session screen shows it; permission prompt shows it on line 2 and the real command on line 3 (machine moves into the header). 📌 Later: details screen (✕ on the line → full command/prompt), summaries for other tools.
- ✅ Choose the spinner word: `/tidbyt-focus tests` names what a session is working on (replaces WHIRRING etc.), readable from across the room.
- ✅ Session **nickname** (user's word, 2026-12-07; was "word" / "focus"): edit in place on the web page (Sessions section, with details: repo, branch, folder, Claude's title, state, last heard), on the device (PS → session → NICKNAME: repo / branch / words) or `/tidbyt-nickname`. Automatic identity with no model call: the SessionStart / UserPromptSubmit hooks add the git branch (.git/HEAD) and Claude Code's own AI title (transcript `ai-title`), shown as REPO:BRANCH @ MACHINE - TITLE.
- ✅ Pairing UX on screen for new controllers: the PAIR CONTROLLER app (searches only while open, △ △ forgets all) + the power-on PAIR? window with a 30 s countdown (only shown on a unit that never paired).
- ✅ **Left stick navigates like the d-pad** on every controller (a sideways Joy-Con has no d-pad): dominant axis, dead zone + hysteresis, one press per flick (`padmap_stick_dirs`).
- 💤 (backburner, user 2026-12-06) **Update the Tidbyt over the network ("hypervisor-like")** — "an operating system that can be updated in place over http… I think that would mean the OS has to have its own flashing ability - that seems hard so feel free to put this on the backburner". Research done (full report: `docs/research/ota.md`). Findings: the ESP32 flashes itself as standard (ESP-IDF OTA: write the idle app slot, switch, reboot); our partition table already has two ~4 MB app slots + otadata. **Phase 1** (~2–3 days, one USB flash to enable bootloader rollback): streaming `POST /api/v1/ota` (today's handler buffers ≤ 1 MB), token + ✕ confirm on the Tidbyt + progress screen, new build marks itself good after panel/shell/NVS/HTTP are up (else rolls back), `tb.py deploy --wifi`; ~10–30 s per update. **Phase 2** (~4–6 days, one USB repartition with backup + your OK): ~1.25 MB recovery app in a factory partition (WiFi + setup + OTA + USB, no BT/Claude), boot-loop counter → recovery, signed images without secure boot, a LittleFS partition for data (fonts, levels, web page). **Partial updates:** native C modules are not viable on the original ESP32 (no code execution from PSRAM; IRAM nearly full); a script VM (Berry first, Lua fallback, wasm3 if compiled C is a must) for apps/games is the route, ~1–2 weeks. OTA images carry the baked token (treat like `backups/`); stop baking .env WiFi into network-deployed builds.
- 💤 (backburner, user 2026-12-06) **Several controllers at once** — "can we allow multiple controllers at once? we could support multiplayer games and maybe some other productivity experiences I need to think more about". Today pad.c keeps one controller and ignores a second. Ideas: multiplayer games (2-player SNAKE / DUSTRUN split-screen on 64×32, LANDER turns), and productivity uses still to be thought through (see "One controller per Claude session" below — the same plumbing: per-slot pad state, a slot on every press, feedback addressed to a slot). Bluepad32 supports up to 4; radio airtime with WiFi on must be measured first.
- 💤 (parked by user 2026-12-06, not for a while) One DualSense, several Tidbyts: a DualSense remembers only one paired host, so one Tidbyt holds the controller and relays presses to the others over WiFi. Home menu → DEVICES → pick a Tidbyt; hold PS to come back. Tidbyts pair with each other with the same on-screen code (§4b). Not for a while; would need WiFi + pairing first.
- ✅ Security model: per-computer tokens (§4b). Built as **controller-approved pairing**: the computer asks, the Tidbyt shows CONNECT <NAME>? CODE nnnn, ✕ approves (you check the code matches instead of typing it). PS → COMPUTERS or the Admin page removes one.
- ✅ **Browser home page** at `http://claude-tidbyt.local/` (user): Home · Claude · Admin, styled like the presentation, live LED mirror once the browser is connected (a real example frame before).
- ✅ **Pair the browser + YES/NO from the page**: the browser pairs exactly like a computer (✕ on the controller), then lists live sessions and answers yes/no prompts (`POST /api/v1/answer`); a 401 drops the stored token.
- ✅ **Admin: one Terminal line** to add a computer (`curl -s …/connect.py | python3 - --url … --yes`) and one to remove it (`… --remove --yes`): removing strips every Tidbyt hook on that computer **and removes the computer from the Tidbyt's list** (`POST /api/v1/computers/forget {"self":true}`). "Paste into Claude Code" (`/connect.md`) kept as the alternative.
- 📌 Interactive session screen (user, 2026-12-06): arrow around the Claude Code screen and select things on it, like the terminal. E.g. focus **⏵⏵ AUTO** → ✕ cycles the mode; focus **N SHELLS** → ✕ lists what the background shells are running. Design notes:
  - Mode: hooks can't push a change at any time; Claude Code takes `setMode` only inside a hook answer (PermissionRequest allow → `updatedPermissions`). So a picked mode is **queued** and applied with that session's next permission answer ("AUTO → EDITS at next prompt"), unless another channel turns up (check PreToolUse output fields).
  - Shells: keep the Stop payload's `background_tasks` entries (not just the count) and list them; live output isn't in any hook, so v1 = what's running, not its output.
  - **UX model (user): like watchOS.** The screen is too small for many things at once, so: an **underline** sits under whatever is selectable (same as the permission buttons); arrows move it; ✕ **opens a new screen** about that thing (mode picker, shell list, full command, session details); ○ always **backs out** one level. One thing per screen, depth instead of density. Same model on every screen.
  - Partly there (2026-12-06): the PS menu stack gives each session a submenu with **MODE** (queued, rides on the next YES) and **WORD**. Still open: selecting things *on the session screen itself*, the shell list, the details screen.
- ✏️ Flash over WiFi with a supervisor that can't be wiped: A/B slots + rollback + tiny recovery app (§4d).
- 🔨 WiFi password from a web page: Tidbyt shows its own setup network + password + address in big text; you join and type your WiFi password there (pencilled in §4c). **Built 2026-12-06** (core + sim + device): setup network `CLAUDE-TIDBYT-XXXX`, page at 192.168.4.1, join → saved to NVS only if it works, setup closes. Device boots into it when no WiFi is known. Today's working path is `tb.py wifi` over USB (§4a); the phone hand-off is parked (BT starves it). 📌 Still: verify a real join from a phone; captive-portal pop-up; **Forget WiFi**; stable setup password per device (it's new each boot).

**Look & feel**
- ✅ Look like Claude Code: spinner line "✽ WORD 1M41S", "⏺ TOOL detail", footer "⏵⏵ AUTO · 1 SHELL".
- ✅ Show permission mode + background shells; drop the confusing "1/1".
- ✅ ○ is "back" everywhere, never "stop" (user: kept stopping Claude by accident). Stop = ✕ on a working session → STOP CLAUDE? → ✕.
- ✅ SNAKE in the PS menu (generic genre, own look): first app of the suite.
- ✅ LANDER in the PS menu (generic moon-lander genre, own look), right under SNAKE: hold ✕/↑ to burn, ←/→ or the left stick to tilt 15°, OPTIONS pauses, ○ back (pauses). Land soft (≤5 px/s down, ≤3 sideways, ≤15°) with both feet on a pad; narrower pad = bigger multiplier; 3 ships; each level less fuel, narrower pads, wind from level 3. `core/lander.c`, `test/test_lander`.
- ✅ DUSTRUN in the PS menu (original pseudo-3D night-desert racer, own name/track/look), right under LANDER: hold ✕ / R2 / ↑ to drive, □ / L2 / ↓ to brake, ←/→ or the left stick to steer (stick + triggers analog), OPTIONS pauses, ○ back (pauses). 3 lights, 3 laps against a clock (24 s, +15 s at the mid-lap checkpoint, +17 s per lap line); curves push you wide ∝ speed², the sand caps you at ⅓ speed, cars / cactus / posts bump you. Best lap + best race kept for the session. Track = a 17-section const table in flash; state 228 B. `core/dustrun.c`, `test/test_dustrun`.
- ✅ PRISM in the PS menu (original horizontal shooter, own name/look; user asked for "a clone of Gradius" → genre only), right under DUSTRUN where WISP was (WISP, the cave flyer, **removed at the user's request** 2026-12-07). Your ship is a glass prism holding 3 shards; their colours are your weapon (RED power, GREEN spread, BLUE fire rate), floating shards cycle colour so you catch the one you want; □ with a full prism = FLARE (clears enemy bullets, 6 damage to all). d-pad / stick move, hold ✕ fire, OPTIONS pause, ○ back (pauses). Darts, hooks, turrets on the canyon walls, shard carriers; a guardian with an opening core ends each stage; 3 lives (a hit costs the newest shard). `core/prism.c`, `test/test_prism`.
- ✅ OPTIONS (START / + on Switch) pauses / resumes SNAKE (user: "when I click the start button it needs to pause snake"); a game also pauses when a prompt or PS takes the screen. Sim keyboard: `m` = OPTIONS.
- 🔨 **Memory & performance budget** (user asked 2026-12-06 "are we careless?"). Internal RAM is the scarce thing (WiFi + BT + display DMA share ~190KB; PSRAM has 4MB free). Measured: free internal after BT went 15KB → 33KB by moving app state + framebuffer to PSRAM and trimming WiFi buffers. To do: a `heap_min_internal` floor checked by the device tests (fail under ~20KB), firmware-size line in `tb.py build` (now 0.8MB of a 3.9MB slot), stack high-water marks per task in health, frame time budget for the renderer. Done since: big core buffers static in PSRAM (`CORE_PSRAM_BSS`), hook path ~3 KB lighter, menu row lists off the shell stack, `stack_free_shell` + frame timings in health.
- ✅ **Pairing is an app** (user, 2026-12-06): PAIR CONTROLLER in the menu searches only while open (○ = done). Otherwise no searching — a paired controller reconnects with PS, and the radio (shared with WiFi) stays free. A unit that has never paired searches at boot so you're never locked out. WiFi setup always silences the search.
- 🔨 **Other controllers** (user: "eventually a Switch 2 controller"): **built, waiting for a hardware test with a real Switch pad.** Switch Pro / Joy-Con pair through PAIR CONTROLLER ("SWITCH PRO / JOY-CON: HOLD SYNC BUTTON"); the vendored Bluepad32 4.2.0 always compiles its Switch parser (no Kconfig switch needed). Design:
  - Bluepad32 reports face buttons **by position** for every brand (Nintendo B/A/Y/X arrive as bottom/right/left/top = our ✕/○/□/△ bits). `pad_state_t.kind` says which controller (DualSense, DualShock 4, Switch Pro, Joy-Con, other); presses carry their kind into the core.
  - `core/padmap` turns positions into **roles** per kind + a **face layout** setting: Switch defaults to NINTENDO (A, the right button, = yes; B, bottom, = back), PlayStation pads to STANDARD (✕ = yes); either can flip (Switch → PLAYSTATION style, DualSense → JAPAN, ○ = yes). Home → menu, Capture/− → Create, + → Options, ZL/ZR → L2/R2. A sideways Joy-Con's Home (right) / − (left) opens the menu. △/□ never swap, so ←/→/△ in settings can't strand you.
  - Labels: one helper (`core/ui/btn` + `padmap_button_name`) draws ✕○□△ or A B X Y and names buttons ("HOME = MENU", "X AGAIN").
  - **CONTROLLER SETTINGS** app (last menu row): name + kind, ←/→ or △ flips the layout, saved per kind in NVS (`ctpad/lay_<kind>`) via `FX_PAD_LAYOUT`. `/api/v1/state` reports `controller{kind,layout,confirm,back,menu}`; API presses stay roles. Sim: `--pad switch_pro` (keyboard = that pad by position; `k` cycles in `--term`).
  - No lightbar (Switch): the lightbar colour becomes a player-LED pattern (needs you = 4, working = 2, done = 3, idle = 1); Switch rumble works through the same call; no rumble motor = skipped.
  - Limits: one Joy-Con at a time, sideways (Bluepad32 doesn't merge a pair). **Switch 2** controllers: **not supported** by the vendored Bluepad32 4.2.0 (no parser, no PIDs; they use BLE + a new protocol) — revisit when upstream adds them.
  - Left stick = d-pad on every pad (2026-12-06), so a sideways Joy-Con can navigate.
  - Hardware to-do: pair a Pro Controller + a Joy-Con; check Home gives one press (Bluepad32 auto-releases it), A/B feel right, the setting survives a reboot, player LEDs follow the session, reconnect by pressing a button.
- 💡 **One controller per Claude session** (user, 2026-12-06: "COOL!"): several controllers paired at once, each one bound to a session — its lightbar takes that session's colour, its presses answer that session's prompts, rumble only on its session's events. Two people on the couch, or one controller per machine. Needs: Bluepad32 multi-device (it supports up to 4), a per-controller "owner session" in the app, a bind gesture (hold PS on a session screen = "this controller is this session's"), the Home/menu showing which controller owns what. Radio budget: each extra controller costs BT airtime — measure with WiFi on. Hooks in place (2026-12-06): presses already carry their controller kind (`app_on_pad_press(kind, …)`), layouts are per kind. Still needed: pad.c tracking up to `CONFIG_BLUEPAD32_MAX_DEVICES` (now 2; it ignores the second), a controller slot on each press + per-slot `pad_state_t`, `session.owner_slot`, feedback effects addressed to a slot (lightbar/LEDs/rumble), and the bind gesture.
- 🔨 **Second Tidbyt on WiFi** (factory-2 unit, MAC 24:4c:ab:e2:23:74): ✅ flashed with this build (backup first); ✅ its panel wires colours differently, fixed per unit with `tb.py display --order brg` (see Look & feel); names ✅ built (2026-12-06, not yet on hardware): every unit is **TIDBYT XXXX** (last 4 hex of its MAC, same as its setup network CLAUDE-TIDBYT-XXXX) and answers **`claude-tidbyt-xxxx.local`** (unique; the page's commands and connect.md use it, so hooks never land on the other unit). `claude-tidbyt.local` stays for a one-Tidbyt home: it is the mDNS responder's probed hostname, so the first unit keeps it; a second one loses the probe (ESP-IDF mdns renames it `claude-tidbyt-2`), `net_poll()` notices and switches it to its own name only (health `mdns_alias` "", page says "another Tidbyt answers claude-tidbyt.local"). The unique name is a delegated host (v4 + v6 link-local, fast lookups). Unit name on NETWORK, the idle footer, CONNECT overlay header, page header, `/api/v1/health` `unit` (also without a token). 📌 Still: flash unit 2, check both names resolve from a Mac, and the probe-loss switch with both units on.
- 🔨 **WiFi day-2**: ✅ WIFI ON/OFF + FORGET WIFI (with confirm) + SET UP WIFI in PS → NETWORK (2026-12-06). 📌 captive portal, reconnect UI, WiFi + BT stress (pad_hz while hooks stream), heap watch over hours.
- ✅ **One clear connection mode** (user: "the statefulness is so confusing… what is going to happen when usb tethered and what is not"; 2026-12-06): the Tidbyt is in exactly one mode, shown on NETWORK and at the top of the page: **WIFI · <ssid> · open to computers on this network** / **USB ONLY · this Mac (bridge) · for debugging** (WiFi off or never set up) / **SETTING UP WIFI**. PS → NETWORK is a menu level: status row (✕ = details: unit, mode, addresses) · WIFI ON/OFF (saved in NVS; off = radio off, RAM back to Bluetooth) · SET UP WIFI / CHANGE WIFI · FORGET WIFI → FORGET WIFI? NO / YES (also ignores a `.env` network until a join works). WiFi still can't be changed from the LAN. The page knows the link it was served over (`/api/v1/home` `via`: "usb" over the bridge) and shows only the steps that work in that mode.
- ✅ **Set up / tear down, safely and transparently** (user's top priority, 2026-12-06): the web home is ONE page — header (unit + mode + small live LED mirror) → 1 Computers using this Tidbyt (each with its sessions, last seen, Remove) → 2 Add a computer (one command, a `--dry-run` that prints the exact diff with the key hidden and writes nothing, "What it does" in plain view, Read the script, paste-into-Claude alternative) → 3 Remove from a computer (`--remove --yes`, what it does vs what Remove on the page does) → 4 Check a computer (`connect.py --status`, read-only: files with Tidbyt hooks, address, does that Tidbyt answer and know this computer) → Waiting for you + Connect this browser → collapsed details/API. USB only: steps explain the bridge (commands for this Mac only when viewed over it).
- 📌 Prompt + question screens in the same terminal style.
- ✅ **Per-unit panel colour order** (user: "orange shows purple" on unit 2): `POST /api/v1/display {order}` (USB trusted / token), any of `rgb rbg grb gbr brg bgr`, saved in NVS `ctdisp/order`, applied at boot; `python3 tools/tb.py display --order brg` over the cable. Unit 2 = `brg`.
- 📌 Token count like the spinner's "↓ 9.6k tokens" (not in hooks; bridge could read the transcript for sessions on this Mac) and "thinking"/effort.

**Connecting**
- ✅ USB tether (works behind VPN), bridge, `tb.py connect / disconnect / where`.
- ❌ Bridge starts at login (launchd): dropped by rule, no software installed on the Mac. Instead: device WiFi so it's a network service.
- ✅ Device WiFi + mDNS (`claude-tidbyt.local`), token-gated: running on the device (WiFi from `tb.py wifi`; `.local` answers in 0.2 s since the IPv6 link-local fix), real Claude Code e2e over WiFi. On-screen pairing done (§4b).
- ✅ **Connect in one line, disconnect in one line** (`/connect.py`, served by the Tidbyt, standard-library Python): pair (✕ on the controller) → silent `curl … || true` hooks into `~/.claude/settings.json` (or `--scope local`), no duplicates on re-run, token never printed; `--remove --yes` strips every Tidbyt hook on the computer and removes it from the Tidbyt. `tb.py connect / disconnect / where` stay as the repo's dev path.
- 📌 Other computers at work: bridge `--relay` on the LAN (with a token).
- 📌 Verify: does the terminal show its own prompt while the Tidbyt is holding one?

**Hooks** (audit 2026-12-06 against the Claude Code 2.1.337 hooks reference; research notes in the session scratchpad)
- ✅ **ExitPlanMode approvals**: an allow now carries `updatedInput` = the plan (Claude Code ignores an allow without it). Decision: keep ExitPlanMode bodies **untrimmed up to 32 KB** on every link (`core/jsontrim` WiFi/sim, `tools/bridge.py` USB) and echo the original `tool_input`; a bigger plan is trimmed in transit, the core spots the trim marker and **doesn't park it** ({} → the terminal asks; the card says NEEDS YOU · answer in the terminal). Never echo a trimmed input (updatedInput replaces it). Other tools never get updatedInput.
- ✅ **StopFailure** subscribed: rate limit / billing / overload… → the card leaves THINKING, red RATE LIMIT (etc.) for 60 s, a buzz; detail = the API error text.
- ✅ **Subagent count** by `agent_id`: internal agents (empty `agent_type`: prompt suggestions, /btw) and stops never seen starting don't change it; resumes/teammate messages don't double count; reset when a turn ends with no background agents.
- ✅ Fields we dropped, now used: PostToolUseFailure `error` first line / `is_interrupt` ("Bash failed: Exit code 1"); SessionEnd `reason` (/clear hands the focus word to the next session of the same machine + project); SessionStart `source` (compact no longer resets a working card to READY); Notification `permission_prompt` / `elicitation_dialog` / `elicitation_url_dialog` / `agent_needs_input` → NEEDS YOU when nothing is parked here (✕ → ANSWER IN TERMINAL), `elicitation_complete/response` clears it; Stop `background_tasks[]` names (state `bg`, footer N TASKS when not all shells); PermissionDenied subscribed ("auto mode denied Bash: …").
- ✅ Status hooks `--connect-timeout 1` (unreachable Tidbyt ≤ 1 s per hook; includes the .local lookup), decide hooks `--connect-timeout 3` + `statusMessage: "Waiting on the Tidbyt…"`. `tb.py` and `connect.py` write identical hooks (tested).
- ✅ **DONE · NEXT? via asyncRewake** (user request, see Controller list). Polls have their own table (**3**; permissions keep all 8 slots); a 4th finished session releases the oldest poll. On device WiFi 8 prompts + 3 polls = 11 of 13 sockets. Released with "nothing" on: THAT'S ALL / △, UserPromptSubmit or a main-agent PreToolUse of that session, a newer Stop, SessionEnd, reset, its computer removed, hang-up, 3500 s. Limits from the docs: rewakes stop after **8 in a row** (`CLAUDE_CODE_STOP_HOOK_BLOCK_CAP`); the reply reaches Claude as a **system reminder** from a background hook (not a user prompt), so it's worded "The user replied from the Tidbyt: …"; `-p` runs kill async hooks at teardown. Old installs (Stop on /hooks/decide) keep working as status; reconnect to get NEXT?.
- 📌 Deferred: PreCompact/PostCompact "COMPACTING" (PreCompact's plain stdout becomes compaction instructions: needs an e2e check that our `{}` is inert); PostModelSwitch model / auto-fallback; TaskCreated/TaskCompleted progress bar (needs a screen); `agent_id` on PreToolUse to label subagent tool calls instead of the main card (medium); `session_title` / `sessionTitle` naming both ways; Stop reply as `additionalContext`; our own `updatedPermissions` choices; `terminalSequence` cues; statusLine cost/context/rate-limit readout.
- 💬 Proposal: **cross-session messaging socket** (`$CLAUDE_CODE_MESSAGING_SOCKET` + token from a hook child): starts a turn in an idle session, but the wire format after the auth line is undocumented and Claude is told the message is from another session (can't approve anything). Only if NEXT? via asyncRewake proves too weak.
- 💬 Proposal: **channels** (MCP stdio server with `claude/channel`): the cleanest "send a prompt in" + "terminal or controller, whichever answers first" permission relay, but research preview, needs `--dangerously-load-development-channels` on every launch and a local MCP process per session (conflicts with "nothing installed"). Revisit when it leaves preview.

**Platform ideas**
- ❌ **MCP server: removed 2026-12-06** (hooks do everything the product needs; `/mcp`, `core/mcp.c`, `tb.py --mcp` are gone; connect/disconnect delete a leftover `tidbyt` MCP entry). The idea below stays as history.
- 💤 (was 💬) MCP server on the bridge so Claude can build new Tidbyt experiences live (declarative scenes in JSON/YAML + widgets + button events; logic stays on the Mac; Claude can screenshot what it built). Optional later: Lua/Berry scripting on device, Pixlet-style WebP widget.
- 🔨 App suite: Diagnostics (controller ✅), original Arcade games (no recreations of existing games/ROMs): SNAKE ✅, LANDER ✅; apps are a registry (`core/apps/registry.c`), one file each.
- ✅ HOME menu = sessions + apps only; each session's actions (OPEN · STOP · MODE · WORD) in its own submenu; menus nest, ✕ in / ○ out (user, 2026-12-06).
- 📌 F1 standalone LAN, F2 progress streaming via hooks (see 6b).

**Testing**
- ✅ **Catch device-only bugs on the Mac** (user, 2026-12-06: "run the entire firmware in some kind of virtual machine… many times the speed… or are our standard unit tests enough", after a shell-task stack overflow crashed the unit). Decided: close the device-only gaps cheaply instead of a full VM (§7b "Stack"): the sim runs the core on the device's exact 10 KB stack with a guard page (found a real crash: cJSON recursion on a ~45-deep body, now refused); `tb.py stack` = static worst path from the device ELF on every build; `tb.py smoke` = post-flash soak (no reboot, floors, frames). Espressif QEMU evaluated: not now (§7b).
- 📌 Run `tb.py smoke` after the next flash of each unit (needs the user's go; nobody else on the device).

## 1. Goals

| # | Goal | Done when |
|---|------|-----------|
| G1 | **See** every opted-in Claude Code session at a glance | Tidbyt shows a card per session with live status (thinking / running tool / needs you / done) within 1s of the hook |
| G2 | **Decide** from the couch | Permission prompts and `AskUserQuestion` choices are answerable with the controller; Claude Code continues without touching the keyboard |
| G3 | **Pair** a PS5 DualSense in under 30s, reconnect automatically | Pairing screen → paired → remembered across reboots |
| G4 | **Never get in the way** | If the Tidbyt is off, slow or unpaired, Claude Code behaves exactly as without it (terminal prompt wins) |
| G5 | **Feel like a console** | Big-pixel UI at 64×32, animated, consistent button grammar, lightbar + rumble feedback |
| G6 | **Easy to build/run/debug from Claude Code** | Every workflow is one skill backed by `tools/tb.py` |
| G7 | **Tested** | Pure core has unit tests; HTTP + UI have integration tests against a simulator; a hardware smoke test runs on the real device |

Non-goals (for now): typing free-form prompts on the controller, audio (Gen1 has no speaker), internet exposure, cloud services.

## 2. What we know (recon, 2026-12-06)

- **Device:** Tidbyt **Gen1** (`env:tidbyt`) — confirmed by HUB75 GPIO map in the boot log. ESP32-D0WD-V3 rev3, dual core 240MHz, **8MB flash, 8MB PSRAM** (stock firmware enables it; this repo's `sdkconfig` does **not** yet), USB serial `/dev/cu.usbserial-110`.
- **Stock firmware:** v31953 (ESP-IDF 4.4.4). Full flash backup: `backups/stock-gen1-v31953-20261206.bin` sha256 `3397c7c3…cb86c09`. Contains WiFi creds/keys → gitignored, never share.
- **HDK:** C + one C++ file (`display.cpp`, HUB75 DMA lib), ESP-IDF via PlatformIO `espressif32@6.8.1`, Bluedroid currently enabled in `sdkconfig`, no tests.
- **PS5 DualSense** speaks **Bluetooth Classic** HID. The classic ESP32 has BR/EDR (S3/C3 don't) → ✅ possible. [Bluepad32](https://github.com/ricardoquesada/bluepad32) supports DualSense incl. lightbar/rumble on ESP-IDF.
- **Claude Code hooks** (docs checked 2026-12-06): handlers can be `type: "http"` — Claude Code POSTs the hook JSON straight to a URL, so **the Tidbyt itself is the hook endpoint, no glue script**.
  - `PermissionRequest` → reply `hookSpecificOutput.decision.behavior: allow|deny` (+ `updatedPermissions` for "always allow", `message`/`interrupt` for deny).
  - `PreToolUse` on `AskUserQuestion` → reply `permissionDecision: "allow"` + `updatedInput` containing the original `questions` plus `answers: {questionText: optionLabel}`.
  - `Stop` → reply `decision: "block"` + `reason` makes Claude keep going ("continue" from the couch).
  - Hook timeout default **600s**; non-2xx / connection failure is **non-blocking** → falls back to the normal terminal UX (gives us G4 for free).
  - Status events: `SessionStart`, `UserPromptSubmit`, `PreToolUse`, `PostToolUse`, `Notification` (`notification_type`: `permission_prompt`, `idle_prompt`, `agent_needs_input`…), `Stop`, `SessionEnd`. Common fields: `session_id`, `cwd`, `hook_event_name`.
  - Headers support env interpolation via `allowedEnvVars` → shared-token auth.

## 3. Decision: language & testing — ✅ C17 + simulator (decided 2026-12-06)

### Recommendation: **C17 firmware with a portable pure-C core, PlatformIO + Unity for unit tests, pytest for integration via a host simulator**

| Option | Pros | Cons | Verdict |
|---|---|---|---|
| **C17 (ESP-IDF)** ✅ | Native to HDK, ESP-IDF, Bluepad32, HUB75; smallest RAM; best docs; Claude is fluent | Manual memory; need discipline | **Recommended** |
| C++17 | RAII, classes, std containers | Heap churn, larger binaries, mixed with C APIs anyway | Use only where a lib forces it (`display.cpp`) |
| Rust (`esp-idf-svc`) | Memory safety, great tests | Xtensa needs forked toolchain; no BT Classic HID host → FFI to Bluepad32 anyway; rewrites HDK | Not worth it here |
| MicroPython / Arduino | Fast to prototype | No DualSense BT Classic host; RAM/latency; weak testing | No |

**How C stays safe and testable — "functional core, imperative shell":**

- `src/core/` — pure C, **zero ESP-IDF includes**. App state + a reducer `app_step(state, event) → effects`, hook JSON parsing, HTTP routing (`route(req) → resp|PENDING`), input mapping, 64×32 framebuffer, pixel fonts, views. Compiles on the Mac.
- `src/platform/esp32/` — thin adapters: HUB75, WiFi, mDNS, `esp_http_server`, Bluepad32, NVS. Just translate hardware ↔ core events/effects.
- `src/platform/host/` — the **simulator**: same core, POSIX sockets HTTP, keyboard-as-controller, renders the screen in the terminal + `/api/v1/screen.png`.

**Test pyramid**

| Layer | Tool | Runs where | Covers |
|---|---|---|---|
| Unit | Unity via `pio test -e native` | Mac, CI | reducer transitions, hook parsing, decision JSON, router, input map, text layout, framebuffer |
| Golden frames | Unity + PPM snapshots in `test/golden/` | Mac, CI | every view renders pixel-exact; `UPDATE_GOLDEN=1` to accept changes |
| Integration | pytest → simulator over HTTP | Mac, CI | hook contract with **real recorded payloads**, long-poll decisions, timeouts, multi-session |
| End-to-end | `claude -p` with hooks → sim, pytest presses buttons | Mac | Claude Code actually obeys our replies |
| Hardware (HIL) | `pio test -e tidbyt` + pytest against device IP | Real Tidbyt | boot, heap, WiFi+BT coexistence, same HTTP contract tests, framebuffer readback |

Logging: every module logs with its own tag (`main wifi http hooks app ui bt`), success *and* failure, plus a periodic heap line. Host sim uses the same `LOG_I/LOG_E` macros.

## 4. Architecture (summary — details in docs/architecture.html)

```
 Claude Code (any Mac on LAN)              Tidbyt (ESP32)                         DualSense
 ───────────────────────────               ───────────────────────────────        ─────────
 hooks: curl cmd ── POST /hooks ────────▶  http (esp_http_server, async)          BT Classic
   X-Tidbyt-Token                            │ event                              │
 ◀── 200 {decision…} (held until press) ──   ▼                                    ▼
                                           app task (single owner of state) ◀── gamepad (Bluepad32)
                                             │  core: reducer → effects
                                             ├─▶ ui → framebuffer → HUB75 64×32
                                             ├─▶ reply to parked HTTP request
                                             └─▶ lightbar / rumble ─────────────▶
```

- **One app task owns all state.** HTTP, BT and timers post messages to a FreeRTOS queue; nothing else touches state → no locks in core.
- **Long-poll decisions:** a blocking hook (`PermissionRequest`, `PreToolUse:AskUserQuestion`, opt-in `Stop`) is *parked* (ESP-IDF `httpd_req_async_handler_begin`) and answered when a button is pressed or after a device-side timeout (→ empty 200 → terminal takes over).
- **Discovery:** mDNS `claude-tidbyt.local`, IP on the Network screen (QR still 📌), IP in the serial log (`tb.py ip`).
- **Zero-setup opt-in (self-describing device)** — ✅ built: the Tidbyt serves its own setup.
  1. *Discover* — mDNS host `claude-tidbyt.local` + service `_claude-tidbyt._tcp` (resolves natively on macOS, nothing to install).
  2. *Ask* — either paste "connect to my Tidbyt" into any Claude Code (Claude `curl`s `/connect.md`: short instructions written for Claude), or paste the Admin page's one Terminal line. Both end in the same script: `curl -s http://claude-tidbyt.local/connect.py | python3 - --url http://claude-tidbyt.local --yes`.
  3. *Approve on the controller* — see **§4b**: `connect.py` POSTs `/api/v1/pair {name}`, prints `CODE nnnn`; the Tidbyt shows CONNECT <NAME>? CODE nnnn; ✕ approves, the script polls `/api/v1/pair/<id>` and gets this computer's own token once.
  4. *Install* — the script writes silent `curl -sf … || true` command hooks (token as a header, never printed) into `~/.claude/settings.json` (or `--scope local`), backing up first. Running sessions type `/hooks` once.
  Disconnect: `… | python3 - --remove --yes` strips every Tidbyt hook on the computer and removes the computer from the Tidbyt. (`/api/v1/hooks.json` from the first draft was never needed: the script builds the block.) The repo's `tidbyt-connect` skill / `tb.py connect` are the dev path; `/connect.py` on the device is the source of truth, so machines that never cloned this repo can join.

### 4a. System model — the Tidbyt is a small OS with apps (user, 2026-12-06)

One picture everything else hangs off; new features say which part they are.

- **Apps** — one on screen at a time, PS opens the menu, ○ backs out:
  Claude (any number of **sessions**, each a Claude Code session on some machine), Controller test,
  Pair controller, Snake, Lander, Computers, Network, Controller settings, WiFi setup (no menu row; parked, see below).
  The menu is a stack: HOME = sessions + apps; ✕ on a session → OPEN · STOP CLAUDE · MODE · WORD.
- **Services** — always running, apps use them, none of them is an app:
  - **Connectivity**: the USB tether (bridge on the Mac, trusted) and/or **WiFi** on the saved network. Same HTTP API on both.
  - **Web server**: the API, plus ✅ the **browser home** at `/` (Home · Claude · Admin; built from `web/` into `core/web_assets.c` by `tools/gen_web.py`) and the older server-built `/status`.
  - **Storage** (NVS on the ESP32's flash): WiFi network, setup password, "a controller has paired", computers + their tokens (`ctauth`), face layout per controller kind (`ctpad`), panel colour order (`ctdisp`).
  - **Controllers** (Bluetooth): paired ones reconnect with PS; searching only inside Pair controller.
- **The radio is one resource** (BT and WiFi share it on the ESP32). One owner rule in one place — not "don't do X while Y" spread around:
  normal = WiFi station + paired controllers; **power-on 30 s window** / Pair controller / never-paired = + BT search;
  WiFi setup network = WiFi + the connected controller **quieted** (sniff mode 15-20 ms, no searching, coex prefers WiFi);
  BT fully paused only if you press □ on the setup screen ("phone can't see the network"). Code: `sync_net()` in shell.c is the one place.
- **Pairing without a button** (user, 2026-12-06): every power-on shows PAIR? with a 30 s countdown while searching;
  a paired controller connecting (PS) ends it early. Forget-all in Pair controller keeps listening.
- 🔨 **The back button** (user, 2026-12-07: "use the reset button to … reset the bluetooth pairing"). Built, waiting for a
  hand test on a Gen1. Community report: Gen1's back button is **GPIO15, active low** (GPIO15 is CLK on Gen2, so it
  can only be Gen1); unconfirmed on our units, so both wirings are handled (`core/back_button.c`, `core/reset_screen.c`,
  `platform/esp32/back_button_hw.c`):
  - **GPIO:** press = PAIR CONTROLLER; hold 3 s = forget controllers (+ pairing); hold 10 s = RESET EVERYTHING?
    The screen shows what letting go does while you hold. A line that never reads released never acts.
  - **EN (restart):** quick power-on/EN restarts (each within 5 s of the last boot): 3 = forget controllers,
    5 = RESET EVERYTHING?; one more restart once the question has shown 2 s = yes. Crashes / watchdogs / software
    restarts never count; once a GPIO press is seen (NVS "ctreset"/gpio) restarts stop counting.
  - **RESET EVERYTHING?** (15 s, else no): yes = the back button again or the controller's yes; anything else = no.
    Wipes WiFi (setup network next), approved computers, controller bonds + layouts; keeps the colour order.
  - `tb.py backup` reads with `--after no_reset` (one boot per chunk would look like presses).
- **Getting the WiFi settings in** — now: from your Mac over USB, `TIDBYT_WIFI_SSID` / `TIDBYT_WIFI_PASSWORD` in your shell or `.env`
  (gitignored) → `python3 tools/tb.py wifi` → saved in the Tidbyt's storage only if the join works. Never in chat, never logged.
  Later: the phone hand-off over the setup network (§4c) — **parked**: phones can't reliably see/join it next to a streaming
  DualSense (shared radio). 2026-12-07: the controller now stays connected through setup with a quieted link; unproven on hardware.

### 4b. Security model (pencilled in 2026-12-06 — ✅ built the same day as controller-approved pairing)

**As built** (`core/pairing.c`, `core/auth.c`): the computer asks (`POST /api/v1/pair {name}` → `202 {pair_id, code}`),
the Tidbyt shows **CONNECT <NAME>? CODE nnnn** over everything, ✕ approves / ○ refuses (10 s cooldown), 60 s expiry;
`GET /api/v1/pair/<id>` hands the computer its own 32-hex token **once**. Max 8 computers in NVS (oldest replaced).
PS → COMPUTERS or the Admin page removes one; `connect.py --remove` removes itself. Browsers pair the same way.
Differences from the pencilled plan below: you *compare* a 4-digit code and press ✕ instead of typing a 6-character code
into Claude; tokens are stored plain in NVS (hashing 📌); `/api/v1/input` is token-gated but not yet off in production (📌).
The flashed developer token still works for the repo's tools. The original design, kept for history:

**Idea (user):** a machine connects by proving it can see the physical Tidbyt. The Tidbyt shows a code;
you give that code to the Claude session that wants to connect. Like Bluetooth/TV pairing.

**Pairing flow**
1. In any Claude Code: "connect to my Tidbyt" → the skill finds `claude-tidbyt.local`, then
   `POST /api/v1/pair/start {hostname}`.
2. The Tidbyt shows **`PAIR <HOSTNAME>?`** and a **6-character code** (e.g. `K7-QF3M`; alphabet without
   0/O/1/I; ~1 billion combinations), plus a short rumble so you look up.
3. Claude asks you: *"What code is on the Tidbyt?"* You read it off the screen and type it in.
4. `POST /api/v1/pair/finish {pair_id, code}` → device returns a **random 128-bit token** for that machine.
   The device stores only a hash of it in NVS, with the machine name and date.
5. The skill writes the hooks into Claude Code settings with the token as a header (`X-Tidbyt-Token`) —
   shown as a diff first. Nothing else is installed (rule: no Mac software).
- Optional extra: press ✕ on the controller after the code matches ("PAIRED ✓"), so a code can't be used
  without someone at the Tidbyt as well. Decide when we build it.
- Code rules: one pairing at a time; expires after 2 minutes; 5 wrong tries → code is burned and the screen
  says so; `pair/start` limited to one per 10s so nobody can spam the screen.

**What the token unlocks.** Every endpoint needs a valid token except `pair/start`, `pair/finish`, `/connect.md`,
`/api/v1/hooks.json` and a minimal `/api/v1/health` (`{ok, version, paired:false}`).
- `/hooks`, `/hooks/decide` — without a token: answered `401` at once, never shown on screen, never parked
  (Claude Code treats it as a non-blocking error → the terminal asks as normal).
- `/api/v1/input` (press a button remotely) is the most dangerous: it could **approve a permission on your
  computer**. Off in production firmware; dev builds only, and token-gated.
- `/api/v1/state`, `/api/v1/screen.ppm` show your commands and paths → token-gated.
- The device keeps each machine's sessions separate: a token can only answer for its own machine's hooks.

**Managing machines.** Home menu → **MACHINES**: list paired computers (name, last seen); ✕ on one → revoke.
Holding a button at boot (e.g. △ + PS) or `tb.py` over USB → forget all machines. USB is trusted (physical
access already beats everything); the dev bridge on 127.0.0.1 needs no token.

**Threats and honest limits (v1)**
| Threat | v1 answer | Later |
|---|---|---|
| Someone on the WiFi presses buttons / approves your prompts | token required; `/input` off in production | — |
| Someone on the WiFi reads hooks (plain HTTP shows commands, paths, the token) | accepted for a home network; payloads trimmed, nothing stored | HTTPS with a self-signed cert whose fingerprint is shown on screen at pairing and pinned in settings (needs Claude Code to accept it, e.g. `NODE_EXTRA_CA_CERTS`) |
| A fake "claude-tidbyt.local" on the network receives your hooks and approves prompts | pairing returns `device_id`; the skill can pin the IP (DHCP reservation) | TLS pinning (as above) |
| Guessing the pairing code | 6 chars, 5 tries, 2 min, rate-limited | — |
| Token leaks from the settings file | per-machine, revocable from the Tidbyt menu | — |
| Lost/sold Tidbyt | forget-all at boot; tokens stored hashed | — |
The Tidbyt never runs anything it receives: it only displays and answers allow/deny/choose.

### 4c. WiFi setup from a web page (pencilled in 2026-12-06 — built on core + sim + device, phone hand-off parked; see §4a)

**Idea (user):** give the Tidbyt its WiFi password from a web page on your computer, not `.env`.
- No saved WiFi, or it can't join for a while → **setup mode**: the Tidbyt runs its own WPA2 network
  `CLAUDE-TIDBYT-<last 4 of MAC>` with a random password shown on screen (big text: name, password, `192.168.4.1`).
  Seeing the screen = permission, like pairing (§4b).
- Join it from the Mac/phone → captive-portal page pops up (or open `http://192.168.4.1`): list of nearby
  networks (scan), password field, Join. Device tries it, shows **CONNECTED ✓** + `claude-tidbyt.local` / IP,
  the page reports success or "wrong password", then the setup network shuts down.
- Later changes: Home → **NETWORK** → SET UP WIFI · WIFI ON/OFF · FORGET WIFI (built 2026-12-06). Never changeable remotely.
- Storage: NVS (flash), write-only through the page/API, never logged or returned. Readable by someone with
  physical access + USB (same as stock Tidbyt; our backups contain its creds). Flash/NVS encryption would stop
  that but burns efuses and complicates reflash/restore → not for now.
- `.env` creds stay as an optional dev shortcut (baked defaults); the page is the product path.
- First firmware still goes in over USB once.

### 4d. Flash over WiFi + a supervisor that can't be wiped (pencilled in 2026-12-06 — not built yet)

**Idea (user):** once a Tidbyt is connected, update it remotely. A small **supervisor** layer stays put and can
swap in a whole new "OS" (our Claude app, or something else), so USB is only ever needed once.

**The flash layout already supports updates:** `boards/default_8mb.csv` has two app slots (`app0`/`app1`, ~4MB
each; our app is ~0.8MB) + `otadata` (which slot boots). ESP-IDF OTA writes the idle slot while the current app
keeps running, then reboots into it.

**Proposed layout** (one last USB flash; `nvs` stays at 0x9000 so WiFi + controller pairing survive):
| Partition | Size | What |
|---|---|---|
| `nvs` 0x9000 | 20KB | WiFi creds, paired machines, controller bond (unchanged) |
| `otadata` | 8KB | which slot boots |
| `factory` = **supervisor** | 1MB | tiny, never overwritten over WiFi: WiFi + setup page (§4c), HTTP, OTA receiver, status screen. No Bluetooth, no Claude app |
| `ota_0` / `ota_1` | ~3.4MB each | the "OS" (our Claude app or another firmware), A/B |

**Why it can't brick over WiFi**
1. **A/B + rollback** (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`): a new image boots on probation and must mark
   itself good once healthy (display, WiFi, HTTP answering). Crash or hang → the bootloader returns to the old slot.
2. **Supervisor fallback:** both slots bad, or 3 failed boots in a row, or a button held at power-on → the
   supervisor boots; it only gets on WiFi and accepts a new image.
3. **Only you can update:** `POST /api/v1/ota` needs a paired token (§4b) **and** a confirm on the device
   ("INSTALL 0.4.2? ✕"). Image header + SHA-256 checked before switching slots. (Signed images need secure
   boot → efuses: not now.)
4. Progress on screen: `UPDATING 42%` → reboot → `UPDATED ✓ 0.4.2`.

**From Claude:** `tb.py flash --wifi` / a `tidbyt-update` skill builds, uploads to `claude-tidbyt.local`, you
press ✕, it installs and reboots; the skill waits for `/api/v1/health` to report the new version. Nothing
installed on the Mac.

**Order:** (a) OTA into app0/app1 with rollback from our current app (no layout change); (b) the supervisor
`factory` partition (one USB flash to repartition, then never USB again).

### HTTP API v1 (as built — full table with auth in docs/architecture.html "HTTP API")

| Method | Path | Purpose |
|---|---|---|
| POST | `/hooks` | Status hook events (routes on `hook_event_name`), `{}` at once (token) |
| POST | `/hooks/decide` | PermissionRequest, PreToolUse(AskUserQuestion), Stop: parked until a press / the web page / timeout (token) |
| GET | `/api/v1/health` | minimal without a token; full device metrics with one |
| GET | `/api/v1/state` · `/api/v1/screen.ppm` | sessions + prompts + `menu_path` · raw 64×32 framebuffer (token) |
| POST | `/api/v1/input` · `/api/v1/nickname` · `/api/v1/reset` | press a button · a session's nickname (old: `/api/v1/focus`) · forget sessions (token) |
| GET/POST | `/api/v1/display` | this panel's colour order `{order}` (USB / token) |
| POST · GET | `/api/v1/pair` · `/api/v1/pair/<id>` | a computer or browser asks to connect → poll for the token (no auth) |
| GET · POST | `/api/v1/home` · `/api/v1/answer` · `/api/v1/computers/forget` | browser page data · YES/NO from the page · remove a computer / `{"self":true}` (token for the POSTs) |
| GET | `/` `/claude` `/admin` · `/connect.md` · `/connect.py` · `/status` | browser home · instructions for Claude · the connect script · server-built overview (no auth) |
| GET/POST | `/setup` · `/api/v1/wifi` | WiFi setup page + join (setup network or USB only) |
~~`/api/v1/hooks.json`, `/pair/start`, `/pair/finish`, `/machines`~~ from the draft: replaced by the rows above.

### Transport modes — WiFi **and** USB tether (decided 2026-12-06)
Work use: the Mac is on a corporate VPN and the Tidbyt can't join work WiFi. Key insight: **the Tidbyt never needs the internet**, only a path to Claude Code.

| Mode | Path | Mac setup | Use |
|---|---|---|---|
| **LAN** | Claude Code → `http://claude-tidbyt.local/hooks` (WiFi) | none (hooks only) | home, wall power, multiple machines |
| **USB tether** | Claude Code → `http://127.0.0.1:8064/hooks` → **bridge** → USB serial → Tidbyt | dev/debug only: bridge runs inside a Claude session; never installed on the Mac (rule) | work/VPN; localhost by default, **opt-in LAN relay** so other computers reach the device through the tethered Mac |

- Same hooks, same API; only the base URL differs. `core/router` is transport-agnostic (`route(req) → resp | PENDING`), so the device gets a second shell: framed request/response over UART alongside logs.
- Serial framing must survive interleaved log output (learned in S1): numbered/length-checked lines, e.g. `REQ <id> <len> <b64 json>` / `RES <id> …`; bridge holds the port open permanently (no resets: DTR+RTS asserted).
- Parked requests work the same: the bridge keeps the HTTP request open until the matching `RES <id>` arrives.
- Tether mode can turn WiFi **off** → BT gets the radio and ~30–40KB more internal RAM.
- Not possible: sharing the Mac's internet over USB — Gen1 USB is a UART bridge chip (no USB-NIC). Not needed anyway.
- Check at work: IT policy on USB devices; macOS has the USB-serial driver built in.

### Button grammar (first draft — superseded: ○ is back, never stop/deny; the built grammar is in docs/architecture.html "Button grammar")

| Button | Everywhere | On a prompt |
|---|---|---|
| D-pad / L-stick | move focus | move between options |
| ✕ Cross | select / enter | **Allow** / choose option |
| ○ Circle | back | — (back to carousel, request stays pending) |
| △ Triangle | — | **Deny** |
| □ Square | details (scroll full command / message) | details |
| L1 / R1 | prev / next session | prev / next pending request |
| Options | menu (pairing, network, brightness) | — |
| PS | home (session carousel) | — |
| R2 hold + ✕ | — | **Always allow** (applies `permission_suggestions`) |

Lightbar = status of focused session (blue idle · amber working · magenta needs you · green done). Short rumble when any session starts needing you.

### Screens (64×32)

Boot → Network/IP(+QR) → Pairing → **Session carousel** (card per session: project name, status sprite, tool ticker) → **Permission** (tool icon, scrolling command, ✕ allow / △ deny) → **Choice** (question header + option list) → **Done** (last message ticker, opt-in ✕ "continue").

## 5. Phases & tasks

### Phase 0 — Foundation ✅ (2026-12-06)
- [x] Recon device: Gen1, ESP32-D0WD-V3, 8MB flash, 8MB PSRAM
- [x] Back up stock flash → `backups/`
- [x] Dev CLI `tools/tb.py` (doctor/build/flash/monitor/ip/backup/restore/test/sim) with logging to `logs/tb.log`
- [x] Skills: build, flash, debug, ip, test, sim, restore, connect, docs
- [x] planning.md, docs/architecture.html, docs/presentation.html
- [x] Decide language & testing (§3) → C17 core + Unity/native + pytest/sim + device smoke
- [x] ~~Put WiFi creds in `.env`~~ superseded: `tb.py wifi` reads `TIDBYT_WIFI_SSID` / `TIDBYT_WIFI_PASSWORD` from your shell or `.env` and saves them in the Tidbyt's NVS over USB

### Phase 1 — Pixel core, simulator, first flash ✅ (QR + CI open)
- [x] Restructure `src/` → `core/` + `platform/esp32/` + `host/` (simulator: `src/host/sim_main.c`); `platform/esp32/main.c` is wiring only
- [x] `[env:native]` + Unity; `[env:sim]` · [ ] CI runs both (the upstream workflow still only runs `pio run`)
- [x] `core/log.h` shared logging macros (ESP_LOG on the device, stderr in sim/tests); heap in `/api/v1/health` + boot `heap @…` lines
- [x] `[env:native]` + Unity + golden-frame harness (`test/golden.h`, `UPDATE_GOLDEN=1`, `tb.py png`) — platformio.ini split into `[esp32]` base + `native`
- [x] `core/input.h` (hardware-neutral buttons), `core/ui/fb`, `core/log.h`, first view `view_diag_pad` (6 tests) — spike S1 renders through it
- [x] Pixel font 3×5 + glyphs (✕○□△, spinner, arrows) in `core/ui/text`, widgets/buttons in `core/ui/widgets` · [ ] a 5×7 font (not needed so far)
- [x] **Core app** (2026-12-06): `core/hooks` (cJSON parse + replies), `core/app` (sessions keyed host+session_id, parked requests, button grammar, timeouts, client-gone), `core/router` (HTTP API v1, token), `core/ui/text` (3×5 font, tickers, glyphs), `core/ui/view_claude` (home carousel, permission, question) — 30 unit tests incl. 6 goldens
- [x] **Simulator** `src/host/sim_main.c`: poll()-based HTTP server (parked conns), `--term` half-block screen + keyboard, `--record` hook capture; `tb.py sim|screen|hooks`
- [x] **Integration** (pytest vs sim): 12 tests (parking, multi-machine queue, AskUserQuestion, timeout, hangup, 600KB payload, token, real-recording replay)
- [x] **E2E** `tb.py test e2e`: real `claude -p` + http hooks → sim → ✕ allows / △ denies a Bash call (2 tests, ~9s)
- [x] IP on the idle/boot screen + Home → network row (2 goldens) · [ ] QR
- [x] sdkconfig: PSRAM; mDNS `claude-tidbyt.local` (espressif/mdns from the registry)
- [x] **First flash:** boots our UI (USB tether first), joins WiFi (`tb.py wifi`), shows its IP; `tb.py ip` finds it — both Gen1 units

### Spike S1 — biggest risk first: DualSense + WiFi + HUB75 on Gen1  (branch `spike/s1-bluepad32`)
- [x] Bluepad32 **4.2.0** (stable; supports ESP-IDF 5.3 = our platform 6.8.1) as submodule `external/bluepad32`; `tb.py deps` patches + integrates BTstack (idempotent)
- [x] **See the device:** `tb.py screen` grabs the pixel-exact framebuffer (HTTP `/api/v1/screen.ppm` or serial console `screen`), `tb.py health` reads live metrics; skill `tidbyt-screen`. Serial attach no longer resets the board (DTR+RTS asserted before open).
- [x] Boot: display ~63fps + BTstack scanning stable for minutes; internal heap 170K→118K (display)→85K (BT, before WiFi), no leak; CPU fixed to 240MHz (IDF default was 160)
- [x] Pair DualSense; report rate 392 Hz, max gap 19 ms without WiFi · [ ] edge→frame latency
- [ ] **(critical for multi-computer at home)** With WiFi on: HTTP RTT under BT load, heap after WiFi, pad Hz/max gap with WiFi on (health now reports `pad_hz`, `pad_gap_ms`, `heap_internal`; boot logs `heap @after-wifi/@after-http`)
- [x] Isolated PIO project `spikes/s1-bluepad32/` (own sdkconfig: PSRAM on, BT controller-only BTDM, coex) reusing `src/display.cpp` + `lib/HUB75`; builds (1305 KiB)
- [ ] Measure: input latency, heap (internal vs PSRAM), display flicker, HTTP latency under BT load
- [x] Go/no-go: **go** in practice — the spike was promoted into the real firmware (BT + WiFi + HUB75 run together on both units). The WiFi-under-BT-load numbers above are still to measure (→ Open now #1)

### Phase 2 — hooks (read-only status) — **USB tether first, WiFi second** ✅ (one hardware check open)
Priority: USB tether is the primary transport (works at work behind VPN *and* at home); WiFi/LAN is the secondary transport for wall-power use. Same API on both.
- [x] **USB tether** (2026-12-06): `core/tether` codec (CRC32, line-framed, 12 unit tests) · device `platform/esp32/tether_uart.c` · `tools/bridge.py` (localhost:8064 ↔ serial; offline → `{}`; hang-up → cancel; reboot → release; trims >1KB strings; tees `logs/device.log`) · `tb.py bridge`, `tb.py screen|health` auto-use the bridge or talk tether directly · skill `tidbyt-bridge`
- [x] ~~launchd agent for the bridge~~ dropped: rule, nothing installed on the Mac
- [x] Device WiFi + HTTP server + mDNS (`claude-tidbyt.local`): `net.c`, `http_wifi.c`; `tb.py connect --url http://claude-tidbyt.local` = discover + token check + write hooks (built, sim-tested, running on the device)
- [x] Same contract suite runs against sim, bridge→pty→sim (with log noise), and the **real Tidbyt over USB** (`TIDBYT_URL=http://127.0.0.1:8064`); device-over-WiFi still to do
- [x] Real `claude -p` → bridge → USB → Tidbyt: ✕ allow / △ deny (e2e)
- [ ] DualSense press on real hardware drives a real prompt (needs the user's hands)
- [x] `core/router` + `core/hooks` (cJSON) + token check — done in core; device http adapter still to do
- [x] Fixture capture of **real** hook payloads (`sim --record`) → `test/fixtures/real/cc-2.1.337-print/`
- [x] Contract tests (pytest vs sim)
- [x] Device http adapter (esp_http_server async handlers for parked requests; replies + hang-ups on the httpd task)
- [x] `/connect.md`, `/connect.py`, `/api/v1/pair` (approve with ✕ on the device, per-computer tokens in NVS) · ~~`/api/v1/hooks.json`~~ not needed (the script builds the hooks)
- [x] `tidbyt-connect` skill (wraps `tb.py connect`; points other computers at the one-line `/connect.py`); real sessions appear on the device
- [x] mDNS service `_claude-tidbyt._tcp` with TXT `version`, `api=v1`, `hooks=/hooks`

### Phase 3 — Controller in the app ✅ (details view → Open now)
- [x] gamepad adapter → button events (`platform/esp32/pad.c`, one controller at a time); Bluepad32 remembers pairings in NVS
- [x] Lightbar/rumble effects from reducer (applied on the BT thread)
- [x] Pairing UX on screen (PAIR CONTROLLER app, power-on PAIR? window)
- [x] Session navigation (L1/R1, ←/→, the PS menu stack, left stick = d-pad) · [ ] details view (→ Open now: interactive session screen)
- [x] Other controllers: Switch Pro / Joy-Con (built; hardware test open), CONTROLLER SETTINGS

### Phase 4 — Decisions from the couch ✅
- [x] Parked requests (async httpd) + device timeout → fallback (sim + device over USB and WiFi)
- [x] PermissionRequest allow / deny / always-allow (core + sim + e2e)
- [x] AskUserQuestion picker (single + multi-select) — core + sim; **e2e with real Claude Code still TODO** (needs interactive session; `-p` may not offer AskUserQuestion)
- [x] "Answered elsewhere" (connection closed) → prompt cleared (sim); verify real Claude Code closes the hook connection
- [x] E2E: `claude -p` against sim, ✕ allows / △ denies
- [x] YES/NO from the browser page (`/api/v1/answer`), same parked prompt as the controller

### Phase 5 — Couch mode & polish
- [x] Opt-in Stop-hook "continue" + quick replies (□ = wait for me) — 2026-12-06; replaced the same day by DONE · NEXT? for every finished session (asyncRewake poll, no arming)
- [ ] Animations, transitions, idle screensaver
- [x] WiFi provisioning without reflash: `tb.py wifi` over USB (setup page built, phone hand-off parked — §4c) · [ ] OTA updates + supervisor — design §4d
- [x] Multi-machine labels (hostname per session from `X-Tidbyt-Host`; sessions keyed host + session_id)
- [x] Browser home (Home · Claude · Admin), one-line connect / disconnect
- [x] Games: SNAKE, LANDER (OPTIONS pauses)

## 6. Risks & open questions

| Risk / question | Mitigation |
|---|---|
| BT Classic + WiFi share one radio → latency/drops | Spike S1 first; ESP coexistence; measure |
| Internal RAM: HUB75 DMA + BT controller + WiFi | Enable PSRAM; put app/fonts/JSON in PSRAM; heap logging |
| BTstack (under Bluepad32) is free for non-commercial use only | Fine for a personal project; note if that ever changes |
| What happens to a held hook when the user answers in the terminal? | Test in Phase 4; expect connection close → clear |
| `esp_http_server` handler blocks other requests | ✅ every request async (`httpd_req_async_handler_begin`), replies via `httpd_queue_work`, hang-ups via `close_fn`; integration test with 2 parked sessions (sim). Device run pending |
| Big hook bodies (Write/Edit carry whole files) exhaust RAM | body → PSRAM in chunks, `core/jsontrim` cuts long strings (AskUserQuestion verbatim), cJSON allocates in PSRAM, >1MB → 413 |
| mDNS blocked (client isolation, mesh routers) | IP on the idle screen + Home; `tb.py connect --pin-ip` (with a DHCP reservation) |
| ~~Shared WiFi token until pairing lands~~ | ✅ per-computer tokens since controller-approved pairing (§4b); the baked dev token (`$TIDBYT_TOKEN`/`.device-token`) still works for the repo's tools |
| Security on LAN (hook payloads contain commands, paths) | See **§4b Security model**: on-screen pairing code → per-machine token; `/input` off in production. ✅ HTTPS with the Tidbyt's own P-256 key (branch `feat/https-pinned`): hooks pin it (`curl -k --pinnedpubkey`), the pairing code is bound to it (commit → nonce → reveal), HTTPS ONLY shuts plain HTTP. Open: hardware numbers (handshake ms, internal RAM), the 5+5 socket split until HTTPS ONLY |
| Stop-hook "continue" could surprise people | Opt-in per session, clearly shown on screen |
| PlatformIO's bundled `cmake` is **x86-only** (runs under Rosetta → macOS "Intel-based apps" warning; breaks when Rosetta is removed). Python itself is universal/arm64 and fine | Phase 1: pin an arm64 `tool-cmake` via `platform_packages` / move to a newer espressif32 platform; `tb.py doctor` checks arch |
| Instructions served by `/connect.md` (and the `/connect.py` script) are executed on the computer | LAN-only; device text is short and static; the script only edits Claude Code settings (backup first), and nothing happens without ✕ on the controller |
| Existing `src/wifi.c` logs the WiFi **password** in plain text and gives up after N retries | ✅ replaced: `platform/esp32/net.c` reconnects forever (1→30s backoff), never logs secrets; creds reach the compiler as octal escapes |
| `sdkconfig` churn between envs | Keep `sdkconfig.defaults` diffs small and documented here |

## 6b. Future features (parking lot)

Ideas we want, captured with what we know so far. Promote into a phase when ready.

### F1 — Standalone on the LAN (wall power, no computer)
- **Yes, this is the intended steady state.** USB to the Mac is only for flashing/logs; any USB power brick works. WiFi creds live on the device (NVS), it boots, joins WiFi, advertises `claude-tidbyt.local` + `_claude-tidbyt._tcp` via mDNS, and shows its IP on screen.
- **Safety:** LAN-only, no outbound calls, nothing internet-facing. Pairing by the code on the Tidbyt's screen (§4b); per-machine revocable tokens. Caveats: mDNS announces presence to the LAN; HTTP is **plaintext**, so hook payloads (commands, paths) are readable by anyone already on your WiFi. Acceptable at home; options later: HTTPS with a self-signed cert pinned at pairing (costly on ESP32), or an IoT VLAN (but mDNS doesn't cross VLANs → use IP/DHCP reservation).
- **Discovery from Claude Code:** macOS resolves `.local` natively → `curl http://claude-tidbyt.local/…` and hook URLs work. `dns-sd -B _claude-tidbyt._tcp` lists devices. Gotchas: Claude's WebFetch tool refuses `.local` hosts (use `curl` in Bash — skills already do); some mesh routers enable client isolation / block mDNS → fall back to on-screen IP + DHCP reservation. Linux needs avahi/nss-mdns.
- Needs: WiFi provisioning without reflash (Phase 5), mDNS (Phase 1), OTA updates (Phase 5).

### F2 — Streaming progress from Claude Code
- Hooks are **discrete events, not a token stream** — but enough of them exist to show rich progress:
  - per tool call: `PreToolUse` → `PostToolUse` / `PostToolUseFailure` (tool + target ticker, ✓/✗)
  - todo list: `TaskCreated` / `TaskCompleted` → real progress bar ("4/7")
  - parallelism: `SubagentStart` / `SubagentStop` ("3 agents"), `PostToolBatch`
  - Claude's words: `MessageDisplay` fires while assistant text is displayed → scrolling ticker of the latest message
  - lifecycle: `PreCompact`/`PostCompact`, `Notification`, `StopFailure` (API error)
- True token-by-token streaming would need a Mac-side process tailing `transcript_path` → violates "no setup on the Mac"; not planned.
- Design impact: the session model should hold `tasks_done/tasks_total`, `active_subagents`, `last_message_snippet`; hooks block gains these events (all fast `{}` replies, short timeouts). Worth a "progress" view per session.

### F3 — App suite (home menu)  *(parked — after the north star works)*
The device is a small console with apps, launched from a home menu (PS button):
- **Claude** — the main app (sessions, prompts, decisions).
- **Diagnostics** (Options → Diagnostics): **Controller** ✅ `core/ui/view_diag_pad` (born in spike S1, unit + golden tested), Radio (WiFi/BT/report rate/latency), System (heap, uptime, version, transport), Screen test (colour bars, gradients, dead-pixel check).
- **Arcade** — *original* games designed natively for 64×32 + DualSense (rumble/lightbar, NVS high scores); e.g. an original platformer with our own character, snake-like, breakout-like, a runner. Claude prompts interrupt games with a banner.
  - Not doing: recreations of existing commercial games or running commercial ROMs (e.g. Mario) — off the table, and NES's 256×240 would be unreadable at 64×32 anyway.
- Architecture: each app = a view + a reducer slice in `core/`, same golden-frame testing; a single app task still owns state.

### F4 — One controller, many Tidbyts  *(parked — not for a while; user, 2026-12-06. No tasks in any phase.)*
- A DualSense remembers only one paired host. So one Tidbyt holds the controller and **relays presses to the other Tidbyts over WiFi**.
- Home menu → **DEVICES** → pick a Tidbyt to drive; hold PS to come back to your own.
- Tidbyts pair with each other with the same on-screen code as computers (§4b); relayed presses must carry that **paired device token** (device-to-device pairing), never an open `/api/v1/input`.
- The remote Tidbyt's screen shows which controller / Tidbyt is driving it.

## 7. How to get things done (cheat sheet)

| I want to… | Skill | Command |
|---|---|---|
| check my setup | — | `python3 tools/tb.py doctor` |
| build | tidbyt-build | `python3 tools/tb.py build` |
| flash + verify boot | tidbyt-flash | `python3 tools/tb.py flash && python3 tools/tb.py monitor` |
| read logs / debug a crash | tidbyt-debug | `python3 tools/tb.py monitor [--no-reset] [--grep X]` |
| find the device | tidbyt-ip | `python3 tools/tb.py ip` |
| run tests | tidbyt-test | `python3 tools/tb.py test [unit|integration|device]` |
| check the shell task's stack | tidbyt-test | `python3 tools/tb.py stack` (also a warning in every `tb.py build`) |
| soak a freshly flashed device | tidbyt-test | `python3 tools/tb.py smoke --url http://claude-tidbyt.local --seconds 120` (ask first) |
| run without hardware | tidbyt-sim | `python3 tools/tb.py sim` |
| connect a Claude Code install | tidbyt-connect | any computer: `curl -s http://claude-tidbyt.local/connect.py \| python3 - --url http://claude-tidbyt.local --yes` (`--remove --yes` to undo) · this repo: `python3 tools/tb.py connect --url http://claude-tidbyt.local` (diff) then `--yes` |
| fix a unit's LED colours | — | `python3 tools/tb.py display --order brg` (over USB; `rgb rbg grb gbr brg bgr`) |
| go back to stock | tidbyt-restore | `python3 tools/tb.py restore --image backups/stock-gen1-v31953-20261206.bin --yes` |
| update plan + docs | tidbyt-docs | — |

## 7b. Testing

| Suite | Run | What's in it | Time |
|---|---|---|---|
| Unit + golden frames | `pio test -e native` (or `python3 tools/tb.py test unit`) | `test/test_app` reducer + screens · `test/test_router` HTTP API, auth per link, MCP, status page, WiFi setup · `test/test_snake` · `test/test_hooks` parser + reply JSON · `test_tether`, `test_jsontrim`, `test_diag_pad`. Shared driver: `test/harness.h` | ~5 s |
| Integration | `python3 -m pytest -q test/integration` | the simulator over **direct / tether (USB bridge) / wifi** (`simfixtures.py`); `TIDBYT_URL=…` adds the real device. API edges, WiFi setup, the exact `curl` hooks `tb.py` writes, `tb.py connect`, `repoint.py`; the core on a device-sized stack (`test_stack.py`), `tb.py stack` / `smoke` logic | ~35 s |
| End-to-end | `python3 -m pytest -q test/e2e -k <name>` | real `claude -p` against the sim (costs API calls: run the ones you touch) | ~10 s each |
| Device | `python3 tools/tb.py test device` | flashes a test image: only with the user's go-ahead | — |
| Stack (static) | `python3 tools/tb.py stack` (warning in every `tb.py build`; `--strict` fails) | worst shell-task path from the device ELF + GCC call graphs vs `SHELL_STACK_BYTES` − 1 KB | ~1 s |
| Smoke (device) | `python3 tools/tb.py smoke --url … --seconds 120` | post-flash soak: every endpoint; fails on reboot, stalled frames, stack/heap floors, silence. Ask first | 1–2 min |

### Stack (set 2026-12-06)

Device-only crash class: the shell task has `SHELL_STACK_BYTES` (10240, `core/core.h`); the Mac has 8 MB. Three layers:

1. **Constrained-stack sim (default for every integration test).** `src/host/core_stack.c`: every core call (router,
   reducer, tick, render, pad/network setters) runs on a thread whose usable stack is exactly 10240 B with a PROT_NONE
   guard page under it; the stack is painted, so health reports `stack_free_shell` / `stack_used_shell_max` /
   `stack_avail_shell` (10192 after the job loop's own frame). Overflow = SIGSEGV with `CORE STACK OVERFLOW` in the sim
   log. `--core-stack 0` = old behaviour; `--stack-selftest N` proves the guard. Frames are rendered headless too (as on
   the device). Covers the core; the shell's own frames (`shell_task` 640 B, `handle`, ESP_LOG) are layer 2's job.
2. **`tb.py stack` (static, device build).** `-fstack-usage -fcallgraph-info=su` on our component; `tools/stackcheck.py`
   takes every function's frame from its Xtensa `entry a1, N` in the ELF (so cJSON, newlib printf, FreeRTOS count),
   our edges from GCC's `.ci` (objdump drops ~3% of call edges after alignment padding), resolves indirect calls (long
   calls via `l32r`, `app_def_t` callbacks by struct offset, shell transports, a curated library table), charges bounded
   recursion (cJSON × `JSON_MAX_DEPTH`, newlib `__sbprintf` × 2), ignores abort/assert, adds 512 B for FreeRTOS's
   interrupt + coprocessor frames, and fails above 10240 − 1024.
3. **`tb.py smoke` (device, after a flash).** Real frames, real heap, real radios.

Measured 2026-12-06 (this build):
| | used | free of 10240 |
|---|---|---|
| Device in the field (user, before this work) | ~6 KB | ~4 KB (`stack_free_shell`) |
| `tb.py stack` worst static path | 7760 + 512 reserve = 8272 | ~1968 (path: hook reply → `prompts_press` → `allow_reply` → cJSON parse of the suggestions at depth 24 → `psram_malloc` OOM log → newlib printf ×2 + lazy stdio init) |
| Sim, idle (tick + render + health) | 2.7–3.3 KB | ~7 KB |
| Sim, hostile workload (`test_stack.py`) | 5800 | 4392 |
| Sim, hook nested 23 deep (before the fix it overflowed at ~45) | 6912 | 3280 |

Calibration (`tb.py stack --host`): the same 194 core functions have **1.84×** bigger frames on the host (clang arm64,
23200 B) than on Xtensa (GCC, 12592 B) — clang inlines more into one frame (`view_claude_home` 1200 vs 304, `router_handle`
816 vs 256). Library code differs the other way round only a little (macOS `vfprintf` ≈ newlib's 800 B + callees). So a
path the sim survives with ≥ 2 KB free is very likely fine on the device; the static report covers what the workload
never executes (error/OOM paths). **Margins:** sim test ≥ 2048 B free after the hostile workload; static budget
10240 − 1024 (+512 reserve). Before the JSON depth guard, the static worst was unbounded (cJSON's own limit is 1000
levels ≈ 128 KB of stack).

Found and fixed by these tools: cJSON recursion on deep bodies (`json_parse_bounded`, `JSON_MAX_DEPTH` 24, every body the
core parses — including the unauthenticated `POST /api/v1/pair`); `str_copy` cutting UTF-8 characters (invalid
`/api/v1/state` JSON); `bridge.py` dropping a request on a non-object / very deep hook body.

### Espressif QEMU (evaluated 2026-12-06): not now

- **Tooling:** Espressif's `qemu-system-xtensa` (esp-develop-9.0.0, macOS arm64 build) needs Homebrew `libgcrypt`,
  `libgpg-error`, `libslirp` (checked with `otool -L`; `glib`, `pixman`, `sdl2` are already here). Not installed (rule:
  nothing extra on the Mac without asking), so nothing was booted.
- **What `-M esp32` gives:** both LX6 cores, SPI flash image, UART0, timers, eFuse, RNG, crypto, PSRAM (up to 4 MB),
  and `open_eth` Ethernet with `-nic user,model=open_eth,hostfwd=…`. Real Xtensa frames + newlib + FreeRTOS: overflows
  hit the real stack canary, heap caps behave like the device.
- **What breaks for us:** no WiFi radio (`esp_wifi_init` fails; needs a `CONFIG_ETH_USE_OPENETH` netif instead of `net.c`),
  no Bluetooth controller (Bluepad32/BTstack must be compiled out: pad.c stub), no I2S-parallel/LCD DMA (HUB75
  `display_initialize` fails → headless, and the flip-wait wrapper must not spin), 8 MB PSRAM → 4 MB. UART0 works, so
  the USB tether (and `tools/bridge.py` on QEMU's `-serial pty`) would run unchanged.
- **Speed:** TCG emulation of the ESP32 runs at roughly device speed or slower, not "many times faster"; the core is
  timer-driven anyway. The sim stays the fast loop.
- **Verdict:** a `tidbyt-qemu` env (openeth netif, BT + HUB75 stubs behind `TIDBYT_QEMU`, run script with host port
  forwarding) is ~1–2 days plus the brew deps, and would mostly re-cover what the constrained-stack sim + `tb.py stack`
  + `tb.py smoke` now cover cheaply. Revisit if the pain moves to IDF-level bugs (httpd/lwIP behaviour, heap
  fragmentation over hours) that the sim can't reach.

Rules:
- **Every new feature lands with unit tests in the core** (happy path *and* failure paths: bad input, full tables, timers across the 2³² ms wrap, hostile strings), **plus an integration test if it crosses HTTP** (new endpoint, new hook, anything the bridge or WiFi carries). Bug fixes land with a regression test that fails without the fix.
- New screens get a golden frame. Regenerate with `UPDATE_GOLDEN=1 pio test -e native` only for an intended change, then **look at it** (`python3 tools/tb.py png --scale 8 test/golden/<name>.ppm` → `logs/<name>.png`).
- Test names say the behaviour (`test_circle_is_back_on_every_screen`), not the function.
- The effect list holds `FX_MAX` (16) effects per call: a test that loops over many requests drains it with `fx_free(&fx)`.
- Before a commit: unit + integration + `python3 tools/tb.py build` all pass.

## 7c. Architecture rules (set 2026-12-06 — details in docs/architecture.html "Module map" / "Runtime model")

**Who owns state.** `app_t` belongs to ONE task (device: the shell task; sim: its loop). Nothing else reads or writes it:
other tasks post events (`shell_post_*`). Inside the core each field has one owner module (listed in `core/app_internal.h`
and next to the field in `app.h`): sessions → `claude/sessions.c`, prompts → `claude/prompts.c`, menu → `menu.c`,
an app's own state → its `apps/<app>.c`, computers → `pairing.c`, overlays → `overlays.c`. Other modules read, the owner writes.
Pages/JSON (`api_json.c`, `web.c`, `status_page.c`) only read.

**The contract.** Events in: `core/core.h` (router_handle, app_on_pad_press / app_on_press, app_on_request_closed,
app_on_tick, app_set_* from the shell). Effects out: `core/fx.h`, built only with the `fx_*` constructors. The core never
does I/O, never blocks, is pure C (no ESP-IDF include; `#ifdef ESP_PLATFORM` only in `log.h` / `util.h`).

**Add an app (e.g. a game):** a `VIEW_X` + `MENU_APP_X` in `app.h`, its state as one struct field of `app_t`, one file
`core/apps/x.c` defining `const app_def_t APP_X` (open / press / tick / hidden_tick / render; `leave` if it holds a resource,
like PAIR CONTROLLER's BT search), one line in `apps/registry.c`, tests + a golden in `test_app`. ○ in an app → `menu_open()`.
**Add a menu level:** a `MENU_LEVEL_*` + row kinds in `app.h`, rows in `app_menu_items`, a `choose()` case, a row look
in `menu.c`; it inherits the highlight, the per-level selection and ○ = up.
**Add an endpoint:** parse + auth in `router.c` (or `web.c` for browser pages), call the owning module, JSON from
`api_json.c`; a unit test in `test_router` and an integration test over direct / tether / wifi.
**Add a service (driver):** in `platform/esp32/`, its own task or callbacks; talks to the core only by posting events and
by executing an effect kind; a sim twin in `host/sim_main.c` so integration tests cover it.

**Stack + memory.** Shell stack 10 KB: no local above a few hundred bytes on any core path (big buffers: `static` +
`CORE_PSRAM_BSS`, the core is single-task so statics are safe — never re-enter an entry point). Report the deepest new
call path when adding depth (`tb.py stack` prints it; the sim crashes on an overflow). Parse request JSON only through
`json_parse_bounded()`. Internal RAM is for WiFi / BT / DMA: app data in PSRAM (`EXT_RAM_BSS_ATTR`, cJSON hooks).
No per-frame allocation; no new task without measuring heap and stack (`/api/v1/health` `stack_free_shell`, `heap_*`).
BTstack calls from other tasks go through `btstack_run_loop_execute_on_main_thread`, one queued registration at a time,
never before the run loop exists (pad.c shows the pattern).

**Testing.** Every behaviour change: unit tests in the core (happy + failure paths, 2³² ms wrap), a golden for every new
screen (look at it), an integration test if it crosses HTTP. Before a commit: `pio test -e native`,
`python3 -m pytest -q test/integration`, `pio run -e sim`, `python3 tools/tb.py build`.

## 8. Log

- **2026-12-06** — Recon: Gen1 / ESP32-D0WD-V3 / 8MB PSRAM / stock v31953. Stock flash backed up. Confirmed Claude Code `http` hooks + `PermissionRequest`/`AskUserQuestion`/`Stop` reply semantics make the Tidbyt a direct hook endpoint. Wrote tb.py, skills, plan, architecture + presentation. Baseline `pio run -e tidbyt` builds (2m08s). Found x86-only PlatformIO cmake (Rosetta popup). Chose self-describing device + on-screen pairing for zero-setup opt-in. **Decided: C17 + simulator.** Next: Phase 1.
- **2026-12-06** — Spike S1 started on `spike/s1-bluepad32`: Bluepad32 4.2.0 + BTstack integrated, spike firmware builds. PIO gotcha: project CMake must `list(APPEND EXTRA_COMPONENT_DIRS …)` after `project.cmake` (a `set()` hides `src/` → "Couldn't find the main target"). Added F1 (standalone LAN) and F2 (progress via hooks) to parking lot.
- **2026-12-06** — Spike S1 on device: BT + display stable. Added pixel-exact screen grab + health over serial/HTTP (`tb.py screen|health`). Found: pyserial default open resets the ESP32 on macOS (fixed: assert DTR+RTS first); IDF default CPU 160MHz → set 240.
- **2026-12-06** — DualSense paired (auto-connect, no picker): BT Classic HID works, 392Hz reports, max gap 19ms without WiFi. Work constraint (VPN, no device WiFi) → added **USB tether** transport via a localhost bridge; LAN mode stays for home.
- **2026-12-06** — Started Phase 1 early: `src/core/` exists; controller visualiser promoted to Diagnostics → Controller (`core/ui/view_diag_pad`), 6 native tests incl. 2 goldens; spike renders through core. Priority clarified: USB tether before WiFi. Added F3 app suite (Claude / Diagnostics / original Arcade).
- **2026-12-06** — North star set: multi-session, multi-computer Claude Code control is the priority; apps parked. Multi-computer needs network reach → device WiFi (home) or bridge LAN relay (work).
- **2026-12-06** — Steps 1–3 done: core app + router + views, simulator, 30 unit / 12 integration / 2 e2e tests green. Real Claude Code (2.1.337, `-p`) drove the sim: PermissionRequest parked → ✕ via API → tool ran. Learnings: hooks split into `/hooks` (status, instant `{}`) and `/hooks/decide` (parks) so the `*` and `AskUserQuestion` PreToolUse matchers never collide; `-p` sessions send no SessionStart (core auto-creates sessions); real payloads also carry `prompt_id`, `effort`, `duration_ms`, `background_tasks`. Env note: `/usr/local/bin/claude` is a stale broken npm global; tests prefer `~/.claude/local/claude`.
- **2026-12-06** — **USB tether works on the real Tidbyt.** Promoted spike S1 into the real firmware (`src/platform/esp32/`: shell = single app task, pad, tether_uart, display); removed the stock HDK app sources and the Gen2 env (S3 has no BT Classic). Contract suite (11) + real `claude -p` e2e pass over USB; 0 garbled frames among ~600 interleaved log lines; health RTT ≈100ms, screen ≈0.9s at 115200; internal heap ≈88KB free after BT. Bugs found on hardware: (1) BTstack asserted at boot because the first lightbar effect ran before `btstack_init` → pad defers until BT is up; (2) IDF newlib has no `flockfile` → frames go straight through `uart_write_bytes` (atomic per call); (3) GCC `-Wformat-truncation` catches what clang doesn't → device build is part of the loop. Added `POST /api/v1/reset` (clear board; also gives device tests a clean slate).
- **2026-12-06** — Home menu (PS): sessions + apps (Controller test moved into the core; Create still toggles it). Home screen restyled like the Claude Code terminal (spinner line, ⏺ tool line, ⏵⏵ mode · N shells footer). Permission prompt buttons are focusable. `tb.py connect/disconnect/where`. Started the request catalogue (§0b).
- **2026-12-06** — ○ = Esc. Docs confirmed `continue:false` (PreToolUse/PostToolUse) and PermissionRequest `interrupt:true`. e2e with real `claude -p` on sim and device: ○ during `sleep` → stop delivered on PostToolUse, later commands never run; ○ on a permission → no fallback attempt (control: △ → fallback attempted).
- **2026-12-06** — ○ feedback is now honest: STOPPED (red ■, long buzz) when the stop actually landed; FINISHED FIRST (short tick) when Claude's reply was text-only and ended before any tool call. Prompted by ○ presses during text-only replies that were silently dropped.
- **2026-12-06** — Second unit ("factory 2", MAC 24:4c:ab:e2:23:74) flashed over plain USB: auto-reset into download mode works, no IO0 wire needed; efuses show no flash encryption / secure boot. Full flash backed up first (`backups/stock-factory2-244cabe22374-*.bin`). `tb.py backup` now reads in 256KB MD5-verified chunks, resumes after a dropped link, and names files by MAC.
- **2026-12-06** — RULE (user): nothing installed or left running on the Mac. The Tidbyt is a network service; a skill tells Claude how to connect (hooks in settings), that's all. Login-agent idea dropped (never installed). USB bridge demoted to a dev/debug tool run inside a session; port commands stop it. Next: device WiFi + HTTP server + mDNS so the product needs no Mac software.
- **2026-12-06** — Pencilled in the security model (§4b): computers pair by typing the code shown on the Tidbyt into Claude → per-machine token; token gates everything but pairing/setup; `/input` off in production; plaintext HTTP accepted for home v1 with TLS pinning as the upgrade path.
- **2026-12-06** — User approved the F4 idea "one DualSense, several Tidbyts" (the Tidbyt holding the controller relays presses to other Tidbyts over WiFi; DEVICES menu; device-to-device pairing token), then parked it: not for a while. Recorded in §0b/§6b only, no tasks.
- **2026-12-06** — **WiFi transport (phase A) built**, sim-verified; device run blocked (no `.env`; also the Mac's CP2102N port refused `tcsetattr` → needs a replug). `net.c` (STA, backoff reconnect, mDNS `claude-tidbyt.local` + `_claude-tidbyt._tcp`), `http_wifi.c` (async esp_http_server: parked decisions never block; replies + hang-ups both on the httpd task; PSRAM bodies, trimming, 413 >1MB), router auth by link (USB trusted, WiFi needs `X-Tidbyt-Token`, minimal health otherwise), IP on the idle screen + Home network row, `tb.py connect --url http://claude-tidbyt.local` (discover → token check → literal-token hooks, diff redacted). Tests: 61 unit, 63 integration (+ new `wifi` param; 15 network-only cases skip on direct/tether), real `claude -p` e2e through the sim in WiFi mode. Learned: IDF 5.x dropped mDNS from core (registry component); httpd still selects async sockets, so a hang-up reaches `close_fn` — the clean hook for "answered in the terminal".
- **2026-12-06** — Merged feat/quick-replies (built in a worktree beside the WiFi agent): quick replies at Stop (□ wait for me), EDITS button (real recording: file-write "always" = setMode acceptEdits), focus word (`POST /api/v1/focus` + `tidbyt-focus` skill using ${CLAUDE_SESSION_ID}; reads URL+token from hook settings at run time). 69 unit, 63 integration, 6 new real-Claude e2e on direct + wifi.
- **2026-12-06** — Tidbyt looked out of sync with the terminal: this session's hooks were off and the bridge stopped, so the last state stayed on screen with a live timer. Now a working session with no hook for 3 min shows grey **NO NEWS · <time> AGO** (no fake spinner, no ○ STOP hint), grey in Home too.
- **2026-12-06** — Pencilled in §4c: WiFi setup via the Tidbyt's own setup network + web page (captive portal), password write-only in NVS; `.env` becomes a dev shortcut.
- **2026-12-06** — Pencilled in §4d: update over WiFi (OTA into the existing app0/app1 slots, rollback), then a tiny supervisor `factory` partition that can always get on WiFi and take a new image; updates need a paired token + a confirm on the device. Also: user's ○ stopped me mid-command (PreToolUse deny) — the stop works on this session.
- **2026-12-06** — Request logged: interactive session screen (select ⏵⏵ mode to switch it, select N SHELLS to see them). Constraint: mode changes ride on a hook answer → queued until the next permission prompt.
- **2026-12-06** — Lines 2–3: use Claude's own Bash `description` (already in every hook) instead of the raw command on the session screen; prompts show description + real command. Logged the watchOS-style UX model (underline → ✕ opens a screen → ○ back) under the interactive-screen request.
- **2026-12-06** — ○ = back everywhere (✕ → STOP CLAUDE? to stop); SNAKE app; WiFi setup built end to end on the device (setup network up, 12 networks scanned, page served). Device crash-looped on the first try (sys_evt stack overflow from the scan handler; internal RAM 5KB) → fixed: scan buffer static, sys_evt 3.5KB, WiFi RX/TX static buffers 16→6, app state + framebuffer in PSRAM → 33KB internal free after BT. Backlog items added: memory budget, other controllers, second Tidbyt on WiFi, WiFi day-2.
- **2026-12-06** — Hooks are now `curl -sf … || true` command hooks (no extra software; Tidbyt unreachable = silent, no more ECONNREFUSED noise); e2e 18/18 with real Claude Code. PAIR CONTROLLER app; BT search off by default. Planned: one controller per Claude session; Switch / Switch 2 controllers.
- **2026-12-06** — System model written down (§4a): apps vs services vs the one shared radio. WiFi settings now come from your shell / .env over USB (`tb.py wifi`), saved to NVS on success; the phone setup network is parked (BT starves it; pause-BT-during-setup built, unproven).
- **2026-12-06** — *(MCP server later removed, see below)* MCP server on the Tidbyt, step 1 ✅: POST /mcp (Streamable HTTP, JSON replies, token like the rest of the API), tools `status` + `set_focus` (finds the calling session through its PreToolUse hook). Real Claude Code e2e passes over direct/tether/WiFi; live on the device. Next: pairing by on-screen code (per-machine tokens), then a `connect` tool that writes the hooks.
- **2026-12-06** — `.local` lookups 5 s → 0.2 s: the Tidbyt had no IPv6, so macOS waited 5 s for the AAAA answer; it now takes a link-local IPv6 (mDNS answers both). Settings use `claude-tidbyt.local` again. New skill `tidbyt-repoint` (standalone repoint.py: rewrites every Tidbyt hook + MCP entry to the current address). Status page lists the endpoints + the `claude mcp add` line (never the token). Power-on: countdown screen only if never paired; otherwise normal at once with a quiet 30 s search (paired controllers reconnect with PS any time).
- **2026-12-06** — Controller-approved pairing ✅ (§4b): a computer POSTs /api/v1/pair, the Tidbyt shows CONNECT <NAME>? CODE nnnn over everything, ✕ approves and that computer gets its own 32-hex token (saved in NVS, max 8, oldest replaced), ○ refuses (10 s cooldown), 60 s expiry, token handed over once. PS → COMPUTERS lists/removes them; status page lists names. `tb.py connect` reuses a working token or pairs (`--pair`, `--mcp`). The flashed dev token still works. Next: web onboarding page (browser pairs the same way, then shows status + YES/NO).
- **2026-12-06** — Performance pass on "sluggish scrolling". Causes: (1) tickers step 1 px / 50 ms but frames came every 33 ms at whatever time the loop woke → each pixel showed for 1 or 2 frames, irregularly (judder); (2) every frame, changed or not, was written to the panel, and the HUB75 driver's `flipDMABuffer()` busy-waits ~1.5 panel scans (~10 ms) per frame on the app core; (3) app task and httpd shared priority 5 on core 1. Fixes: `core/frame.c` pacer (25 ms absolute grid, frames rendered at grid time → every ticker step lasts exactly 2 frames), change detection (identical frames not pushed), flip wait sleeps instead of spinning (linker `--wrap`), app task prio 6. Health gains `frames_pushed/unchanged/late`, `render_us_max`, `push_us_max`, `flip_us_max`, `panel_hz`, `stack_free_shell`. Not yet measured on the device.
- **2026-12-06** — Test audit (§7b): unit 77 → 154 (core suite split into `test_app` / `test_router` / `test_snake` on a shared `test/harness.h`), integration 73 → 109 (API edges over direct/tether/wifi, the `curl` hooks `tb.py` writes, repoint). Bugs found and fixed, each with a regression test: long machine names (>19 chars) or session ids opened a new session on every hook; leaving PAIR CONTROLLER by PS/Create/a prompt/reset left the controller search on; "NO NEWS" / hint / elapsed timer not safe across the 2³² ms wrap (two goldens had shown NO NEWS 1193H2M); home footer still said ○ STOP (now ✕ STOP); `/status` answered on the WiFi setup network; the MCP 401 body was invalid JSON; a non-string WiFi password was taken as "open network"; MCP set_focus could label another machine's session when the host name was long.
- **2026-12-06** — Switch controllers (worktree branch, waiting for hardware): controller kind in `pad_state_t`, `core/padmap` (positions → roles, per-kind face layout: Switch A = yes by default), button labels from one helper (A B X Y / HOME on Switch pads), CONTROLLER SETTINGS app saved to NVS, player-LED fallback for no-lightbar pads, sim `--pad`. Bluepad32 4.2.0: Switch Pro + Joy-Con yes, Switch 2 no. 93 unit (+8 padmap, +8 app; 10 new goldens), 82 integration (+9: test_controllers on direct/tether/wifi).
- **2026-12-06** — LANDER game (worktree branch): fixed 25 ms Q16 physics (deterministic per seed), procedural ridge + 2 pads, stars, flame, pixel explosion, rumble on engine-on / landing / crash; hold-to-burn from the real pad's held state (keyboard/API presses pulse 180 ms). Self-contained registry-shaped API (reset / press / set_held + tick → events / render with labels). SNAKE: OPTIONS pauses. Unit 212 (+23 lander, +6 app; 8 new goldens), integration +6 (test_games on direct/tether/wifi).
- **2026-12-06** — Two Tidbyts + "which mode am I in?" (worktree branch): unit names (TIDBYT XXXX, `claude-tidbyt-xxxx.local`, friendly name only while unclaimed by another unit — ESP-IDF mdns probes/defends the hostname and mangles the loser to `-2`, delegated hosts are never probed, so friendly = hostname, unique = delegate); one explicit connection mode (WiFi / USB only / setting up) on the Tidbyt and the page; NETWORK submenu with WIFI ON/OFF, SET UP WIFI, FORGET WIFI (FX_WIFI WIFI_ON/OFF/FORGET, NVS `ctwifi/off`, `ctwifi/nobaked`); one-page web home around add / remove / check a computer; `connect.py --dry-run` / `--status`; sim: `--unit`, `--clients FILE` (approved computers survive a restart), `--tether` alone = USB only. Unit 270 (6 new network/mode/unit + 4 web tests replace 1; 7 new goldens), integration 154 passed / 23 skipped (new test_modes.py, 15 pass + 4 skip by link: mode + via per link, page sections, WiFi off/on + forget from the menu, dry run writes nothing, status before/after install/remove). Not run on hardware.
- **2026-12-06** — Browser home at `/` (Home · Claude · Admin, one 15 KB static page generated from `web/` by `tools/gen_web.py`; live LED mirror via `/api/v1/screen.ppm` once the browser is paired; a 437 B PNG example frame before). Browser pairing + YES/NO from the page (`/api/v1/answer`). Device HTTP now sends 202/403/409/429 as themselves. **MCP server removed** (hooks do everything the product needs; it only added set_focus/status): `/mcp`, `core/mcp.c`, `tb.py --mcp`, tests; connect/disconnect drop a leftover `tidbyt` MCP entry. Admin: one Terminal line to add a computer (`curl …/connect.py | python3 - --url … --yes`) and one to remove its hooks; "paste into Claude Code" kept as the alternative. Known: shell task stack ~2.3 KB free of 10 KB.
- **2026-12-06** — Architecture refactor (worktree branch): `app.c` god-reducer split into `claude/sessions.c`, `claude/prompts.c`, `menu.c`, `overlays.c` and a registry of menu apps (`apps/*.c`, `app_def_t`); router split into `auth.c` / `api_json.c` / `status_page.c`; contract headers `core/core.h` (events in) + `core/fx.h` (effects out); `app_set_pad`. **PS menu is a stack** (user): HOME = sessions + apps only; ✕ on a session → OPEN · STOP CLAUDE · MODE · WORD; ○ = up a level, on HOME back to where you were; `/api/v1/state` `menu_path`. MODE rides on the next YES (setMode is only possible inside a permission answer). Stack/RAM: parsed hook + shell effect list off the stack (~3 KB less on the hook path), core statics to PSRAM (internal static RAM 84.9 → 81.0 KB). pad.c: BTstack posts guarded (no double registration, none before the run loop). See §7c rules.
- **2026-12-06** — DUSTRUN racing game (worktree branch): segment pseudo-3D road (40 segments projected per frame into a 328 B static table, strips filled row by row near→far with hill clipping, scenery + traffic far→near), parallax mesas + moon, fixed 25 ms integer physics (deterministic per seed). Sizes: `dustrun_t` 228 B, `dustrun.c.o` 14.3 KB flash + 328 B bss, deepest render chain ≈ 380 B of stack on xtensa (render 80 → overlay 128 → box 96 → text 64). Unit 244 (+30 dustrun incl. a bot that must finish flat-out and must time out at 55% throttle, +5 app; 16 new goldens), integration +6 (test_games on direct/tether/wifi).
- **2026-12-06** — Since the refactor: left stick = d-pad on every pad; per-unit panel colour order (`/api/v1/display`, `tb.py display --order`, unit 2 = `brg`); `connect.py` install/uninstall made idempotent (no duplicate hooks; uninstall removes the computer from the Tidbyt). Docs reconciled with the code: §0b gets an **Open now** list, §5 ticks, §4/§4b/API table describe what was built; MCP marked removed everywhere (log entries above kept as history).
- **2026-12-06** — Pairing screen: per-controller how-to pages (DualSense · Joy-Con · Switch Pro, one ticker lap each, starting with the kind used last); button labels already follow the controller through `ui_role_btn` (shared by every screen), and now the last controller kind is saved in NVS (`ctpad`/`kind`) so a Switch household sees B/X, not ○/△, right after a restart. Multiple controllers at once parked on the backburner (§0b).
- **2026-12-06** — Hooks audit + fixes (worktree branch): ExitPlanMode allow echoes the untrimmed plan as `updatedInput` (≤ 32 KB kept whole in transit; bigger → terminal); StopFailure (red RATE LIMIT…, card leaves THINKING); subagents counted by `agent_id` (internal agents ignored); PostToolUseFailure / PermissionDenied / SessionEnd reason / SessionStart source / Notification types / background task names used; `--connect-timeout 1` on status hooks, `statusMessage` on decide hooks. Then (user) □ arming replaced by DONE · NEXT? for every finished session: an `asyncRewake` Stop hook long-polls `/hooks/next`, a pick exits 2 and wakes Claude; own poll table (3). Unit 226 → 254, integration now 144 passed + 19 skipped (incl. the real `sh` one-liners: exit 2 + stderr on a pick, exit 0 on typing / THAT'S ALL / unreachable). Hand-written fixtures in the 2.1.337 reference's shape (StopFailure / ExitPlanMode can't be triggered on demand in `-p`). Next: try NEXT? and an ExitPlanMode approval in a real interactive session.
- **2026-12-06** — Testing for device-only bugs (worktree branch; asked after a shell-task stack overflow crashed the unit; decided: no full VM). (1) The sim runs the core on the device's exact 10 KB stack with a guard page, on by default for every integration test; health reports the high-water mark. It found a real crash at once: cJSON recursion on a hook ~45 deep (or `[[[[…` to the unauthenticated `POST /api/v1/pair`) → every body the core parses now goes through `json_parse_bounded()` (`JSON_MAX_DEPTH` 24). Also fixed: `str_copy` cut UTF-8 characters (invalid `/api/v1/state` JSON), `bridge.py` dropped non-object hook bodies. Hostile workload: 5800 B used / 4392 free (host). (2) `tb.py stack`: static worst path from the device ELF + GCC call graphs, 7760 + 512 = 8272 of 10240 B (~2 KB free; was unbounded before the depth guard); runs in every build as a warning. Host frames are 1.84× Xtensa's for our code. (3) `tb.py smoke`: post-flash soak (not run on hardware yet). (4) Espressif QEMU evaluated: needs brew deps + BT/WiFi/HUB75 stubs, no speed-up → not now (§7b). Unit 226 → 230, integration 133 → 156 passed (+19 skipped).
- **2026-12-06** — Researched over-the-network updates (OTA with rollback → recovery app → script VM for apps); parked on the backburner; report in `docs/research/ota.md`.
- **2026-12-06** — SCREENSAVER app (PS menu, after the games): seven original procedural scenes — AURORA, PLASMA, LAVA, WARP, RAIN, MOIRE, FIREFLIES — each a pure function of the clock (integer math, a 65-entry quarter-sine table, no images, no allocation; state 20 B); 30 s each with a 1.2 s fade through black; ✕/→ next, ← previous, △ hold, ○ back; the "!" when a prompt waits. ~0.08 ms per frame on the host. 📌 Later: start it by itself after N idle minutes on the home screen (ask first).
- **2026-12-07** — ABOUT app (PS menu, last row): 8 pages (↑/↓, ✕ wraps, ○ back) — this Tidbyt (unit, Tidbyt name, uptime), firmware (version, git commit, build time), network (mode, IP, MAC), memory (RAM + min, PSRAM, core stack free), display (late %, frames, colour order), controller (kind, name, Hz, battery), storage (flash, firmware size, its slot), Claude (computers, sessions, waiting). Build stamp: `extra_scripts/version.py` writes `build_info_gen.h` (commit, "+" if uncommitted, local build time) into the build folder for the device and the sim; unit tests get "-". **Tidbyt name** (e.g. DESK; A–Z 0–9 space - ., max 12) to tell units apart: set on the page (This Tidbyt section, token or USB) via `POST /api/v1/tidbyt_name`, saved in NVS `ctunit/name`, shown in the header / tab title / ABOUT / health / home. Health now also has commit, built, display_order, tidbyt_name (+ device mac, flash_size, app_size, app_slot). Fixed: the sim's `[tether]` tests (macOS ptys refuse 921600; tether.py falls back on a pty only).
- **2026-12-07** — READ view (big text; asked: "a full scroll over bigger text of what's going on … that's a big message that should be the full screen almost"). △ on a session's screen (footer hint "△ READ"), or PS → session → **OPEN BIG** (next to OPEN), shows the session's latest words in a new 5x7 proportional font drawn double height (~10 letters across, 14 px), scrolling at 40 px/s after a 1.5 s hold (↑/↓ fast/slow), fading in when new words arrive; header = state · nickname/project/tool · waiting "n!", footer = who · how long ago · n/N + a progress line. ○ or △ leave; prompts and the menu come back to it. Text sources: your prompt (UserPromptSubmit), Claude's final message (Stop `last_assistant_message`), and Claude's **narration between tool calls** ("⏺ Merging…"), which no hook carries — our PreToolUse hook command now reads the session transcript's latest assistant text (plain sh/grep/sed, ~15 ms, `tidbyt_say`); a fingerprint keeps last turn's words from coming back after your prompt. Cleaned on the device (UTF-8 punctuation → ASCII, markdown/emoji dropped, ≤ 256). Shown on the web page's session cards too. Re-run connect to get the narration (older hooks: prompt + final message only).
- **2026-12-07** — READ is now a **teleprompter** (asked: "the text looks bad, it needs to be more stylized. maybe it's text in horizontal rows scrolling vertically slowly?"). The words are word-wrapped (at spaces, or after a hyphen) into rows of the 5x7 font at 1x, three 8 px rows under a slim header, ~10 letters a row (the 3x5 font would fit four rows of 16 but is too small at 10 ft; a bold option exists in the font, off). They creep UP 1 px at a time, 8 px/s (↑/↓: 5 / 8 / 20), hold 2 s on the first rows and 3 s on the last (which line up exactly like the first), fade out and start over; rows dim as they slide in at the bottom and out at the top; new words slide down into place and fade in. Claude's words warm white, yours soft cyan with "YOU" in the header; a progress tick on the right edge. Header = state · name, else project, else the spinner word — never an id (a folder named like a session / agent id is skipped: the likeliest source of the "019CD1165ED38F" seen on the device) · YOU · n/N · n!. The old footer (who · how long ago) is gone: the rows use the whole screen.
- **2026-12-07** — READ shows the whole **exchange** (asked: "I want it to show the response text too ... at the moment it's just showing 'yes' from me. maybe it should rotate between the current request/response"). Each session now keeps both: your latest prompt (`you`) and Claude's latest words (`said`: narration or final message). A new prompt no longer wipes Claude's last reply; it stays until Claude says something new. app_t is in PSRAM, so the extra 256 B x 12 sessions costs no internal RAM. READ plays one looping script: your prompt in cyan (header "YOU" while it's on top, only if the spinner word still fits whole; tight words drop their "..." first), a faint dotted rule, then Claude's words in warm white with no label. It holds 2 s at the start, 2 s again with Claude's first row on top, and 3 s at the end. When Claude's words change it restarts on them, and your prompt comes round on the next lap. With only one part it shows just that; the grey "what it's doing" line appears only when nothing was said. Checked: the Stop hook's long `last_assistant_message` survives trimming (bridge and core jsontrim keep the first 1024 chars; READ keeps 255; unit-tested through hook_body_compact). State JSON: `you`, `you_s` plus `said`, `said_s` (said_by is now "claude" or ""). The web Sessions card shows a You line and a Claude line.
- **2026-12-07** — WiFi setup keeps the controller (user: "the wifi setup screen still breaks the connection to the controller"; worktree branch `fix/setup-keeps-controller`). Why it was paused (5687feb): a DualSense in active mode streams 200-450 reports/s (logs 2026-12-06 19:43: 213-450 Hz with the setup network up), which starved the SoftAP so phones couldn't find it. Memory was not the reason (same logs: 28.8 KB internal free, low-water 22.7 KB, with BT connected + SoftAP + httpd; the BT controller's memory is reserved at boot either way). Now, while the setup network is up: no BT searching, the controller's link goes to **sniff mode** (anchors every 15-20 ms, about 50 reports/s), and the coexistence scheduler prefers WiFi (`pad_quiet`). ○ closes setup with the controller as everywhere else; if a phone still can't see the network, □ on the setup screen turns the controller off for the rest of setup (the old behaviour; the 5-minute auto-close remains the way out). Every link mode change is logged (`pad: link 0x.. now SNIFF (interval 32 slots = 20.0 ms)` or `mode change FAILED` if a controller refuses). Also: the tracked `sdkconfig` still had the 115200 / UART_DEFAULT console (fd07244 changed only `sdkconfig.defaults`, which `sdkconfig` overrides), so a clean checkout built 115200 firmware while the tools talk 921600: fixed. Unit 318.
- **2026-12-07** — WISP removed (user: "I dont like the game 'wisp' please remove it") and replaced by PRISM, an original horizontal shoot-'em-up (user asked for a Gradius clone; built in the genre with its own name, ship, enemies, upgrade system and look). Fixed pools (16 shots, 14 enemy bullets, 10 enemies, 3 shards, 8 explosions), `prism_t` ≈ 1.4 KB, deterministic per seed; a bot reaches guardian 1 in 10/10 seeds and dies between stages 2 and 5 (avg 3.7): stage 1 is gentle, the ramp is real. Host cost ≈ 0.005 ms per step + frame.
- **2026-12-07** — The controller as a REMOTE for Claude Code, verified end to end against real interactive Claude Code 2.1.337 (new `test/e2e/test_remote_e2e.py`, a pseudo-terminal driver `test/e2e/ptyclaude.py`: no tmux; `--setting-sources project,local` keeps this Mac's own Tidbyt hooks out of the test sessions; opt-in `CLAUDE_E2E=1`, which `tb.py test e2e` sets; evidence in logs/e2e/). Works: **DONE · NEXT?** (asyncRewake Stop hook wakes Claude with the reply), **AskUserQuestion** answered on the Tidbyt ("Which fruit?"="Banana" in the tool result), **ExitPlanMode** approved on the Tidbyt (plan echoed whole, carried out). Fixed: **MODE** — a mode picked in the PS menu used to wait for a YES to a permission prompt (never, in auto mode); now the main agent's next *safe* tool step (Read/Grep/Glob/LS/TodoWrite/ToolSearch, path inside the project, not a subagent) answers PreToolUse `permissionDecision:"ask"`, and the PermissionRequest that follows (same tool, ≤30 s) is answered at once with allow + `setMode` (verified: acceptEdits → plan, plan then refused the Write). Never forced on anything that changes things (Bash, edits, web): those still carry it on your YES. MODE menu gains AUTO (a valid setMode target per the hooks docs); rows say "APPLIES AT CLAUDE'S NEXT STEP". New: **SAY** — `POST /api/v1/say {session_id, text}` (authed like other page actions, never the setup network) queues a note delivered once at the main agent's next tool step as `hookSpecificOutput.additionalContext` (verified: queued during `sleep 4`, Claude's next message started with PINEAPPLE), or, if the session is done, at once as its NEXT? reply (wakes it). Plumbing only; the SAY deck UI is next.
- **2026-12-07** — Web page REMOTE (`#s-remote`, near the top, beside a big copy of the live screen): drive the Tidbyt with no controller. D-pad, the four face buttons where the controller in use has them (home.controller.remote: names + face positions; PS names by default), PS/OPTIONS/CREATE, L1/R1/L2/R2; YES/BACK/MENU role tags; keyboard (arrows, Enter yes, Esc back, M menu, O, A/S, Q/W, 1/3); press-and-hold via `POST /api/v1/input {action: down|hold|up}` (holds let go by themselves 0.9 s after the page goes quiet; games read them through `app_held_roles`). Same auth as the page's other actions (token or the USB link), never the setup network. The mirror now also works over the USB link without a token and refreshes right after a press. Empty CLAUDE screen and the power-on PAIR? ticker say NO CONTROLLER? OPEN HTTP://<ip> when no controller is connected.
- **2026-12-07** — Session **NAME** (user: "pick a nickname ... select letters in the alphabet, and there is a list of like 300 possible suggested names ... lets not call it nick name lets just call it name"). User-facing word is NAME everywhere (device, web page, skills); code keeps `session_t.focus` and the API answers `name` + the older `nickname` / `focus` (POST `/api/v1/name`, `/api/v1/nickname` and `/api/v1/focus` all work). PS → session → NAME: **PICK A NAME** (315 suggested names from `web/names.txt` → `src/core/names.c` via tools/gen_web.py; A-Z, ≤ 8 letters so the pick shows 2x big; ↑/↓ one, ←/→ or L1/R1 a letter, ✕ pick; starts on the current name or the repo's letter) · **TYPE A NAME** (A-Z 0-9 space . - keyboard + ✓ key; □ delete, OPTIONS or ✓ save, ○ cancel; starts from the current name) · the repo · the branch · NO NAME (automatic). The old fixed words (TESTS DOCS BUILD REVIEW FIX DEPLOY) are in the 315. Web Sessions: Name field with the suggestions as a drop-down (GET `/api/v1/names`, open, not on the setup network) + a Suggest button (a name no other session uses). apps/name_pick.c; tests: 6 unit + endpoint tests, 6 goldens, integration test_names.py.
- **2026-12-07** — **Rename computers** (user: "I want to be able to rename computers ... they all say 'browser macintel'"). Web page Computers: click a name (or Rename) → edit inline, Enter saves / Esc cancels; each card says what the computer used its key for since the Tidbyt started (Claude Code hooks, with the host they send / a browser) and marks *this browser*; *Tidy duplicates* (after a confirm) forgets every same-named computer but the most recently seen one (never this browser). `POST /api/v1/computers/name {index | self:true, name}` (token or USB, never the setup network; 1-23 printable ASCII, trimmed; saved with FX_CLIENTS_SAVE). On the Tidbyt: PS → COMPUTERS → □ RENAME opens the NAME keyboard (up to 23, upper case; empty keeps the old name; forgotten meanwhile = nothing saved); the selected row says CLAUDE CODE / BROWSER; the footer names the controller's buttons. Connecting a browser suggests a readable name ("Safari on Mac", "Chrome on iPhone") you can edit before the Tidbyt asks. client_t (the NVS blob) is unchanged, so saved computers load as before; the hooks' host is kept in RAM so forgetting a renamed computer still releases what its hooks parked.
- **2026-12-07** — Night wrap-up. Settings **DEFAULTS** row (✕ arms "SURE ✕/A" blinking, ✕ again within 6 s restores everything but the colour order; web "Restore defaults" with confirm; `POST /api/v1/settings {"defaults":true}`). Session screen + READ header show Claude-style spinner words (40, e.g. CHURNING…, RAZZMATAZZING…), NEEDS YOU, DONE or READY — never the NAME. Small font: runs of dots sit 2 px apart so "..." reads as "…". READ exchange merged (your prompt cyan → rule → Claude's words; "yes" no longer wipes the reply). Security review of the branch: 2 HIGH in the USB bridge (see "Where we stopped"). HTTPS-pinned branch built + sim-tested, pushed unmerged. Both units flashed with 9ab55b2.
- **2026-12-07** — USB bridge hardened (the two HIGH findings of the security review). (1) **Web pages can't drive it:** `tools/bridge.py` `guard()` refuses (403, logged, `refused` in `/bridge/health`) a Host that isn't this bridge's loopback name (DNS rebinding), any `Origin` but its own page, any POST without `Content-Type: application/json` (a cross-site page can't send that without a CORS preflight, and the bridge answers none), and other machines unless `--relay`. (2) **Relay is no longer a back door:** requests the bridge takes from another machine go down the cable marked `!METHOD` (`tether_req_relayed()` in core); the device and the sim treat them like WiFi (token needed, never the setup network's rights); old firmware rejects `!POST` (fails safe). Not done (decided): pinning the bridge to a device ID — the ID isn't secret, so it would only stop accidents; real device authentication comes with the HTTPS branch's device key. Tests: guard table (14 cases), a real no-cors-style press refused end to end through bridge + sim, relayed requests 401 without a token on the sim.
- **2026-12-07** — **HTTPS with a pinned key** (user: "so can we do https with a pinned certificate?" → "yes"; branch `feat/https-pinned`, sim + tests only, nothing flashed). The Tidbyt makes an EC P-256 key + self-signed certificate on first boot (4 s after boot, radio on → true RNG; `platform/esp32/tls_key.c`, NVS `cttls`), serves the same API on :443 (`esp_https_server`, TLS 1.2 ECDHE-ECDSA, mbedTLS in PSRAM) next to :80. **Pinned pairing**: the computer learns the key from the handshake, commits to a nonce (SHA-256), gets the Tidbyt's nonce, reveals; both compute the 4-digit code from (key pin, both nonces) (`pair_code_pinned`, pure-C SHA-256 in `core/sha256.c`), so a machine in the middle with its own key can match the codes only by a 1-in-10000 guess; ✕ waits for the code (`CODE ----` until then, `TLS` marker); the token only travels over a connection with the same key. `connect.py` / `tb.py connect` move to https:// by themselves when health says `pinned_pair`, write `curl -sf -k --pinnedpubkey sha256//<pin>` hooks (connect timeout 2 s status / 4 s decide: room for the ESP32 handshake), stop with **STOP** if the Tidbyt's code differs from theirs, retire the computer's older plain-HTTP key over the pinned link, and reuse a token only with the pin it was paired under (key changed → pair again). **HTTPS ONLY** (`POST /api/v1/tls {https_only}`, page checkbox, NVS `cttls/only`, not touched by Restore defaults): plain HTTP from the LAN gets 403 / a page that moves to https:// / public health only; USB and the setup network unaffected; USB can always turn it off. **Key rotation**: `POST /api/v1/tls/rotate {confirm:"rotate"}` + page button with a warning (every computer re-pairs). RESET EVERYTHING wipes `cttls` (new key). Migration: `/api/v1/tls` lists `still_http` computers (RAM, since restart) and each computer's link. Instrumentation: health `tls` (handshakes, avg/max µs from ClientHello, failures, sessions, per-session heap at close, HTTPS task stack low-water, socket split); `[tls]` log lines. Sockets: lwIP max 16, 3 per server → 5 + 5 (2 + 8 with HTTPS ONLY, at boot). Sim: `--secure-port/--tls-port/--tls-pin`, `tools/tls_front.py` (Python TLS with its own key) — `test/integration/test_https.py` covers pinned pairing, a real machine-in-the-middle (caught), curl pin mismatch (rc 90, nothing sent), HTTPS ONLY, tb.py reuse; `test/test_tls` the core. Flash +~87 KB; static internal RAM ~ +0 (server tables moved to PSRAM); runtime internal ~12 KB (HTTPS task stack 10 KB + httpd) — HTTPS refuses to start below 28 KB free.
- **2026-12-07** — HTTPS security review fixes (coordinator's read-only review of 04b5003). **(1, high) The computer now gates on the human**: it never prints its own code; after the reveal it asks for the 4 digits SHOWN ON THE TIDBYT (`/dev/tty`; no terminal → `ENTER CODE <path>` in a private 0700 temp dir, polled 120 s, which Claude fills by asking the user; or `--code-file`), compares with `hmac.compare_digest`, and only on a match waits for ✕ and takes the token; mismatch → STOP ("someone may be impersonating your Tidbyt"), `DELETE /api/v1/pair/<id>` withdraws the request (HTTPS only), nothing written, no key sent; older tokens are retired only after match + approval. Before, it compared with the code the (possibly impostor) server sent back, so an impostor echoing the expected code and answering "approved" won. Test: `Impostor` in test_https.py does exactly that and loses. **(2, medium) No downgrade**: if this computer's hooks already pin the host, a "no HTTPS" plain-HTTP health (unauthenticated) makes connect wait `TIDBYT_HTTPS_WAIT` (30 s, booting) then STOP, never fall back; `--http` refused too. On plain HTTP, `tb.py` only tries tokens from plain-HTTP hooks for the same host (+ the developer token), never tokens from pinned hooks. Extras: with HTTPS ONLY on, a computer key arriving over plain HTTP is **revoked** (logged; the firmware's developer token can't be, logged); **key rotation revokes every computer key** (the old key may have leaked, and with it what crossed those connections; each computer re-pairs anyway). connect.md now says honestly that `curl -sk …/connect.py | python3` is itself unauthenticated (on an untrusted network, get the script from the repo). Open: the browser page's own pairing is still the legacy code shown on both sides (a browser over https shows a certificate warning, but the code there isn't bound to the key).
- **2026-12-07** — **DIGDASH** (user: an original pogo platformer in the genre of Shovel Knight, not a recreation: own name, hero, enemies, look). `core/digdash.c` + `apps/digdash_app.c`, on the PS menu after PRISM. A normal side-scroller (walk, the camera follows forward only, stand still = nothing scrolls); snappy arcs (full jump ≈ 12 px in 0.5 s, let go early = hop, coyote time + jump buffer); ↓ in the air = shovel down, pogo on slimes / bats / beetles / spitters / mounds / crates pops coins, the chain ×2…×5 until you land, hold jump on the bounce = higher, 50 ms hit-stop. Buttons **by position**: bottom (✕ / B) = **shovel swipe**, right (○ / A) = jump; ○/B never leaves, only PS / Home. Daylight look (banded sky, clouds, two parallax pine layers, grass-topped earth), 1 px dark outlines, a miner (hard hat + lamp, big shovel). Bug found on the device: held roles are bit masks (`BTN_CROSS = 1<<4`) but the game tested `held >> b` → holding jump read as ← (turned you round); fixed + regression test. Horns declined (Shovel Knight's signature). 31 unit tests incl. an autopilot + determinism, goldens, app + integration tests. Flashed to 2374 (2478 still 9ab55b2).
- **2026-12-07** — **Memory step 1: measure + budgets.** Health `device` gains `heap_largest_internal/_dma/_psram`, `heap_dma`, `panel_dma`, `frame_us` (per-second p50/p99/max of the shell loop's CPU work, flip sleep excluded; since boot: total, over_25ms, worst; `core/perf.c`, unit-tested), `stacks` (every task's high-water mark; the lowest logged on a new low). `tb.py build` now runs `tools/sizecheck.py` (also `tb.py size`): IRAM keeps ≥2 KB free (warn 4 KB), static internal DRAM ≤96 KB (warn 88), image ≤90% of the OTA slot (warn 75); logs the delta since the last build. **Measured on 2374 (USB-only):** IRAM 4.1 KB free · static DRAM 81.5 KB · app 44% of slot · internal heap 29 KB free, min 23 KB, **largest block 19 KB** (fragmented) · **panel DMA 45.7 KB** (8-bit colour, double-buffered: the biggest single internal user) · lowest stack ipc0 512 B (IDF) · frame work idle p50 2 ms / p99 ≤12 ms, DIGDASH p50 6 ms / max 21 ms of the 25 ms slot. Next: 2478 on WiFi+HTTPS (worst case), then panel colour depth and BT classic-only experiments.
- **2026-12-07** — Memory: tried 6-bit panel colour (A/B on 2374). Panel DMA 45.7 → 37.6 KB, but free internal heap fell 29.5 → 22.5 KB (min 23.3 → 16.4, largest block 19.5 → 12.3): reproducible, so **8-bit stays** (`src/CMakeLists.txt` TIDBYT_PANEL_BITS, with the numbers). Lesson: judge memory changes by heap min + largest block on the device, not by the size of the thing you shrank.
- **2026-12-07** — **2478 on HTTPS.** Flashed over USB (backup `backups/pre-https-2478-…bin` first). HTTPS never started on the device: (1) the internal-RAM guard double-counted the tls task's stack (28 KB asked, 23.5 KB free on WiFi) → guard now keeps the same 16 KB once running; (2) the HTTPS task stack 10 → 7 KB (3.3 KB peak measured) → 17 KB internal free with HTTPS on (largest block ~7.5 KB: watch it); (3) the certificate's serial was DER-padded (`00 00 00 01`): curl took it, OpenSSL / Python refuse → minimal serial, and an old certificate is re-issued from the same key at boot (pin unchanged). This Mac re-paired over HTTPS (code typed from the screen), **HTTPS ONLY on**; turning it on now also revokes keys seen in cleartext since restart (the old plain-HTTP key still worked before). Open: BTstack prints the controller link key in the boot log (USB serial) — silence it.
- **2026-12-07** — DIGDASH buttons by position: bottom (✕ / B) jump, left (□ / Y) shovel swing; horns on the hard hat (user asked; generic trait, our own miner).
- **2026-12-07** — **Two controllers + HOCKEY.** Player 1 = first controller (drives everything); player 2 = a second one (Bluepad32 already allowed 2 devices / 3 ACL links: no extra RAM). Player 2's presses reach only apps with `press2` (never the menu, prompts or CONNECT); its PS doesn't leave; player 1 leaving promotes player 2. FX_PAD2 lights / rumbles player 2 (blue; Switch: two LEDs). `/api/v1/input {"player": 2}` stands in for it. HOCKEY (core/puck.c): air hockey, paddles in your own half, first to 7, the computer plays blue without a second controller. Health `device.pad2`. Untested with two real controllers yet.
