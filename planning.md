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

Every ask from the conversation lands here so nothing gets lost. Status: ✅ done · 🔨 in progress · 💬 proposed, waiting for your go · 📌 later.

**Controller & navigation**
- ✅ Prompt buttons get a focus underline; ←/→ move it, ✕ presses it (permission prompt). 📌 Same focus model on every screen.
- ✅ PS button = real **Home**: list of Claude sessions + apps (Controller test, future apps); ↑/↓ + ✕ to open, ○ back.
- ✅ Switch sessions with L1/R1 (PS5 "tabs") and ←/→ on the session screen.
- ✅ ○ = Esc: while Claude works → STOPPING, stops at the next step (`continue:false`); on a prompt → "no, and stop" (deny + `interrupt`). PS leaves a prompt unanswered. Verified with real Claude Code (sim + device), with a △ control run.
- ✅ Quick replies when Claude finishes: □ = "wait for me" per session → DONE - NEXT? (KEEP GOING · RUN THE TESTS · COMMIT IT · EXPLAIN · THAT'S ALL), via Stop `decision:block`. Verified with real Claude.
- ✅ Switch mode from a prompt: Claude Code already offers it (setMode acceptEdits on file writes) → the button says EDITS. Verified with real Claude: the next edit doesn't ask.
- ✅ Less dense lines 2–3 (user): Claude Code already sends a short summary for Bash (`tool_input.description`, e.g. "Run unit tests"). Session screen shows it; permission prompt shows it on line 2 and the real command on line 3 (machine moves into the header). 📌 Later: details screen (✕ on the line → full command/prompt), summaries for other tools.
- ✅ Choose the spinner word: `/tidbyt-focus tests` names what a session is working on (replaces WHIRRING etc.), readable from across the room.
- 📌 Pairing UX on screen for new controllers.
- 💤 (parked by user 2026-12-06, not for a while) One DualSense, several Tidbyts: a DualSense remembers only one paired host, so one Tidbyt holds the controller and relays presses to the others over WiFi. Home menu → DEVICES → pick a Tidbyt; hold PS to come back. Tidbyts pair with each other with the same on-screen code (§4b). Not for a while; would need WiFi + pairing first.
- ✏️ Security model: pair a computer by typing the code shown on the Tidbyt into the Claude session → per-machine token (pencilled in §4b).
- 📌 Interactive session screen (user, 2026-12-06): arrow around the Claude Code screen and select things on it, like the terminal. E.g. focus **⏵⏵ AUTO** → ✕ cycles the mode; focus **N SHELLS** → ✕ lists what the background shells are running. Design notes:
  - Mode: hooks can't push a change at any time; Claude Code takes `setMode` only inside a hook answer (PermissionRequest allow → `updatedPermissions`). So a picked mode is **queued** and applied with that session's next permission answer ("AUTO → EDITS at next prompt"), unless another channel turns up (check PreToolUse output fields).
  - Shells: keep the Stop payload's `background_tasks` entries (not just the count) and list them; live output isn't in any hook, so v1 = what's running, not its output.
  - **UX model (user): like watchOS.** The screen is too small for many things at once, so: an **underline** sits under whatever is selectable (same as the permission buttons); arrows move it; ✕ **opens a new screen** about that thing (mode picker, shell list, full command, session details); ○ always **backs out** one level. One thing per screen, depth instead of density. Same model on every screen.
- ✏️ Flash over WiFi with a supervisor that can't be wiped: A/B slots + rollback + tiny recovery app (§4d).
🔨✏️ WiFi password from a web page: Tidbyt shows its own setup network + password + address in big text; you join and type your WiFi password there (pencilled in §4c). **Built 2026-12-06** (core + sim + device): setup network `CLAUDE-TIDBYT-XXXX`, page at 192.168.4.1, join → saved to NVS only if it works, setup closes. Device boots into it when no WiFi is known. 📌 Still: verify a real join from a phone; captive-portal pop-up; **Forget WiFi**; stable setup password per device (it's new each boot).

**Look & feel**
- ✅ Look like Claude Code: spinner line "✽ WORD 1M41S", "⏺ TOOL detail", footer "⏵⏵ AUTO · 1 SHELL".
- ✅ Show permission mode + background shells; drop the confusing "1/1".
- ✅ ○ is "back" everywhere, never "stop" (user: kept stopping Claude by accident). Stop = ✕ on a working session → STOP CLAUDE? → ✕.
- ✅ SNAKE in the PS menu (generic genre, own look): first app of the suite.
- ✅ LANDER in the PS menu (generic moon-lander genre, own look), right under SNAKE: hold ✕/↑ to burn, ←/→ or the left stick to tilt 15°, OPTIONS pauses, ○ back (pauses). Land soft (≤5 px/s down, ≤3 sideways, ≤15°) with both feet on a pad; narrower pad = bigger multiplier; 3 ships; each level less fuel, narrower pads, wind from level 3. `core/lander.c`, `test/test_lander`.
- ✅ OPTIONS (START / + on Switch) pauses / resumes SNAKE (user: "when I click the start button it needs to pause snake"); a game also pauses when a prompt or PS takes the screen. Sim keyboard: `m` = OPTIONS.
- 📌 **Memory & performance budget** (user asked 2026-12-06 "are we careless?"). Internal RAM is the scarce thing (WiFi + BT + display DMA share ~190KB; PSRAM has 4MB free). Measured: free internal after BT went 15KB → 33KB by moving app state + framebuffer to PSRAM and trimming WiFi buffers. To do: a `heap_min_internal` floor checked by the device tests (fail under ~20KB), firmware-size line in `tb.py build` (now 0.8MB of a 3.9MB slot), stack high-water marks per task in health, frame time budget for the renderer.
- ✅ **Pairing is an app** (user, 2026-12-06): PAIR CONTROLLER in the menu searches only while open (○ = done). Otherwise no searching — a paired controller reconnects with PS, and the radio (shared with WiFi) stays free. A unit that has never paired searches at boot so you're never locked out. WiFi setup always silences the search.
- 🔨 **Other controllers** (user: "eventually a Switch 2 controller"): **built, waiting for a hardware test with a real Switch pad.** Switch Pro / Joy-Con pair through PAIR CONTROLLER ("SWITCH PRO / JOY-CON: HOLD SYNC BUTTON"); the vendored Bluepad32 4.2.0 always compiles its Switch parser (no Kconfig switch needed). Design:
  - Bluepad32 reports face buttons **by position** for every brand (Nintendo B/A/Y/X arrive as bottom/right/left/top = our ✕/○/□/△ bits). `pad_state_t.kind` says which controller (DualSense, DualShock 4, Switch Pro, Joy-Con, other); presses carry their kind into the core.
  - `core/padmap` turns positions into **roles** per kind + a **face layout** setting: Switch defaults to NINTENDO (A, the right button, = yes; B, bottom, = back), PlayStation pads to STANDARD (✕ = yes); either can flip (Switch → PLAYSTATION style, DualSense → JAPAN, ○ = yes). Home → menu, Capture/− → Create, + → Options, ZL/ZR → L2/R2. A sideways Joy-Con's Home (right) / − (left) opens the menu. △/□ never swap, so ←/→/△ in settings can't strand you.
  - Labels: one helper (`core/ui/btn` + `padmap_button_name`) draws ✕○□△ or A B X Y and names buttons ("HOME = MENU", "Y = WAIT FOR ME", "X AGAIN").
  - **CONTROLLER SETTINGS** app (last menu row): name + kind, ←/→ or △ flips the layout, saved per kind in NVS (`ctpad/lay_<kind>`) via `FX_PAD_LAYOUT`. `/api/v1/state` reports `controller{kind,layout,confirm,back,menu}`; API presses stay roles. Sim: `--pad switch_pro` (keyboard = that pad by position; `k` cycles in `--term`).
  - No lightbar (Switch): the lightbar colour becomes a player-LED pattern (needs you = 4, working = 2, done = 3, idle = 1); Switch rumble works through the same call; no rumble motor = skipped.
  - Limits: one Joy-Con at a time, sideways (Bluepad32 doesn't merge a pair). **Switch 2** controllers: **not supported** by the vendored Bluepad32 4.2.0 (no parser, no PIDs; they use BLE + a new protocol) — revisit when upstream adds them.
  - Hardware to-do: pair a Pro Controller + a Joy-Con; check Home gives one press (Bluepad32 auto-releases it), A/B feel right, the setting survives a reboot, player LEDs follow the session, reconnect by pressing a button.
- 💡 **One controller per Claude session** (user, 2026-12-06: "COOL!"): several controllers paired at once, each one bound to a session — its lightbar takes that session's colour, its presses answer that session's prompts, rumble only on its session's events. Two people on the couch, or one controller per machine. Needs: Bluepad32 multi-device (it supports up to 4), a per-controller "owner session" in the app, a bind gesture (hold PS on a session screen = "this controller is this session's"), the Home/menu showing which controller owns what. Radio budget: each extra controller costs BT airtime — measure with WiFi on. Hooks in place (2026-12-06): presses already carry their controller kind (`app_on_pad_press(kind, …)`), layouts are per kind. Still needed: pad.c tracking up to `CONFIG_BLUEPAD32_MAX_DEVICES` (now 2; it ignores the second), a controller slot on each press + per-slot `pad_state_t`, `session.owner_slot`, feedback effects addressed to a slot (lightbar/LEDs/rumble), and the bind gesture.
- 📌 **Second Tidbyt on WiFi** (factory-2 unit): flash this build, set up its WiFi from the page, two Tidbyts on one LAN (mDNS names must differ: `claude-tidbyt-XXXX.local`).
- 📌 **WiFi day-2**: Forget WiFi in the menu, captive portal, reconnect UI, WiFi + BT stress (pad_hz while hooks stream), heap watch over hours.
- 📌 Prompt + question screens in the same terminal style.
- 📌 Token count like the spinner's "↓ 9.6k tokens" (not in hooks; bridge could read the transcript for sessions on this Mac) and "thinking"/effort.

**Connecting**
- ✅ USB tether (works behind VPN), bridge, `tb.py connect / disconnect / where`.
- ❌ Bridge starts at login (launchd): dropped by rule, no software installed on the Mac. Instead: device WiFi so it's a network service.
- 🔨 Device WiFi + mDNS (`claude-tidbyt.local`), token-gated, `tb.py connect --url http://claude-tidbyt.local`: built and tested on the simulator; first device run waits for `.env`. Next: on-screen pairing (§4b).
- 📌 Other computers at work: bridge `--relay` on the LAN (with a token).
- 📌 Verify: does the terminal show its own prompt while the Tidbyt is holding one?

**Platform ideas**
- 💬 MCP server on the bridge so Claude can build new Tidbyt experiences live (declarative scenes in JSON/YAML + widgets + button events; logic stays on the Mac; Claude can screenshot what it built). Optional later: Lua/Berry scripting on device, Pixlet-style WebP widget.
- 📌 App suite: Diagnostics (controller ✅), original Arcade games (no recreations of existing games/ROMs).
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
 hooks: type=http ── POST /hooks ───────▶  http (esp_http_server, async)          BT Classic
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
- **Discovery:** mDNS `claude-tidbyt.local`, IP on the Network screen (+ QR), IP in the serial log (`tb.py ip`).
- **Zero-setup opt-in (self-describing device):** the Tidbyt serves its own setup.
  1. *Discover* — mDNS host `claude-tidbyt.local` + service `_claude-tidbyt._tcp` (resolves natively on macOS, nothing to install).
  2. *Ask* — in any Claude Code: "connect to my Tidbyt" → Claude `curl`s `http://claude-tidbyt.local/connect.md`: instructions + a ready hooks block with the device's own URL filled in.
  3. *Pair with the code on the screen* — see **§4b Security model**: the Tidbyt shows a short code, you tell Claude the code, Claude trades it for a per-machine token. Revoke per machine from the menu.
  4. *Install* — Claude shows the diff and merges the `http` hooks (token as a header) into `~/.claude/settings.json`.
  The repo's `tidbyt-connect` skill is a convenience wrapper; `/connect.md` on the device is the source of truth, so machines that never cloned this repo can join.

### 4a. System model — the Tidbyt is a small OS with apps (user, 2026-12-06)

One picture everything else hangs off; new features say which part they are.

- **Apps** — one on screen at a time, PS opens the menu, ○ backs out:
  Claude (any number of **sessions**, each a Claude Code session on some machine), Snake, Controller test,
  Pair controller, WiFi setup (parked, see below).
- **Services** — always running, apps use them, none of them is an app:
  - **Connectivity**: the USB tether (bridge on the Mac, trusted) and/or **WiFi** on the saved network. Same HTTP API on both.
  - **Web server**: the API, plus a **status page** in the browser showing what the device is doing (registered sessions, current app, links). 📌 page to build.
  - **Storage** (NVS on the ESP32's flash): WiFi network, setup password, "a controller has paired", later per-machine tokens.
  - **Controllers** (Bluetooth): paired ones reconnect with PS; searching only inside Pair controller.
- **The radio is one resource** (BT and WiFi share it on the ESP32). One owner rule in one place — not "don't do X while Y" spread around:
  normal = WiFi station + paired controllers; **power-on 30 s window** / Pair controller / never-paired = + BT search;
  WiFi setup network = WiFi only (BT paused). Code: `sync_net()` in shell.c is the one place.
- **Pairing without a button** (user, 2026-12-06): every power-on shows PAIR? with a 30 s countdown while searching;
  a paired controller connecting (PS) ends it early. Forget-all in Pair controller keeps listening.
- **Getting the WiFi settings in** — now: from your Mac over USB, `TIDBYT_WIFI_SSID` / `TIDBYT_WIFI_PASSWORD` in your shell or `.env`
  (gitignored) → `python3 tools/tb.py wifi` → saved in the Tidbyt's storage only if the join works. Never in chat, never logged.
  Later: the phone hand-off over the setup network (§4c) — **parked**: phones can't reliably see/join it next to a streaming
  DualSense (shared radio; pausing BT for setup is built but unproven).

 (pencilled in 2026-12-06 — not built yet)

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

### 4c. WiFi setup from a web page (pencilled in 2026-12-06 — not built yet)

**Idea (user):** give the Tidbyt its WiFi password from a web page on your computer, not `.env`.
- No saved WiFi, or it can't join for a while → **setup mode**: the Tidbyt runs its own WPA2 network
  `CLAUDE-TIDBYT-<last 4 of MAC>` with a random password shown on screen (big text: name, password, `192.168.4.1`).
  Seeing the screen = permission, like pairing (§4b).
- Join it from the Mac/phone → captive-portal page pops up (or open `http://192.168.4.1`): list of nearby
  networks (scan), password field, Join. Device tries it, shows **CONNECTED ✓** + `claude-tidbyt.local` / IP,
  the page reports success or "wrong password", then the setup network shuts down.
- Later changes: Home → **NETWORK** → ✕ = setup mode again; **Forget WiFi**. Never changeable remotely.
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

### HTTP API v1 (draft)

| Method | Path | Purpose |
|---|---|---|
| POST | `/hooks` | All Claude Code hook events (routes on `hook_event_name`). May be held open. |
| GET | `/api/v1/health` | `{ok, version, uptime_s, heap, sessions, controller}` |
| GET | `/api/v1/state` | Sessions, pending requests, focused view (debug/tests) |
| GET | `/api/v1/screen.ppm` | Raw 64×32 framebuffer (golden tests on device; PNG in sim) |
| POST | `/api/v1/input` | Inject a button (tests, sim keyboard) |
| GET | `/connect.md` | Self-describing setup instructions for Claude Code (no auth) |
| GET | `/api/v1/hooks.json` | Hooks block for `settings.json`, URL pre-filled (no auth) |
| POST | `/api/v1/pair/start` | `{hostname}` → screen shows a one-time code (no auth; rate-limited) → `{pair_id, expires_s}` |
| POST | `/api/v1/pair/finish` | `{pair_id, code}` → `{token, device_id}` (5 tries, 2 min) |
| GET/DELETE | `/api/v1/machines` | list / revoke paired machines (token) |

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

### Button grammar (draft)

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
- [ ] Put WiFi creds in `.env` (**user**: `cp .env.example .env`, fill `TIDBYT_WIFI_SSID` + `TIDBYT_WIFI_PASSWORD`)

### Phase 1 — Pixel core, simulator, first flash
- [ ] Restructure `src/` → `core/` + `platform/esp32/` + `platform/host/`; `main.c` is wiring only
- [ ] `[env:native]` + Unity; `[env:sim]`; CI runs both
- [ ] `core/log.h` shared logging macros; heap reporter
- [x] `[env:native]` + Unity + golden-frame harness (`test/golden.h`, `UPDATE_GOLDEN=1`, `tb.py png`) — platformio.ini split into `[esp32]` base + `native`
- [x] `core/input.h` (hardware-neutral buttons), `core/ui/fb`, `core/log.h`, first view `view_diag_pad` (6 tests) — spike S1 renders through it
- [ ] Pixel fonts (3×5 / 5×7) + sprites
- [x] **Core app** (2026-12-06): `core/hooks` (cJSON parse + replies), `core/app` (sessions keyed host+session_id, parked requests, button grammar, timeouts, client-gone), `core/router` (HTTP API v1, token), `core/ui/text` (3×5 font, tickers, glyphs), `core/ui/view_claude` (home carousel, permission, question) — 30 unit tests incl. 6 goldens
- [x] **Simulator** `src/host/sim_main.c`: poll()-based HTTP server (parked conns), `--term` half-block screen + keyboard, `--record` hook capture; `tb.py sim|screen|hooks`
- [x] **Integration** (pytest vs sim): 12 tests (parking, multi-machine queue, AskUserQuestion, timeout, hangup, 600KB payload, token, real-recording replay)
- [x] **E2E** `tb.py test e2e`: real `claude -p` + http hooks → sim → ✕ allows / △ denies a Bash call (2 tests, ~9s)
- [x] IP on the idle/boot screen + Home → network row (2 goldens) · [ ] QR
- [x] sdkconfig: PSRAM; mDNS `claude-tidbyt.local` (espressif/mdns from the registry)
- [ ] **First flash:** boots our UI, joins WiFi, shows IP; `tb.py ip` finds it

### Spike S1 — biggest risk first: DualSense + WiFi + HUB75 on Gen1  (branch `spike/s1-bluepad32`)
- [x] Bluepad32 **4.2.0** (stable; supports ESP-IDF 5.3 = our platform 6.8.1) as submodule `external/bluepad32`; `tb.py deps` patches + integrates BTstack (idempotent)
- [x] **See the device:** `tb.py screen` grabs the pixel-exact framebuffer (HTTP `/api/v1/screen.ppm` or serial console `screen`), `tb.py health` reads live metrics; skill `tidbyt-screen`. Serial attach no longer resets the board (DTR+RTS asserted before open).
- [x] Boot: display ~63fps + BTstack scanning stable for minutes; internal heap 170K→118K (display)→85K (BT, before WiFi), no leak; CPU fixed to 240MHz (IDF default was 160)
- [ ] Pair DualSense; measure report rate / max gap / edge→frame latency
- [ ] **(critical for multi-computer at home)** With WiFi (`.env`): HTTP RTT under BT load, heap after WiFi, pad Hz/max gap with WiFi on (health now reports `pad_hz`, `pad_gap_ms`, `heap_internal`; boot logs `heap @after-wifi/@after-http`)
- [x] Isolated PIO project `spikes/s1-bluepad32/` (own sdkconfig: PSRAM on, BT controller-only BTDM, coex) reusing `src/display.cpp` + `lib/HUB75`; builds (1305 KiB)
- [ ] Measure: input latency, heap (internal vs PSRAM), display flicker, HTTP latency under BT load
- [ ] Go/no-go; fallback = BLE controller (8BitDo etc.) or controller-on-Mac relay

### Phase 2 — hooks (read-only status) — **USB tether first, WiFi second**
Priority: USB tether is the primary transport (works at work behind VPN *and* at home); WiFi/LAN is the secondary transport for wall-power use. Same API on both.
- [x] **USB tether** (2026-12-06): `core/tether` codec (CRC32, line-framed, 12 unit tests) · device `platform/esp32/tether_uart.c` · `tools/bridge.py` (localhost:8064 ↔ serial; offline → `{}`; hang-up → cancel; reboot → release; trims >1KB strings; tees `logs/device.log`) · `tb.py bridge`, `tb.py screen|health` auto-use the bridge or talk tether directly · skill `tidbyt-bridge`
- [x] ~~launchd agent for the bridge~~ dropped: rule, nothing installed on the Mac
- [x] Device WiFi + HTTP server + mDNS (`claude-tidbyt.local`): `net.c`, `http_wifi.c`; `tb.py connect --url http://claude-tidbyt.local` = discover + token check + write hooks (built + sim-tested; **device run pending `.env`**)
- [x] Same contract suite runs against sim, bridge→pty→sim (with log noise), and the **real Tidbyt over USB** (`TIDBYT_URL=http://127.0.0.1:8064`); device-over-WiFi still to do
- [x] Real `claude -p` → bridge → USB → Tidbyt: ✕ allow / △ deny (e2e)
- [ ] DualSense press on real hardware drives a real prompt (needs the user's hands)
- [x] `core/router` + `core/hooks` (cJSON) + token check — done in core; device http adapter still to do
- [x] Fixture capture of **real** hook payloads (`sim --record`) → `test/fixtures/real/cc-2.1.337-print/`
- [x] Contract tests (pytest vs sim)
- [x] Device http adapter (esp_http_server async handlers for parked requests; replies + hang-ups on the httpd task)
- [ ] `/connect.md`, `/api/v1/hooks.json`, `/api/v1/pair` (approve on device, per-machine tokens in NVS)
- [ ] `tidbyt-connect` skill = thin wrapper over `/connect.md`; real sessions appear on the device
- [x] mDNS service `_claude-tidbyt._tcp` with TXT `version`, `api=v1`, `hooks=/hooks`

### Phase 3 — Controller in the app
- [x] gamepad adapter → button events (`platform/esp32/pad.c`, one controller at a time); Bluepad32 remembers pairings in NVS
- [x] Lightbar/rumble effects from reducer (applied on the BT thread)
- [ ] Pairing UX on screen
- [ ] Carousel navigation, details view

### Phase 4 — Decisions from the couch
- [x] Parked requests (async httpd) + device timeout → fallback (sim-tested; device over WiFi pending)
- [x] PermissionRequest allow / deny / always-allow (core + sim + e2e)
- [x] AskUserQuestion picker (single + multi-select) — core + sim; **e2e with real Claude Code still TODO** (needs interactive session; `-p` may not offer AskUserQuestion)
- [x] "Answered elsewhere" (connection closed) → prompt cleared (sim); verify real Claude Code closes the hook connection
- [x] E2E: `claude -p` against sim, ✕ allows / △ denies

### Phase 5 — Couch mode & polish
- [x] Opt-in Stop-hook "continue" + quick replies (□ = wait for me) — 2026-12-06
- [ ] Animations, transitions, idle screensaver
- [ ] WiFi provisioning without reflash — design §4c (setup page); OTA updates + supervisor — design §4d
- [ ] Multi-machine labels (hostname per session)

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
| Shared WiFi token until pairing lands | baked from `$TIDBYT_TOKEN`/`.device-token`; no token → WiFi locked to health; replaced by per-machine tokens in §4b |
| Security on LAN (hook payloads contain commands, paths) | See **§4b Security model**: on-screen pairing code → per-machine token; `/input` off in production; plaintext HTTP accepted for home v1, TLS pinning later |
| Stop-hook "continue" could surprise people | Opt-in per session, clearly shown on screen |
| PlatformIO's bundled `cmake` is **x86-only** (runs under Rosetta → macOS "Intel-based apps" warning; breaks when Rosetta is removed). Python itself is universal/arm64 and fine | Phase 1: pin an arm64 `tool-cmake` via `platform_packages` / move to a newer espressif32 platform; `tb.py doctor` checks arch |
| Instructions served by `/connect.md` are executed by Claude | LAN-only, Claude always shows the settings diff before writing; device text is short and static |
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
| connect a Claude Code install | tidbyt-connect | `python3 tools/tb.py connect --url http://claude-tidbyt.local` (diff) then `--yes` |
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
- **2026-12-06** — MCP server on the Tidbyt, step 1 ✅: POST /mcp (Streamable HTTP, JSON replies, token like the rest of the API), tools `status` + `set_focus` (finds the calling session through its PreToolUse hook). Real Claude Code e2e passes over direct/tether/WiFi; live on the device. Next: pairing by on-screen code (per-machine tokens), then a `connect` tool that writes the hooks.
- **2026-12-06** — `.local` lookups 5 s → 0.2 s: the Tidbyt had no IPv6, so macOS waited 5 s for the AAAA answer; it now takes a link-local IPv6 (mDNS answers both). Settings use `claude-tidbyt.local` again. New skill `tidbyt-repoint` (standalone repoint.py: rewrites every Tidbyt hook + MCP entry to the current address). Status page lists the endpoints + the `claude mcp add` line (never the token). Power-on: countdown screen only if never paired; otherwise normal at once with a quiet 30 s search (paired controllers reconnect with PS any time).
- **2026-12-06** — Controller-approved pairing ✅ (§4b): a computer POSTs /api/v1/pair, the Tidbyt shows CONNECT <NAME>? CODE nnnn over everything, ✕ approves and that computer gets its own 32-hex token (saved in NVS, max 8, oldest replaced), ○ refuses (10 s cooldown), 60 s expiry, token handed over once. PS → COMPUTERS lists/removes them; status page lists names. `tb.py connect` reuses a working token or pairs (`--pair`, `--mcp`). The flashed dev token still works. Next: web onboarding page (browser pairs the same way, then shows status + YES/NO).
- **2026-12-06** — Performance pass on "sluggish scrolling". Causes: (1) tickers step 1 px / 50 ms but frames came every 33 ms at whatever time the loop woke → each pixel showed for 1 or 2 frames, irregularly (judder); (2) every frame, changed or not, was written to the panel, and the HUB75 driver's `flipDMABuffer()` busy-waits ~1.5 panel scans (~10 ms) per frame on the app core; (3) app task and httpd shared priority 5 on core 1. Fixes: `core/frame.c` pacer (25 ms absolute grid, frames rendered at grid time → every ticker step lasts exactly 2 frames), change detection (identical frames not pushed), flip wait sleeps instead of spinning (linker `--wrap`), app task prio 6. Health gains `frames_pushed/unchanged/late`, `render_us_max`, `push_us_max`, `flip_us_max`, `panel_hz`, `stack_free_shell`. Not yet measured on the device.
- **2026-12-06** — Test audit (§7b): unit 77 → 154 (core suite split into `test_app` / `test_router` / `test_snake` on a shared `test/harness.h`), integration 73 → 109 (API edges over direct/tether/wifi, the `curl` hooks `tb.py` writes, repoint). Bugs found and fixed, each with a regression test: long machine names (>19 chars) or session ids opened a new session on every hook; leaving PAIR CONTROLLER by PS/Create/a prompt/reset left the controller search on; "NO NEWS" / hint / elapsed timer not safe across the 2³² ms wrap (two goldens had shown NO NEWS 1193H2M); home footer still said ○ STOP (now ✕ STOP); `/status` answered on the WiFi setup network; the MCP 401 body was invalid JSON; a non-string WiFi password was taken as "open network"; MCP set_focus could label another machine's session when the host name was long.
- **2026-12-06** — Switch controllers (worktree branch, waiting for hardware): controller kind in `pad_state_t`, `core/padmap` (positions → roles, per-kind face layout: Switch A = yes by default), button labels from one helper (A B X Y / HOME on Switch pads), CONTROLLER SETTINGS app saved to NVS, player-LED fallback for no-lightbar pads, sim `--pad`. Bluepad32 4.2.0: Switch Pro + Joy-Con yes, Switch 2 no. 93 unit (+8 padmap, +8 app; 10 new goldens), 82 integration (+9: test_controllers on direct/tether/wifi).
- **2026-12-06** — LANDER game (worktree branch): fixed 25 ms Q16 physics (deterministic per seed), procedural ridge + 2 pads, stars, flame, pixel explosion, rumble on engine-on / landing / crash; hold-to-burn from the real pad's held state (keyboard/API presses pulse 180 ms). Self-contained registry-shaped API (reset / press / set_held + tick → events / render with labels). SNAKE: OPTIONS pauses. Unit 212 (+23 lander, +6 app; 8 new goldens), integration +6 (test_games on direct/tether/wifi).
- **2026-12-06** — Browser home at `/` (Home · Claude · Admin, one 15 KB static page generated from `web/` by `tools/gen_web.py`; live LED mirror via `/api/v1/screen.ppm` once the browser is paired; a 437 B PNG example frame before). Browser pairing + YES/NO from the page (`/api/v1/answer`). Device HTTP now sends 202/403/409/429 as themselves. **MCP server removed** (hooks do everything the product needs; it only added set_focus/status): `/mcp`, `core/mcp.c`, `tb.py --mcp`, tests; connect/disconnect drop a leftover `tidbyt` MCP entry. Admin: one Terminal line to add a computer (`curl …/connect.py | python3 - --url … --yes`) and one to remove its hooks; "paste into Claude Code" kept as the alternative. Known: shell task stack ~2.3 KB free of 10 KB.
- **2026-12-06** — Architecture refactor (worktree branch): `app.c` god-reducer split into `claude/sessions.c`, `claude/prompts.c`, `menu.c`, `overlays.c` and a registry of menu apps (`apps/*.c`, `app_def_t`); router split into `auth.c` / `api_json.c` / `status_page.c`; contract headers `core/core.h` (events in) + `core/fx.h` (effects out); `app_set_pad`. **PS menu is a stack** (user): HOME = sessions + apps only; ✕ on a session → OPEN · STOP CLAUDE · MODE · WORD; ○ = up a level, on HOME back to where you were; `/api/v1/state` `menu_path`. MODE rides on the next YES (setMode is only possible inside a permission answer). Stack/RAM: parsed hook + shell effect list off the stack (~3 KB less on the hook path), core statics to PSRAM (internal static RAM 84.9 → 81.0 KB). pad.c: BTstack posts guarded (no double registration, none before the run loop). See §7c rules.
- **2026-12-06** — Testing for device-only bugs (worktree branch; asked after a shell-task stack overflow crashed the unit; decided: no full VM). (1) The sim runs the core on the device's exact 10 KB stack with a guard page, on by default for every integration test; health reports the high-water mark. It found a real crash at once: cJSON recursion on a hook ~45 deep (or `[[[[…` to the unauthenticated `POST /api/v1/pair`) → every body the core parses now goes through `json_parse_bounded()` (`JSON_MAX_DEPTH` 24). Also fixed: `str_copy` cut UTF-8 characters (invalid `/api/v1/state` JSON), `bridge.py` dropped non-object hook bodies. Hostile workload: 5800 B used / 4392 free (host). (2) `tb.py stack`: static worst path from the device ELF + GCC call graphs, 7760 + 512 = 8272 of 10240 B (~2 KB free; was unbounded before the depth guard); runs in every build as a warning. Host frames are 1.84× Xtensa's for our code. (3) `tb.py smoke`: post-flash soak (not run on hardware yet). (4) Espressif QEMU evaluated: needs brew deps + BT/WiFi/HUB75 stubs, no speed-up → not now (§7b). Unit 226 → 230, integration 133 → 156 passed (+19 skipped).
