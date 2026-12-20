# Nabaztag Terrier — Add-on documentation

A clean, dependency-free server (Python stdlib) that revives an **original
Nabaztag / Nabaztag:tag** by speaking the **Violet protocol** directly — no
OpenJabNab, no openab. It replaces the dead Violet servers.

> **Looking for the integration?** This add-on gives you a warren and a control
> API. If you want the rabbit as a **device with entities** — the belly as a
> light, sleep as a switch, the nose and the voice as selects, the mood and the
> diagnostics as sensors — install
> **[Le Terrier integration](https://github.com/ClaraVnk/terrier-ha)** through
> HACS (custom repository, category *Integration*). It points at
> **[Le Terrier](https://terrier.cyberloutre.fr/)**, the hosted warren, by
> default, or at this add-on if you would rather host it yourself: give it
> `http://<your-home-assistant>:8099` (the control API, container port 8080).

## What it does

- **HTTP boot (`:80`)** — `/vl/bc.jsp` serves the runtime bytecode (the
  **hybrid** build, see *Bytecodes* below), `/vl/locate.jsp` points the rabbit
  at this host.
- **XMPP (`:5222`)** — accepts the rabbit's connection using the documented
  **SASL success-bypass** (no Violet password needed), binds it, keeps it idle,
  and can push `violet:packet` commands. **Every byte the rabbit sends is
  logged** — this doubles as the platform to finish reverse-engineering the
  command/event packets on the real device.
- **XMPP and boot over TLS (`:5223`)** — for a Naboot rabbit whose adoption
  colours you confirmed: TLS 1.3 keyed from its own adoption key (see
  *Adoption key and TLS* below).
- **Control API (host `:8099`, container `:8080`)** — small HTTP API for Home Assistant.


## Bytecodes — and running the server outside the add-on

The server picks the first bytecode that exists, in this order:

1. `$BOOTCODE_FILE`, if you set it — always wins;
2. `/data/bootcode.hybrid` — a bytecode you built yourself and dropped in the
   add-on's persistent storage;
3. `nabaztag-violet/bootcode.hybrid` — the copy **committed in this repo** and
   bundled in the add-on image;
4. `bytecode/bootcode_hybrid.bin` — the local output of `bytecode/build-bytecode.sh`,
   if you rebuilt the bytecode yourself (not committed).

So running it outside Home Assistant takes nothing special:

```sh
python3 nabaztag-violet/server.py          # from a checkout, just works
# or, from anywhere:
BOOTCODE_FILE=/path/to/repo/nabaztag-violet/bootcode.hybrid python3 server.py
# sha256 c0ac2ecfb9942fcb4d451f2019bb162dcde76870ad7eb64bf9e8a3ba9c501f80
```

That is the build you want: stock Violet runtime **plus** the mic stream, the
volume command, Ed25519-gated OTA, and the mDNS announcer *and resolver*. Every
option has an environment-variable override (`SERVER_ADDRESS`, `HTTP_PORT`,
`XMPP_PORT`, `API_PORT`…), so no Home Assistant and no `options.json` are
required.

> Before 0.15.6 nothing ever created `/data/bootcode.hybrid`, so a fresh install
> logged `bootcode file not found` and answered `/vl/bc.jsp` with a 500 — the
> rabbit booted and sat there silently. If you see that, update the add-on.

**The stock Violet / OpenJabNab bytecodes** are in
`nabaztag-violet/vendor/openjabnab/` (`bootcode.violet`, `bootcode.ojn`, from
OpenJabNab's commit 640257f, with their SHA-256), copied into the image as
`/app/bootcode.violet` and `/app/bootcode.ojn`. Use one of them if you want the
original behaviour instead of the hybrid.

Verify what you downloaded:

```
59e91c6a432056ee94b7c8fe8a1eb7da23a9f4539b9c60e031290322bce4de53  bootcode.violet
4b051f42a647e55deacea95d30bdf14c31283cfc2048e3bbe78991e4df7e6724  bootcode.ojn
```

Note that `violet` and `ojn` carry no mic stream, no OTA and no mDNS — point
`BOOTCODE_FILE` at one of them only for comparison or protocol work.

## Install

1. Add the repo `https://github.com/ClaraVnk/nabaztag` (Settings → Add-ons →
   Store → ⋮ → Repositories) if not already.
2. Still running the old **"Nabaztag Server (OpenJabNab)"** add-on from this
   repo's early days? **Stop it** — it uses the same `:80`/`:5222` ports. (It is
   no longer offered in the store; see `legacy/nabaztag-server/`.)
3. Install **Nabaztag Terrier**. Set `server_address` to a **hostname**
   (e.g. `nabaztag.lan`) — **not a raw IP**: the bytecode resolves the XMPP server
   by DNS, so it must be a resolvable name. Then **Start**. (The runtime bytecode
   is bundled — a *hybrid* build, so passive listening and volume work out of the
   box; there's nothing to choose.)

Two advanced options, rarely needed:

- `log_level` (`Debug`, `Info`, `Warning`, `Error`; default `Info`): how much
  the add-on writes to its log. `Debug` to investigate a problem.
- `xmpp_idle_s` (0 to 3600; default 90): seconds without anything received
  from a connected rabbit before its session is cut (it reconnects by
  itself). `0` never cuts.

## Point the rabbit at the server

1. **DNS record** so the rabbit resolves the `server_address` hostname to this
   host (the bytecode resolves the XMPP server by DNS — an IP literal fails):
   ```
   nabaztag.lan  →  <HAOS_IP>
   ```
   Add it where the rabbit's DNS lives (UniFi "Local DNS Records", AdGuard/Pi-hole
   rewrite…). Verify from any device: `nslookup nabaztag.lan` → `<HAOS_IP>`.
2. **Rabbit config** — hold its head while powering it (LEDs go blue), join its
   `NabaztagXX` Wi-Fi, open `192.168.0.1`, set **Violet Platform** to
   `http://<HAOS_IP>/vl` (the IP is fine here — boot/locate don't use DNS), then
   *update and start*.
3. Power-cycle and watch the log: `serving bootcode → … → answered
   violet:iq:sources → bound and idle`. The rabbit then **breathes** = operational.

> **Rabbit on its own VLAN/subnet?** Allow it through the firewall to this host on
> TCP **80**, **5222** and **5223**, and give it a **DHCP reservation** — a changed IP
> silently breaks the (IP-scoped) firewall rule (this cost us hours). On a flat
> home network there's nothing to do.

## WPA3 and WPA2 Wi-Fi — flash Naboot

A stock Nabaztag:tag only speaks the Wi-Fi of 2006 (WEP, WPA), which most
current boxes and access points no longer offer. **Naboot**, this project's
free firmware, gives it **WPA3 (SAE) and WPA2**, and it works with this
add-on: the Wi-Fi is the firmware's business, not the server's.

1. **Flash Naboot 1.0.0.3** from your phone, through the rabbit's own
   configuration page — the illustrated guide is at
   <https://terrier.cyberloutre.fr/naboot>, the signed image in
   [`firmware-arm/releases/`](https://github.com/ClaraVnk/nabaztag/tree/main/firmware-arm/releases)
   (`naboot-1.0.0.3.signed.sim`). Flashing is at your own risk; a failed
   flash is recoverable over JTAG.
2. **Configure it**: head button held while plugging it in (belly **blue**),
   join its `Nabaztag-XXXX` Wi-Fi, open `http://192.168.0.1` — Naboot's own
   setup page. Choose your network and **WPA3 or WPA2**, enter the key, then
   under **Advanced → Server** set the **Boot URL host** to
   `<HAOS_IP>/vl`, and connect.
3. The log shows the same as above: `serving bootcode → … → bound and idle`.

Later firmware updates can be pushed from Home Assistant through `/api/ota`
(see *Control API*), no more trips to the configuration page.

WPA3 with H2E-only access points is in beta.

### Adoption key and TLS (0.17.0)

A Naboot rabbit (1.0.0.0 or later) runs one key exchange with its server the
first time it boots there, and lights **five colours** on its belly. The
add-on computes the same five. If they match, nobody stood in the middle of
the exchange, and the key becomes the rabbit's:

1. Plug the rabbit in. The add-on's log says
   `kx: <mac> agreed a key; its belly shows top …, left …` and Home
   Assistant shows a notification.
2. Open the add-on's **Web UI** (Settings → Add-ons → Nabaztag Terrier →
   *Open Web UI*; since 0.19.0), or `http://<HAOS_IP>:8099/adoption?token=<the
   API token>`. Compare the five colours, laid out as on the belly, and
   answer **Yes, the same** or **No, they differ**. One address may start
   four key exchanges an hour, and at most sixteen keys wait for an answer:
   past that, `kx.jsp` answers `429` until you confirm, reject or forget some.
3. Unplug the rabbit and plug it back in. From then on:
   - its runtime bytecode is **signed** with its key — the rabbit refuses any
     other, so nobody on your network can hand it a bytecode of their own;
   - its XMPP session runs inside **TLS 1.3** on port **5223**, and from the
     next boot on, so does the bytecode download. Nobody on the network can
     read what it says or hears, or send it commands;
   - what it plays comes down that session too: the add-on's sounds and
     choreographies (up to 200 KB, three at a time), its microphone stream
     (`RS session` instead of UDP), the RFID tags it reads, and the firmware
     images pushed by `/api/ota`, which it still verifies itself before it
     flashes;
   - the plain port refuses that rabbit's MAC.

A stock rabbit, or a Naboot one before you answer, is served exactly as
before. What stays outside the session: radio and podcast streams, and any
sound on another host's URL, which the rabbit fetches itself; a sound over
200 KB, sent by URL as before; and a push-to-talk recording (head button
held), which the runtime still posts to `record.jsp` over plain HTTP.

**Naboot 1.2.0.0 and later** (since 0.18.0) get the runtime Le Terrier
serves them: DHCP and DNS replies checked, HTTP answers bounded, and
**`https://` streams opened by the rabbit itself**. For `/api/play?url=https://…`
the add-on follows the redirects, checks the host's certificate chain with
its own store and sends the rabbit the one root that chain ends at; the
rabbit then checks the host against that root, encrypted end to end. A host
whose chain the add-on cannot verify is not sent at all (the log says
`cannot be verified`). `http://` addresses play as before.

**Post-quantum adoption** (since 0.20.0). A Naboot built with `adoption_pq`
asks for the hybrid exchange: X25519 **and** ML-KEM-768 (FIPS 203), both
secrets hashed into the key, as on Le Terrier. Whoever records the exchange
today would need to break both, a quantum computer included. The log then
says `agreed a hybrid X25519+ML-KEM-768 key`; the colours and the steps above
are the same. A rabbit adopted before, with X25519 alone, renews its key the
same way on its first boot under such a Naboot (its current key proves it is that rabbit, so no
colours to check again); the log says `renewed key proved`. Older Naboot
images keep the X25519 exchange they always had.

The keys are in `/data/adoption-keys.json`, kept by Home Assistant's
backups. **Losing that file locks a confirmed rabbit out**: it refuses every
unsigned bytecode. The way back is the rabbit's own reset — head button held
while plugging it in, `http://192.168.0.1/reset`, set it up again — then
**Forget this key** on the adoption page, so it can run a new exchange.

> **Moving a rabbit between Le Terrier and this add-on.** Its key belongs to
> one server. A rabbit confirmed on Le Terrier needs the same reset before it
> can be adopted here, and the other way round.

## Control API (Home Assistant)

Reached on host port **8099** (container `:8080`). If a single rabbit is connected
`mac` is optional; otherwise pass `?mac=<lowercase-no-colons>`.

**Every `/api/` request needs the API token** (since 0.19.0), as the
`X-API-Token` header (a `?token=` query parameter still works, but it ends up
in logs and browser history). Anything else gets `401`.

- **Where the token comes from.** Leave `api_token` empty and the add-on
  generates one on its first start, keeps it in `/data/api_token` (so it
  survives restarts, updates and backups) and shows it on its **Web UI**
  (Settings → Add-ons → Nabaztag Terrier → *Open Web UI*), with a copy
  button. The log only says `control API token: …<last 4 characters>`, so a
  log pasted into an issue gives nothing away. Or set your own in the
  `api_token` option.
- **Home Assistant `rest_command`s**: add the header, e.g.
  ```yaml
  headers:
    X-API-Token: !secret nab_token
  ```
  with `nab_token: "<the token>"` in `secrets.yaml`. The packages in
  `home-assistant/` already do.
- **The Web UI** (Settings → Add-ons → Nabaztag Terrier → *Open Web UI*, or
  the sidebar) goes through Home Assistant's ingress: Home Assistant has
  already checked who you are, and no token is needed there.
- A request a browser marks as cross-site (`Sec-Fetch-Site: cross-site`) is
  refused even with the token: a web page cannot switch the microphone on
  with an `<img src=…/api/mic?on=1>`.

**Upgrading from 0.18.x with an empty `api_token`:** until you add the token,
your `rest_command`s get `401` (the add-on log and a Home Assistant
notification say so). Copy the token from the Web UI into `secrets.yaml`, add the
`headers:` block above, and reload. Before 0.19.0 an empty token meant an open
API, and any device on the LAN could confirm its own adoption key for a
rabbit, forget a confirmed one, or switch the microphone on and download what
it heard.

The rabbit has **two command channels** (reverse-engineered from the bytecode):

- **Programs** (`MessagePacket`, type `0x0A`) — the rich channel: play audio,
  move ears to precise angles, run RGB light shows. Resources (audio, light
  shows) are fetched by the rabbit over HTTP **from this add-on** (`/res/…`).
- **Ambient** (`AmbientPacket`, type `0x04`) — belly icons, the bottom LED, the
  nose, sleep/wake. *Ambient "ears" only wiggle the ears back home + beep* (the
  original "a friend moved their ears" effect) — it does **not** set an angle;
  use `/api/ears` (a program) for real positioning.

Endpoints:

- `GET /api/status` — `online` (any rabbit connected), connected rabbits with
  their XMPP resource + `uptime`, and `last_seen` (recently-dropped rabbits with
  `offline_for`) — so a silent drop (e.g. a DHCP IP change) is visible at a glance.
- `GET /api/say?text=Aujourd'hui… pluie !` — **local TTS** (espeak-ng → WAV,
  bundled, no cloud): the rabbit speaks the text. `&voice=fr&speed=160&pitch=50`,
  `&wait=1` to block. This is the simplest way to make the rabbit talk. A
  **`[pause]`** (or `[pause 800]` ms) marker in the text becomes a **real silence**
  — used mainly for the iconic weather cadence (`Aujourd'hui [pause] pluie !`).
  Note: splitting around a pause means each part is synthesized separately, so the
  prosody is a bit staccato — kept for the weather signature, not general replies.
- `GET /api/play?url=<mp3/wav>` — **stream + play audio** from a URL (e.g. a
  Home-Assistant/Piper TTS media URL). `&wait=1` blocks until it finishes.
  Also accepts **`POST`** with the audio bytes as the body (served from `/res/`).
  The rabbit decodes **MP3 and WAV (PCM, 22 kHz/16-bit mono)** — both verified live.
- `GET /api/jingle?name=acquired` — play an **original Nabaztag jingle** (extracted
  from the firmware, rendered on the fly by a tiny built-in MIDI synth). `GET
  /api/jingle` (no name) lists them: `acquired, ack, abort, ministop, ears,
  rfid_ok, start_record, end_record, start_interactive, end_interactive, previous,
  next`. `&wait=1` blocks. Set the **`connect_jingle`** option to a jingle name to
  have Nabi play it automatically when it comes online (empty = off).
- `GET /api/volume?level=70` — **set the speaker volume** (`0`–`100`, 100 = loudest).
  Needs the hybrid bytecode (the `SV`/`sndVol` command). Persists across reboots
  (re-applied on reconnect), per rabbit. Exposed in HA as `nabaztag_volume` + a slider.
- `GET /api/ears?left=8&right=2` — **move the ears** to positions (~0..16) via a
  choreography; `&dir=0|1` sets rotation direction.
- `GET /api/led?led=top&r=0&g=238&b=0` — **full RGB** on one LED
  (`bottom|left|middle|right|top`) via a choreography.
- `GET /api/choreography?spec=100,0,motor,0,180,0,0,5,led,4,0,238,0` — raw light
  show: `tempo,(time,order,p3,p4,p5,p6)…` (`motor`→ear,angle,_,dir / `led`→led,r,g,b).
- `GET /api/program?text=ST%20http://…|MW` — raw program (`|` = newline).
- `GET /api/weather?v=storm` — belly icon (`sun|cloudy|smog|rain|snow|storm`).
- `GET /api/nose?v=1` — nose (0 none / 1 blink / 2 double-blink).
- `GET /api/bottomled?v=3` — bottom belly LED (palette index, no fetch).
- `GET /api/earwiggle?left=1&right=1` — the ambient "ears wiggle home" effect.
- `GET /api/sleep?on=0` — wake (`0`) or sleep (`1`).
- `GET /api/state` — ask the rabbit to report its XMPP/run state (logged).
- `GET /api/lastrecording?format=pcm` — download the last **push-to-talk**
  recording (hold the rabbit's head button and speak). `pcm` = 16-bit PCM WAV
  (decoded, for STT); `adpcm` = the raw IMA-ADPCM upload. The rabbit POSTs it to
  `/vl/record.jsp` automatically. This is the Phase-2 voice input.
- `GET /api/ambient?svc=8&val=1` — generic AmbientPacket (repeatable `svc`/`val`).
- `GET /api/raw?b64=<base64>` — inject a raw violet packet.

## Voice (push-to-talk → conversation agent)

Hold the rabbit's **head button** and speak; on release it records the mic and
POSTs the audio here. With the voice pipeline on, the add-on transcribes it
(bundled **whisper.cpp**), sends the text to a Home Assistant **conversation
agent** (e.g. Claude), and speaks the reply. The agent can also drive the rabbit
by putting `[ears L R]`, `[led ZONE R G B]` or `[nose N]` tags in its reply.

Enable it in the add-on **Configuration**:

- `voice_pipeline`: `true`
- `conversation_agent`: which "brain" answers — **your choice of agent entity**:
  - `conversation.claude_conversation` → **Claude** (chatty; can move the rabbit via
    the action tags), or
  - `conversation.home_assistant` → **Home Assistant's own Assist** (local intents —
    controls your home, tells the time, etc.), or
  - *empty* → just echo the transcription back.
- `stt_language`: `fr`
- `stt_model`: `tiny | base | small` (default **`small`**) — the whisper.cpp
  model. Bigger = more accurate but slower; even `base` does decent French on
  the rabbit's 8 kHz mic. **Since 0.19.0 no model is in the image** (it was
  two thirds of it, for a voice that is off by default): when
  `voice_pipeline` or listening is on, the add-on downloads the chosen one
  once, at start, into its `/data/models` (tiny 78 MB, base 148 MB, small
  488 MB), from a fixed revision and checked against its SHA-256, and keeps
  it there (Home Assistant backups included). The log says
  `STT: model … ready`; until then a press is transcribed as nothing. A
  failed download (no Internet access, for one) is logged and tried again
  10 minutes later.
- `tts_engine`: `espeak` (bundled, robotic, fully local) or **`piper` / `ha`**
  (speak through **any** Home Assistant TTS entity — fetched via the Supervisor
  proxy). Use `piper`/`ha` for a natural voice.
- `tts_entity`: **which HA voice** to speak through when the engine is `piper`/`ha`.
  Point it at any `tts.*` entity in your Home Assistant — this is the dial for
  "Siri/Alexa-natural":
  - `tts.piper` (default) — local neural, free; for a softer French voice pick
    **`fr_FR-siwis-medium`** in the Piper add-on.
  - `tts.home_assistant_cloud` — HA Cloud / Nabu Casa, very natural, privacy-friendly.
  - `tts.elevenlabs` — the most natural (cloud, paid).
  - `tts.google_cloud` / `tts.azure` / `tts.openai` — natural neural cloud voices.
  - self-hosted Kokoro / XTTS via Wyoming — natural *and* local (more setup).

  > `espeak`/`piper` stay on your network; the cloud entities send the spoken text
  > to a third party. Choose to taste.
- `voice_pitch`: shift the voice **up** by this many percent for a cuter / younger,
  more playful timbre (`0` = off and **the most natural**; ~`12`–`18` is a nice
  "mignonne" range; `>30` = chipmunk). Needs ffmpeg (bundled).

Keep replies short — the charm is brevity. The agent's instruction (the Nabi
persona + the action-tag explanation) is built in; you shape the *content* by
choosing the conversation agent and its own system prompt.

### Passive listening ("hey Nabi") & privacy — BETA

> **Beta.** Hands-free "hey Nabi" works end-to-end but wake-word accuracy and
> barge-in handling are still being tuned. **Push-to-talk is the stable path.**

A hands-free wake word is **opt-in and OFF by default** — a deliberate privacy
choice (push-to-talk needs no always-on mic). When it is **off, the rabbit does
not stream its microphone at all**; nothing is captured or sent. Controls:

- `auto_listen`: `false` (default) → no passive listening. Set `true` to start it
  automatically once the rabbit is idle.
- The wake word is **`nabi`** (built in).
- `wake_chime`: a short jingle played as a "got it" cue after the wake word (once
  the mic stops, while the agent thinks) — default `start_record`; `none` to disable.
- Toggle it **at runtime** with `GET /api/mic?on=1` / `?on=0`. Turning it **off
  sends `RT`**, so the rabbit *stops capturing* — it is not a server-side mute.
  The `home-assistant/` package exposes this as the `nabaztag_listen` rest_command
  and a **"Nabi passive listening" toggle** for a dashboard.

The bundled bytecode is already a *hybrid* build, so passive listening works out
of the box; push-to-talk is always available regardless of this setting.

**One rabbit listens at a time** (since 0.19.0): the last one sent the mic
(`/api/mic?on=1&mac=…` moves it; a rabbit that comes online does not take it
from another one that is connected). Audio is accepted only from that rabbit's
address, and over UDP only from the first sender after each start, so nothing
else on the network can speak a command into it. A push-to-talk recording is
accepted only from the address of a connected rabbit, at most 512 KB, and the
reply plays on the rabbit that recorded it. The volume is kept per rabbit.

## Home Assistant integration (REST)

The integration is **pure REST** — no MQTT broker. Home Assistant drives Nabi
through this add-on's HTTP control API via `rest_command`s. Two ready-to-paste
packages ship in [`home-assistant/`](https://github.com/ClaraVnk/nabaztag/tree/main/home-assistant):

- **`nabaztag.yaml`** — the `rest_command`s (say / play / ears / led / weather /
  nose / sleep / jingle / volume / listen) plus helper scripts.
- **`proactive.yaml`** — the **Claude-driven proactive companion**: Nabi pipes up
  on its own in Violet's tone (morning greeting + agenda/weather briefing, welcome
  home, spontaneous remarks where Claude may stay silent, "the sky turned", a
  silent belly that mirrors the weather), plus a reusable **`nabaztag_notify`**
  script (route any house event through Nabi's voice). Gated by a master switch +
  a **night-mode** sensor that silences speech *and* sleeps the rabbit 22:00→08:00.
- **`nabaztag_tasks.yaml`** — **standing orders by voice** (« préviens-moi quand la
  batterie de l'aspirateur est pleine », « rappelle-moi de sortir le linge dans 40
  minutes », « oublie tout »). Exposes three scripts as **tools** to your Claude
  conversation agent — `nabaztag_remember_task` (watch an entity state/threshold),
  `nabaztag_remind` (timed reminder), `nabaztag_forget` — backed by a 5-slot store
  and a 1-minute engine that announces via `nabaztag_notify`, then forgets the task.
  Needs the **Anthropic integration's "Control Home Assistant"** enabled, and the
  three scripts **plus the entities to watch** exposed to Assist. See the file
  header for the exact steps.
- **`rfid.yaml`** — remembers the last scanned tag (to discover ids) and dispatches
  known RFID/Ztamp tags to actions.
- **`ambient.yaml`** — simpler example ambient automations (belly = colour of the
  day, morning/night, arrival, appliance-done, intercom).
- **`entities.yaml`** — optional **dashboard controls** (a sleep toggle, a nose
  selector, an ears slider, belly R/G/B sliders) built from input helpers +
  automations on those `rest_command`s — replaces the old MQTT entities, no broker.
- **`home-assistant/blueprints/nabaztag_event_reaction.yaml`** — a **point-and-click blueprint**:
  pick any entity + the state that should fire + a message, and Nabi reacts in its
  voice (via `nabaztag_notify`) — no YAML. The easy way to wire house events
  (doorbell, laundry done, a door opening…) to Nabi. Drop it in
  `/config/blueprints/automation/` then **Settings → Automations → Create →
  *Use a blueprint***.

Set `nab_api` (`<HAOS_IP>:8099`) and `nab_mac` in `secrets.yaml`, drop the files
in `/config/packages/`, and reload YAML.

## Inputs → Home Assistant events (button / RFID / ears)

Nabi is also an **input device**: it reports its head **button**, **RFID/Ztamp**
tags, and **ear-by-hand** movements, and the add-on re-emits them as a Home
Assistant event named **`nabaztag_event`** (fired via the Supervisor proxy — no
config needed). Trigger automations on it:

- **Button** — `type: button`, `clic` (1–4) and `action`:
  `click` (single), `double_click`. *(Long / double-long presses drive
  push-to-talk recording, so they are not reported as button events.)*
- **RFID/Ztamp** — `type: rfid`, `tag` (the tag id) — tag an object to trigger a
  scene. Reported over HTTP (`/vl/rfid.jsp`), works on the stock bytecode. The
  ready-made **`home-assistant/rfid.yaml`** package remembers the last tag (to
  discover ids) and dispatches known tags to actions. Test it without a physical
  tag by replaying the request: `curl "http://<HAOS_IP>/vl/rfid.jsp?sn=<mac>&t=deadbeef01"`.
  For a rabbit whose adoption key you confirmed, that replay is ignored: its
  tags count only inside its TLS session, or (older runtimes) from the
  address that session connects from.
- **Ears** — `type: ears`, `left` / `right` (~0..16) when you turn the ears by hand.

Every event carries **`verified`** (since 0.19.0): `true` when it came from a
rabbit that proved itself with its adoption key (TLS), `false` otherwise. A
rabbit without a confirmed key speaks the plain Violet protocol, which has no
credential: anything on your network can claim to be it. Gate an automation
that opens or unlocks something on `verified: true`.

```yaml
automation:
  - alias: "Nabi button → toggle a light"
    trigger:
      - platform: event
        event_type: nabaztag_event
        event_data: { type: button, action: click }
    action:
      - service: light.toggle
        target: { entity_id: light.living_room }

  - alias: "Nabi RFID → run a scene"
    trigger:
      - platform: event
        event_type: nabaztag_event
        event_data: { type: rfid }
    action:
      - service: rest_command.nabaztag_say
        data:
          api: !secret nab_api
          mac: !secret nab_mac
          text: "Tiens, un objet magique… {{ trigger.event.data.tag }} !"
```

## Personality — let it live, or make it yours

Nabi can have **a life of its own** or be **entirely driven by you** — your choice
via the `personality` option:

- **`personality: discret | normal | vif`** — the add-on animates Nabi on its
  own: a gentle random behaviour (an ample ear wiggle, a soft side-LED pulse, or
  a nose blink) at random intervals, **daytime only**, and never on top of a
  voice reply. It deliberately leaves the **belly LED** alone so it won't fight a
  colour-of-the-day. The level sets the cadence — `discret` ≈ a few times/hour,
  `normal` ≈ every ~10–25 min, `vif` ≈ every few minutes (advanced env overrides
  `personality_min_s` / `personality_max_s` exist but aren't exposed in the UI).
- **`personality: off`** (default) — Nabi just breathes, and **you** decide what
  it does, when, via Home Assistant automations (see `proactive.yaml` for the full
  Claude-driven companion, or `ambient.yaml` for simpler "signs of life").

> **Note — `off` does not mean asleep.** It only removes the *extra* autonomous
> moves; a connected rabbit still **breathes** (the stock idle animation) until
> something explicitly sends it to sleep (`/api/sleep?on=1`). "Night mode" in the
> companion package silences proactive speech *and* sleeps the rabbit through the
> quiet window — the breathing is not the `personality` option.

Pick one — don't run `vif` *and* HA idle automations at once, or they'll both
move the ears. Test a behaviour instantly any time with `GET /api/personality`.

## Status

- **Phase 1 — working, verified live:** the rabbit boots our server, **breathes**,
  and is fully driven — ears (choreography), the 5 RGB LEDs, nose, audio, and TTS
  (it **speaks**). All packet formats were reverse-engineered and verified against
  the bytecode. The key to pushed commands: the server answers the rabbit's
  **presence** so it reaches `ssFree` (and treats `<unbind>` separately from bind).
- **Phase 2 — working, verified live, no custom firmware:** button **push-to-talk**
  → bundled **whisper.cpp** STT → **conversation agent (Claude)** → spoken reply
  (espeak or **Piper** voice), with the agent able to move the ears/LEDs/nose.
- *asleep = LEDs off + ears down*; *breathing = awake/idle* — command it while it
  breathes (or send `/api/sleep?on=0` first).
