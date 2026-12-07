# Updating the Claude Tidbyt over HTTP: OTA, a supervisor, and modular updates

Research only. No repo files were edited, nothing was built or flashed, and no device was contacted. Date: 2026-12-06.
Inputs: `planning.md` §4d/§7b, `boards/default_8mb.csv`, `platformio.ini`, `sdkconfig(.defaults)`, `src/platform/esp32/{main,http_wifi,net,shell}.c`, `tools/tb.py`, and the current build in `.pio/build/tidbyt/`.

## TL;DR

* **The ESP32 can flash itself.** That is how ESP-IDF OTA works: the running app writes the *other* app slot, flips `otadata`, and reboots into it. The hard part is not the flashing. It is making a bad image fail safe. That job belongs to the bootloader (rollback) and, optionally, a small recovery app.
* **Our flash layout already has two OTA slots** (`app0`/`app1`, 4 MB each) plus `otadata`. Phase 1 (OTA with rollback) therefore needs **no partition change**. It needs one more USB flash so the bootloader is built with rollback on. After that, each update is roughly a 1.5 MB HTTP POST that takes about 15–40 s.
* **The supervisor (factory) app is worth adding later**, as one more USB flash that repartitions. It is about 1 MB of WiFi, HTTP and screen code with no Bluetooth and no Claude app.
* **Loading native C modules is a dead end on this chip.** On the original ESP32, PSRAM is data-only, and IRAM is already full: 126 KB of 128 KB is used. That leaves about 5 KB of executable RAM for `elf_loader`. To get "update parts of the system", use a **script VM** (Berry or Lua, or wasm3 if the modules must be compiled C) for apps and games, plus a **LittleFS data partition** for assets. Back-burner both.

## What the codebase looks like today (facts that matter for OTA)

| Item | Value | Source |
|---|---|---|
| Chip / flash / PSRAM | ESP32-D0WD-V3, 8 MB, 8 MB | CLAUDE.md |
| ESP-IDF | 5.3.0 (PlatformIO espressif32 6.8.1) | `sdkconfig` `CONFIG_IDF_INIT_VERSION` |
| Partition table | `nvs` 0x9000 20K · `otadata` 0xe000 8K · `app0` ota_0 0x10000 **0x3f0000 (~4 MB)** · `app1` ota_1 0x400000 ~4 MB | `boards/default_8mb.csv` (from `platformio.ini` `board_build.partitions`; the built `partitions.bin` has exactly these four) |
| Firmware size | **1,538,192 B (~1.5 MB)**. The "~0.8 MB" in planning §4d is out of date | `.pio/build/tidbyt/firmware.bin` |
| Static IRAM | `.iram0.text` 125,011 B + vectors 1,027 B → **~5 KB left** of the 128 KB IRAM | `xtensa-esp32-elf-size -A firmware.elf` |
| Rollback / signed apps | **not enabled** (`BOOTLOADER_APP_ROLLBACK_ENABLE` and `SECURE_SIGNED_*` are both absent) | `sdkconfig` |
| Secure boot / flash encryption | off (efuses show none, planning log 2026-12-06) | planning.md |
| HTTP server | `esp_http_server`, 1 catch-all handler, core 1, 6 KB stack, `recv_wait_timeout` 10 s, **bodies buffered whole into PSRAM, capped by `HTTP_MAX_BODY` = 1 MB → 413** | `http_wifi.c`, `core/router.h` |
| Version | `APP_VERSION "0.4.0-wifi"` hard-coded in `core/app.h`, published over mDNS TXT and `/health` | `app.h`, `net.c` |
| Secrets baked into the image | `TIDBYT_TOKEN` (dev token from `.device-token`/`.env`) and optional `TIDBYT_WIFI_SSID/PASSWORD` defaults, compiled in by `extra_scripts/pre.py` via `tb.py` | `main.c`, `tb.py:99-123` |
| Paired-machine tokens, WiFi creds, controller bond | NVS (`ctauth/clients`, etc.). An app-slot OTA does not touch them | `shell.c:122`, planning §4c |
| Panel | ESP32-HUB75-MatrixPanel-I2S-DMA (I2S DMA from internal RAM, so it keeps refreshing while flash writes stall the caches) | `display.cpp` |
| Flash path | `tb.py flash` → `pio run -t upload` over USB (bootloader + partitions + otadata + app), with a backup required in `backups/` | `tb.py:359-367` |

---

## 1. Plain ESP-IDF OTA over HTTP (A/B slots + otadata)

**How it works.** `esp_ota_begin(next_slot, image_size)`, then `esp_ota_write()` per chunk, then `esp_ota_end()` (which checks the image header and SHA-256), then `esp_ota_set_boot_partition()`, then `esp_restart()`. The current app keeps running the whole time, so a failed upload leaves the device unchanged. `otadata` is two sectors written alternately, which makes the slot switch safe against power loss ([ESP-IDF OTA, v5.3](https://docs.espressif.com/projects/esp-idf/en/v5.3/esp32/api-reference/system/ota.html)).

There are two ways to get the image:
* **Push** (recommended here): `POST /api/v1/ota` to our existing `esp_http_server`, streamed straight into `esp_ota_write`. `tb.py` does the POST, so the device never needs to reach the Mac and nothing listens on the Mac.
* **Pull**: `esp_https_ota()` fetches from a URL. That needs a server on the Mac, which conflicts with "nothing left running on the Mac". A pull from GitHub Releases over HTTPS would be the only good pull option, and that is a later product feature.

**What it takes in this codebase**

| Need | Detail |
|---|---|
| Partition table | **No change.** `app0`/`app1` at ~4 MB each fit a 1.5 MB image with 2.5 MB to spare. |
| Bootloader rollback | Set `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y` (plus `CONFIG_APP_ROLLBACK_ENABLE`) in `sdkconfig.defaults`. The setting lives in the **bootloader**, and the bootloader is never updated over OTA (it is only possible in IDF's "unsafe" mode, with a power-loss brick risk, per [latest OTA docs](https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-reference/system/ota.html)). So this costs **one more USB `tb.py flash`**, with a backup first, as always. |
| Health check, then mark valid | On a probation boot (`esp_ota_get_state_partition` = `PENDING_VERIFY`), call `esp_ota_mark_app_valid_cancel_rollback()` once the panel is drawing frames, the shell task is alive, NVS has loaded, and the HTTP server has started (WiFi association optional: a router outage must not roll back a good build). Use a deadline of about 60 s. If it fails or the device resets before the mark, the bootloader returns to the old slot. Optionally call `esp_ota_mark_app_invalid_rollback_and_reboot()` on an explicit self-test failure. Mark early: a power cut during probation also rolls back ([docs](https://docs.espressif.com/projects/esp-idf/en/v5.3/esp32/api-reference/system/ota.html)). Nuance: a *crash loop* resets before the mark and rolls back, but a *hang* only rolls back if a watchdog resets it. Task WDT is 5 s here; panic-reset on TWDT should be confirmed on. |
| HTTP upload path | `HTTP_MAX_BODY` (1 MB, whole body into PSRAM) is wrong for a 1.5 MB image. Register a **dedicated `/api/v1/ota` handler before the catch-all** that streams 4 KB `httpd_req_recv` chunks into `esp_ota_write` and never buffers the image. The auth check uses the same token logic as the core (`X-Tidbyt-Token`). Handle timeouts by retrying, like the existing drain loop. Pass the real `content_len` to `esp_ota_begin` (not `OTA_SIZE_UNKNOWN`, which erases the whole 4 MB slot up front and can trip the WDT), or use `OTA_WITH_SEQUENTIAL_WRITES` to erase as it goes. |
| Version | Drive `esp_app_desc.version` (`PROJECT_VER`) from the same string as `APP_VERSION`, so `/health` reports what is really running and `tb.py` can wait for it. Optionally refuse to install an older build without `?force=1`. |
| Rest of the app during the upload | Show `UPDATING 42%` (the shell already owns rendering, so post progress events). Pause the controller search and keep BT connected. Refuse a second concurrent OTA with 409. |

**Can it stream 1.5 MB while Bluetooth runs?** Yes. WiFi/BT software coexistence is on (`ESP_COEX_SW_COEXIST_ENABLE`), and esp_http_server runs on core 1 while the radios run on core 0. Throughput drops with a live Classic BT link, so expect roughly **100–400 KB/s** of TCP on the ESP32 with coex. That estimate needs measuring here. Flash writes themselves run at about 100–200 KB/s including erase, and each sector erase or write disables the caches for a few ms. ESP-IDF handles this (radio ISRs live in IRAM, `SPI_FLASH_YIELD_DURING_ERASE=y`), and the HUB75 DMA keeps the panel refreshing. During a cache-off window, tasks touching PSRAM or flash code stall, so expect frame jitter and possibly a little controller latency during the update. That is acceptable. **Estimate: 1.5 MB in about 10–30 s, plus a reboot and health check of about 5 s.** A gzip of the image (~0.9–1 MB) would save time, but plain ESP-IDF OTA needs the raw image, and decompression would need extra code. Not worth it.

**Auth / security on a LAN**

| Option | What it gives | Cost | Verdict |
|---|---|---|---|
| Paired token (`X-Tidbyt-Token`) + **on-device confirm** (`INSTALL 0.4.2? ✕` on the pad) | Only a paired machine can start an update, and only with a human present | Small. Matches §4d | **Phase 1** |
| Rate limit / refuse during an open prompt | Stops spam and surprise reboots mid-permission | Trivial | Phase 1 |
| **Signed apps without secure boot** (`CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT` + `SECURE_SIGNED_ON_UPDATE_NO_SECURE_BOOT`) | The OTA code checks an ECDSA/RSA signature against a key compiled into the running app. A stolen token alone can't install firmware. **No efuses burned** ([OTA docs](https://docs.espressif.com/projects/esp-idf/en/v5.3/esp32/api-reference/system/ota.html)). On the original ESP32 this uses the Secure Boot V1-style ECDSA signature scheme; check that the ESP32 rev3 / V2-RSA option is available in IDF 5.3 menuconfig | A signing key kept outside the repo (like `backups/`), `tb.py` signs, and the bootloader must be rebuilt (another USB flash) | **Phase 2, recommended** before more than one person deploys |
| Secure boot v2 + flash encryption | Protects against physical attackers and keeps WiFi creds in flash unreadable | Burns efuses. Irreversible, complicates `tb.py restore` to stock (the stock backup could no longer be written back as-is) | **Not for this project** (agrees with §4c) |
| TLS on the device | Stops sniffing of the token on the LAN | Needs a cert on the device and ~40 KB of internal RAM per session. Plain HTTP is what the hooks already use | No. Signing covers integrity, and confidentiality isn't needed for a firmware image |

**The WiFi-creds-in-flash concern.** An app-slot OTA never reads or writes NVS, so creds and pairings stay put and never travel over the wire. Two caveats: (1) The **image itself** carries baked-in defaults (`TIDBYT_TOKEN`, and `.env` WiFi creds if set). An OTA image is a secret-bearing file, so treat it like `backups/` and never commit or publish it. Better: stop baking WiFi creds into images that go over WiFi (build with WiFi baked = empty, NVS is the source of truth anyway), and keep the dev token the same across builds (`tb.py` already reuses `.device-token`). (2) Anyone with physical USB access can still read NVS. That is unchanged and accepted (§4c).

**Bricking risk (Phase 1).** Power loss during the upload does nothing: the old slot is untouched and `otadata` has not flipped. Power loss during the probation boot rolls back. The remaining ways to brick are (a) a new image that runs well enough to call mark-valid but has broken WiFi/HTTP or OTA itself (it gets marked good, then you can't update it again; the fix is USB, or the Phase 2 supervisor), and (b) rollback to a previous slot that is itself broken. Mitigation: mark valid only after the HTTP server is listening and the OTA handler is registered, and add a `tb.py deploy` post-check that hits `/health` before declaring success.

## 2. Supervisor / factory-app pattern

**Layout** (one USB flash to repartition, then app updates never need USB again). Keep `nvs` at 0x9000 so WiFi, pairings and the controller bond survive:

| Partition | Offset | Size | Contents |
|---|---|---|---|
| nvs | 0x9000 | 20 KB | unchanged |
| otadata | 0xe000 | 8 KB | unchanged |
| **factory** (supervisor) | 0x10000 | **1.25 MB** (0x140000) | WiFi STA + the §4c setup AP/page, `esp_http_server` with `/health` and `/api/v1/ota` only, mDNS, the USB tether (`tether_uart.c`, so `tb.py` still works without WiFi), and a minimal HUB75 status screen ("RECOVERY · claude-tidbyt-xxxx.local · waiting for image"). **No Bluetooth, no BTstack/Bluepad32, no Claude core.** Expected about 0.8–1.0 MB (the WiFi+lwIP+httpd+mdns stack alone is ~0.6–0.7 MB). 1.25 MB leaves room. Planning §4d's 1 MB is too tight |
| ota_0 | 0x150000 | 3 MB (0x300000) | the main app (1.5 MB today, room to double) |
| ota_1 | 0x450000 | 3 MB | A/B |
| storage (LittleFS) | 0x750000 | 704 KB (0xB0000) | data-only updates (§3c) |

**When the supervisor runs**
* Rollback finds no valid OTA slot: the bootloader falls back to factory automatically (it boots factory when otadata has no valid entry; factory itself is never rolled back) ([docs](https://docs.espressif.com/projects/esp-idf/en/v5.3/esp32/api-reference/system/ota.html)).
* **Boot-loop counter**: the main app increments an `RTC_NOINIT` counter early and clears it when it marks itself healthy. If it reaches 3, it calls `esp_ota_set_boot_partition(factory)` and reboots. This catches the "marked valid, then crashes later" case that rollback misses.
* Explicit: `POST /api/v1/recovery` from a paired machine, or the IDF bootloader option `CONFIG_BOOTLOADER_FACTORY_RESET` on a held GPIO. Check which pin is reachable on Gen1. Set `BOOTLOADER_DATA_FACTORY_RESET` to an empty list so NVS is not wiped.

**Two-slot OTA vs supervisor**

| | A/B + rollback only (Phase 1) | + supervisor (Phase 2) |
|---|---|---|
| USB flashes needed | 1 (bootloader with rollback) | 1 more (repartition + supervisor + new bootloader) |
| Survives a crashing new image | yes | yes |
| Survives an image that is "healthy" but broke WiFi/OTA, or a later crash loop | **no** (USB) | **yes** |
| Lets you install "another OS" (e.g. stock-like firmware, a game build) and come back | risky | yes: the supervisor is the way back |
| Max app size | ~4 MB | 3 MB |
| Extra code to maintain | ~150 lines in `http_wifi.c` + `shell.c` | a second small PlatformIO env (`tidbyt-recovery`) that reuses `net.c`, `http_wifi.c`, `tether_uart.c` and a tiny screen. The `src/core` / `src/platform` split already makes this cheap |

**What "thin down the essential pieces" means in practice.** The essential, rarely changing pieces are the **bootloader** (USB only, ever), the **partition table** (USB only), the **supervisor** (WiFi join from NVS, the setup AP, token check, image receive/verify/flash, status pixels, USB tether), and **NVS** (identity, WiFi, pairings). Everything else (Bluepad32, the Claude core, views, games) is the replaceable "OS" image in an OTA slot. You don't need a real OS or hypervisor for this. On the ESP32 the "kernel" is simply the bootloader plus the factory app, and each "OS" is a whole statically linked app image.

## 3. Updating parts of the system without a full reflash

### 3a. Native loadable modules (`espressif/elf_loader`): not viable on this chip
* The component ([registry readme 2.1.0](https://components.espressif.com/components/espressif/elf_loader/versions/2.1.0/readme)) loads relocatable ELF/`.so` files, with symbols exported by `ESP_ELFSYM_EXPORT`, C only (no C++ runtime, constructors, exceptions or RTTI), and `-nostdlib`. It is still young: 0.1 → 2.1 in about 2 years, and the API has broken (the `esp_elf_relocate` signature changed).
* **Running from PSRAM is listed for S2/S3/P4/C5/C61 only, not the original ESP32.** On the ESP32, external RAM sits on the data bus only ([external RAM guide](https://docs.espressif.com/projects/esp-idf/en/v5.3/esp32/api-guides/external-ram.html) treats it purely as data memory). Module code would therefore have to go in **IRAM, and our build leaves about 5 KB of it** (126 KB of 128 KB used by WiFi + BT + IRAM-pinned libc). Code can't execute from flash either without a whole-image link.
* Verdict: **no**. This would only become reasonable on an ESP32-S3, which has no BT Classic and so no DualSense support, so it's ruled out for this project anyway.

### 3b. Script interpreters for apps/games (a stable C API, scripts as data)

The pattern: C keeps the drawing primitives (`fb_set`, `text`, `sprite`), input, timers and the HTTP API. Each game or view is a script in LittleFS, updated with `PUT /api/v1/apps/<name>` (seconds, no reboot). A script that crashes loses only its own VM.

| Runtime | Flash | RAM | Speed vs C | Language | Notes for us |
|---|---|---|---|---|---|
| **Berry** | core < 40 KB ([README](https://github.com/berry-lang/berry)) | runs in < 4 KB heap. Constants in ROM | ~Lua-class | Python-ish | Used in production on ESP32 by Tasmota32. Smallest and easiest to embed. **Best fit** |
| **Lua 5.4** | ~150–250 KB | ~20–40 KB base + GC | ~30–50× slower than C | Lua | Most mature, lots of docs. eLua/NodeMCU heritage |
| **wasm3** | ~64 KB code, ~10 KB RAM ([README](https://github.com/wasm3/wasm3)) | + module | ~5–15× slower (interpreter) | **compiled C/Rust/Zig → .wasm** | The only option that keeps "compile C and send it over". **Minimal-maintenance mode** now. In benchmarks wasm3 beat WAMR's interpreter in both speed and RAM on MCUs ([arXiv 2512.00035](https://arxiv.org/abs/2512.00035)) |
| WAMR (interp) | ~85–100 KB+ | 50–100 KB + module | slower than wasm3 in interp mode | C → wasm | AOT on Xtensa is possible but brings back the IRAM problem |
| MicroPython (embed) | ~300–600 KB | 64 KB+ heap | slowest | Python | Heavy. GC pauses |

**Frame budget.** `FRAME_MS` gives 40 fps (25 ms) on a 64×32 panel = 2,048 pixels. A Berry/Lua game that updates entity state and calls C for sprite blits uses roughly 1–5 ms per frame on a 240 MHz LX6. A per-pixel loop in script (2 k pixel writes) is about 2–6 ms in Berry/Lua and under 1 ms in wasm3. All of these fit. Rule: blits and fonts in C, logic in script. Run the VM on the shell task (10 KB stack, now measured by `tb.py stack`) or a dedicated task with its own budget. Its heap goes in PSRAM.

**Cost:** about 1–2 weeks to embed one VM, define about 20 API calls, port Snake as the proof, and add a sim build so scripts run the same way in `tb.py sim` (the VM is pure C, so it fits `src/core/` rules). **Back-burner.**

### 3c. Data-only updates (cheapest "partial" update)
A LittleFS partition (the 704 KB `storage` above) holds fonts, sprites, game levels, the web setup page's HTML/JS, and later scripts. Writes go through `PUT /api/v1/files/<path>` (token + size cap, written to a temp file and renamed so a power cut leaves the old file) or `tb.py push-assets`. No reboot is needed. The partition can only be added along with the Phase 2 repartition. Today, assets are compiled in. It's only worth doing once there are assets that change more often than the firmware.

## 4. Recommendation

| Phase | What | Effort | USB needed | Risk |
|---|---|---|---|---|
| **1. OTA + rollback** (do first) | `sdkconfig.defaults`: rollback on. `/api/v1/ota` streaming handler (token + on-device confirm + progress screen + 409/413/400 paths, with logging on every step). Mark valid after the health check, with a 60 s deadline. `PROJECT_VER` = `APP_VERSION`. `tb.py deploy --wifi`. Unit tests for the handler's state machine in the sim (the sim's OTA endpoint writes to a file "slot"). Device test: deploy, deploy a deliberately crashing build, and watch it roll back | **2–3 days** | once (bootloader with rollback) | low |
| **2. Supervisor + signing** | new `tidbyt-recovery` env (factory app). Repartition (layout above, `nvs` unchanged). Boot-loop counter. `/api/v1/recovery`. Signed images (`SECURE_SIGNED_APPS_NO_SECURE_BOOT`, key outside the repo). `tb.py recovery` | **4–6 days** | once (bootloader + table + factory + app). **Confirm with the user and take a fresh backup**. Make the flash write all regions in one esptool call so a half-written layout is unlikely | medium, during that one USB flash only |
| 3. Data partition | LittleFS `storage` + file API + `tb.py push` | 1–2 days (within Phase 2's repartition) | no (if added in Phase 2) | low |
| 4. Script apps | Berry (or wasm3 if "compiled C modules" is the goal) + C game API + sim parity | 1–2 weeks | no | low. **Back-burner** |
| ✗ Native ELF modules | not on the original ESP32 (no executable PSRAM, ~5 KB of IRAM free) | — | — | — |

**How a Claude Code session would deploy (`tb.py deploy --wifi`)**
1. `pio run -e tidbyt` (same build as now, `tb.py stack` warning included). Refuse if the git tree is dirty unless `--allow-dirty`, and stamp `PROJECT_VER` = `APP_VERSION+gitsha`.
2. Resolve the device as `tb.py ip` does now (`claude-tidbyt-xxxx.local`, so a second unit never gets the wrong image), with the token from `.device-token` / the paired-client token. `GET /api/v1/health` and log the current version, slot and free heap.
3. Phase 2: sign `firmware.bin` with the local key.
4. `POST /api/v1/ota` (`Content-Type: application/octet-stream`, `Content-Length`, `X-Tidbyt-Token`, `X-Image-SHA256`) with the raw `.pio/build/tidbyt/firmware.bin`. The device shows `INSTALL 0.4.1+abc123? ✕`. The command prints "press ✕ on the Tidbyt" and waits up to 60 s. Then a progress bar appears on the device and in the logs.
5. The device reboots. `tb.py` polls `/health` until the new version reports `ota_state: valid`, or times out and reports "rolled back to 0.4.0" (health should expose `running_slot`, `ota_state` and `last_ota_result`). Optionally chain `tb.py smoke --seconds 60`.
6. No backup is required for a WiFi deploy, because rollback covers it. `backups/` remains required for any USB flash that touches the bootloader or partition table. Nothing runs on the Mac afterwards: it's a single POST from the session.

**What changes in `tb.py` / connect flow**: a new `deploy` subcommand that shares `project_args` and the token logic with `flash`. The skill becomes `tidbyt-flash` with a `--wifi` mode, or a new `tidbyt-deploy` skill. `tidbyt-connect` is unchanged: pairing already gives each machine a token. Whether *every* paired machine may deploy or only the dev machine is a policy call. Suggestion: add a per-client `can_update` flag set when pairing on the device. `tb.py doctor` should report rollback enabled / slot / version.

**Risks recap**
* *Bricking:* only during USB repartitions (Phases 1 and 2, each once). WiFi updates are covered by rollback in Phase 1, and by the supervisor in Phase 2 for the "marked healthy but broken" case.
* *Power loss mid-update:* harmless during the download. During probation it rolls back. The `otadata` switch is power-safe by design.
* *WiFi creds:* never sent by OTA. Stop baking `.env` WiFi into images that go over the air. The image still contains the dev token, so handle it like a secret.
* *LAN attacker:* needs a paired token **and** someone pressing ✕ on the device. Signed images (Phase 2) close the stolen-token case without burning efuses. Physical attackers stay out of scope (as with the stock Tidbyt).
* *Bluetooth during the update:* stays up, with some coex slowdown and frame jitter during flash writes. Measure it in Phase 1.

## Sources
* ESP-IDF v5.3 OTA (rollback, factory fallback, signed apps without secure boot, otadata power safety): https://docs.espressif.com/projects/esp-idf/en/v5.3/esp32/api-reference/system/ota.html
* ESP-IDF latest OTA (unsafe mode for bootloader/partition table, `OTA_WITH_SEQUENTIAL_WRITES`, erase behaviour): https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-reference/system/ota.html
* ESP-IDF external RAM on ESP32 (data-only, inaccessible while flash cache is off): https://docs.espressif.com/projects/esp-idf/en/v5.3/esp32/api-guides/external-ram.html
* espressif/elf_loader 2.1.0 readme: https://components.espressif.com/components/espressif/elf_loader/versions/2.1.0/readme
* Berry: https://github.com/berry-lang/berry
* wasm3: https://github.com/wasm3/wasm3
* wasm3 vs WAMR on MCUs: https://arxiv.org/abs/2512.00035
* Throughput, script speed and supervisor size figures marked "~" are estimates. Measure them in Phase 1.
