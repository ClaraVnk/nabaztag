# Changelog

## 0.21.0

- **Adoption v3: the colours can no longer be matched by a party in the
  middle.** A Naboot rabbit built with `kx_commit` asks `kx.jsp?v=3`: the
  add-on commits to a nonce before the rabbit sends its own with the
  ciphertext, and reveals it after; both go into the key and the colours.
  In v2 whoever sat between the rabbit and the add-on could pick its
  ciphertext after seeing the rabbit's and match the five colours in
  seconds. Such a rabbit refuses an add-on before this version (it boots
  without a key); rabbits on an older Naboot adopt as before.

## 0.20.0

- **Post-quantum adoption, as on Le Terrier.** A Naboot rabbit built with
  `adoption_pq` gets the hybrid X25519 + ML-KEM-768 key exchange
  (`kx.jsp?v=2`, then the ciphertext's POST); before, it fell back to
  X25519 alone here. A rabbit adopted with X25519 alone renews its key with
  ML-KEM-768 on its next boot (`kx.jsp?r=1`), proved by a TLS handshake on
  `<mac>.pq` before the old key is dropped. ML-KEM-768 in pure Python
  (`mlkem.py`, Le Terrier's), held to OpenSSL 3.5 and the firmware's vectors.

## 0.19.1

- **The add-on starts again on a current Home Assistant.** Its base image
  (`python:3.15-alpine`) is named in the Dockerfile: the Supervisor no longer
  reads `build.yaml`, built it on Home Assistant's own base, and the add-on
  stopped at once with `python3: not found`. `build.yaml` is gone.

## 0.19.0

The fixes of the add-on review of 2026-11-18. Each finding has its test in
`tests/test_review.py`.

- **The control API needs its token** (was open with `api_token: ""`). Any
  device on the LAN could confirm its own adoption key for a rabbit and hold
  its TLS key, forget a confirmed key, switch the microphone on and download
  what it heard. Now an empty `api_token` means a token generated on the
  first start, kept in `/data/api_token` and shown on the add-on's Web UI
  with a copy button; a Home Assistant notification says so once. The log
  shows only its last four characters: logs get pasted into issues.
  **Upgrade:** your `rest_command`s get `401` until you add
  `headers: {X-API-Token: !secret nab_token}` (the packages in
  `home-assistant/` do) with the token from the Web UI in `secrets.yaml`, or set
  your own in `api_token`. A request a browser marks cross-site is refused
  even with the token (the `<img src=…/api/mic?on=1>` case).
- **The adoption page is in the add-on's Web UI** (ingress): Home Assistant
  authenticates you, no token needed there. Port 8099 stays, with the token.
- **A rabbit in the BOSH fallback is sent back to XMPP** (`/http-bind` gets
  Le Terrier's terminate, not an empty 200). After every add-on restart a
  rabbit could stay there, deaf, until unplugged.
- **`record.jsp` only from a connected rabbit's address**, at most 512 KB,
  and the reply plays on that rabbit. Anyone could POST audio to the
  conversation agent.
- **The UDP microphone only from the rabbit that was sent `RS`**, first
  sender kept; its buffer is capped at 1 MiB.
- **A bytecode fetch closes the zombie session** of that rabbit (Le
  Terrier's `_drop_stale_session`), but only from the session's own address
  or over TLS, so one GET cannot cut a rabbit off.
- **A confirmed rabbit's HTTP is believed only over TLS or from its TLS
  session's address**: a plain `bc.jsp` no longer rewrites what its session
  carries, and a plain `rfid.jsp` in its name no longer fires events (Le
  Terrier's `vouch` and `_serve_rfid`). Every `nabaztag_event` now carries
  `verified`.
- **Key exchanges are limited**: four new keys an hour per address, sixteen
  waiting at most.
- **XMPP limits from Le Terrier**: 32 KB per unfinished stanza, 120 s to
  authenticate, 16 connections per address and 64 in all; HTTP handlers time
  out after 30 s; request bodies are capped.
- **The `<presence/>` nudge** (Le Terrier, 2026-10-30): a bind with no
  presence after it gets one, up to three times, so a lost presence no longer
  leaves the rabbit deaf to choreographies and LEDs.
- **Several rabbits**: the microphone belongs to one rabbit at a time, the
  volume is kept per rabbit, `?mac=` accepts colons.
- **Smaller image, about 500 MB less**: the Whisper model (~466 MB) is no
  longer in the image, nor Alpine's unused second Python (37 MB) and curl.
  When `voice_pipeline` or listening is on, the chosen model is downloaded
  once at start into `/data/models`, from a fixed revision and checked
  against its SHA-256 (it was fetched from `main`, unchecked, without a
  timeout). Voice users: the first start after the update downloads it
  (488 MB for `small`); presses before it is ready are transcribed as
  nothing.
- Smaller things: stanzas split inside a UTF-8 character, iq ids and
  resources echoed unchecked, `/api/ota?path=` reading any file (now `/share`
  or `/data/ota` only, and a checked `name`), the token in Debug logs,
  `state.json` written in place on every mic re-arm, `last_record.wav`
  written on every press, no SIGTERM handler (every stop waited for SIGKILL),
  jingles synthesised on every play, a missing translation (`xmpp_idle_s`),
  `tools/nabdns.py` dying on a malformed query.
- Not done: an AppArmor profile (a wrong one stops the add-on, and it cannot
  be tried here on a Home Assistant host); pending keys over TLS to keep a
  proven MAC off the plain port (needs the firmware's behaviour measured in
  the emulator first).

## 0.18.0

- **Renamed Nabaztag Terrier.** Same slug (`nabaztag_violet`): an installed
  add-on updates in place and keeps its adopted rabbits and options.
- **Today's runtime for Naboot rabbits** (`bootcode.tls`, 112 054 bytes,
  `RUNTIME=tls bytecode/build-bytecode.sh`), with Le Terrier's fixes since
  0.17.0: an ear turned by hand is noticed again after a lost session (the
  "amoureux" ears), a whitespace keepalive no longer swallows every later
  stanza, and the runtime knows `xmpp-btn`. The add-on leaves that one off:
  a long press still records to `record.jsp`, the add-on's push-to-talk.
- **Naboot 1.2.0.0 and later get Le Terrier's baseline-https**
  (`bootcode.https`, 116 281 bytes, the default `bytecode/build-bytecode.sh`),
  chosen by the boot URL's `v=`: DHCP and DNS replies checked, HTTP answers
  bounded, and `https://` streams opened by the rabbit itself. The add-on
  sends the root the host's chain ends at as `res:N`, then
  `ST https://host/path#r<N>@<time>`; a host it cannot verify is not sent.
  Radio relayed in the session and updates fetched from GitHub stay off.
- Proven in the emulator on 2026-11-16 (`firmware-arm/emulator/tools/addon-https-proof.sh`,
  Naboot 1.2.0.1's bootloader, an image with `tls_certs`): the rabbit checks
  the host's chain (`https: ready`) and plays the sound (50 092 bytes), as
  `firmware-arm/emulator/tools/https-proof.sh` shows it through Le Terrier.

## 0.17.0

- **The adoption key and TLS, as on Le Terrier.** A Naboot rabbit (1.0.0.0
  or later) runs its key exchange with the add-on and lights five colours on
  its belly; the add-on's new page, `http://<HAOS_IP>:8099/adoption`, shows
  the same five and asks whether they match (a Home Assistant notification
  points to it). Once you confirm, the rabbit's bytecode is signed with its
  key and its session runs inside TLS 1.3 on port **5223**, the bytecode
  download too from the next boot. See *Adoption key and TLS* in the
  documentation. A stock rabbit is served exactly as before.
- **Everything else inside the session too.** For a confirmed rabbit the
  add-on's sounds and choreographies (`ST`/`MU`/`MC`/`CH res:N`, up to
  200 KB), the microphone (`RS session`), RFID tags and `/api/ota` images
  (`FW res:N <signature>`) travel inside its TLS session, as on Le Terrier.
  Radio, podcasts and other hosts' URLs stay URLs.
- **A new runtime for Naboot rabbits** (`bootcode.tls`, 114 082 bytes, built
  from OpenJabNab 640257f by `bytecode/build-bytecode.sh`): the TLS client,
  plus everything since the hybrid -- a session that notices a dead server,
  bounded HTTP answers, a rabbit that goes back to sleep after speaking at
  night. Stock rabbits keep the hybrid, which they can run.
- **Keepalive.** A bound rabbit the add-on has said nothing to for 45 s is
  sent a state query: the new runtime closes a session it has read nothing
  from for 150 s.
- **Python 3.13** base image (TLS with a pre-shared key needs it).
- Proven in the emulator against this add-on, Naboot 1.0.0.3's bootloader
  and the new runtime (`firmware-arm/emulator/tools/addon-tls-proof.sh`):
  exchange, confirmation, the signed runtime, `locate.jsp` and XMPP inside
  TLS 1.3, a sentence spoken, then `bc.jsp` itself inside TLS on the next
  boot; no processor reset. Left alone seven minutes, the rabbit keeps one
  session (twice reconnected without the keepalive). Not yet on a real
  rabbit.

## 0.16.4

- **An OTA no longer resets the rabbit inside the signature check.** The
  runtime bytecode now collects garbage before calling `verifySig`. The
  opcode allocates its scratch after taking its operands' heap indices, and
  when that allocation ran the collector the compaction moved both; the
  length it then read was garbage and the memcpy that followed was a data
  abort -- nose green, one belly light blue, then the boot colours, nothing
  written. Reproduced in the emulator with the real 215 KB image and fixed
  there; the same run now reaches white and `flashFirmware`. The firmware
  side of the fix (the opcode re-reading its operands) ships with the next
  image; the bytecode works around it on the firmware already flashed.

## 0.16.3

- **A neural voice is now re-encoded for the rabbit's decoder, so it is
  actually heard.** With `tts_engine: piper` (or any Home Assistant TTS
  entity) the audio was streamed to the rabbit exactly as the engine produced
  it: Piper a 22050 Hz WAV, a cloud voice a 44.1 kHz stereo MP3. The VS1003 in
  the rabbit wants mono, and a WAV long enough to be a sentence overruns its
  playback buffer — three seconds of Piper is 132 KB, where about 47 KB fits.
  The result was a rabbit that moved its ears, lit its belly and played every
  built-in jingle perfectly, and stayed completely mute on speech. The espeak
  path had always downsampled for this very reason; this one had not.
  Speech from a Home Assistant engine is now mono 22050 Hz MP3 at a constant
  64 kbit/s — the format Violet itself streamed to these rabbits, and a fifth
  of the size. If ffmpeg fails the original bytes are sent as before.
  Reported from the contact form, on a rabbit whose jingles worked and whose
  voice never came.

## 0.16.2

- **A healthy rabbit is no longer dropped after every sound.** 0.16.1 dropped
  the stream when a resource bind was not followed by its session within 15 s.
  On a real rabbit that is every sound: after playing, it binds `streaming`,
  then `idle`, and sends no session for either. Every sound was followed by a
  drop and a reconnect, so the rabbit was gone for about 22 s each time (8 times in
  2 hours on 2026-10-24), and a sound sent in that window could not play.
  It still plays the next sound without that session (two announcements 5 s
  apart, same day), so the session was never the test. The test is now the
  one that matters: a sound pushed to an `idle` rabbit that does not bind
  `streaming` within 10 s drops the stream. That still covers the stuck rabbit
  of 2026-10-23, which ignored everything it was sent. Reported by
  **pacifox**.
- The microphone owed back after a sound is now returned on the `idle` rebind
  itself. It was returned in the session branch, which a rebind never
  reaches.
## 0.16.1

- **A capture in flight is no longer cancelled from under its owner.** The
  clearing `RT` sent on a fresh session rescues a rabbit left recording by a
  dropped link, which is why 0.16.0 made it unconditional. But there is one
  stream it must not touch: the seconds after the wake word, while the command
  is being collected. That is Le Terrier's test — do not clear a capture that
  is *in flight* — adopted here for the one case where this add-on has a
  bounded capture to ask about. Everything else is a steady state, and for
  that the re-arm is still the answer.
  Worth recording what is *not* the test: whether datagrams are arriving. They
  arrive either way. A rabbit left streaming by a dropped link sends exactly
  like one streaming on purpose (**pacifox**, #23 finding 6), so the receiver
  cannot tell an orphan from a wanted stream — only server-side intent can.

## 0.16.0

- **Every pushed sound gets the speaker to itself.** The rabbit is half-duplex
  and says nothing about it: the firmware refuses to play anything while the
  microphone is capturing, and refuses it silently. The wake-word path had
  always stopped the mic by hand before speaking; nothing else did. So a sound
  pushed while passive listening was on — a reply, a jingle, anything from
  `/api/say` — was fetched over HTTP, answered `200`, and never heard. Now any
  program carrying `ST`, `MU` or `MC` stops the capture first, and the mic
  comes back when the rabbit rebinds its `idle` resource, which is the rabbit
  saying the sound is over. That signal replaces the duration guess added in
  0.15.9: a duration is an estimate, a rebind is a fact. Reported by
  **pacifox** (#23 finding 5, #27 finding 4); measured in the emulator
  (`firmware-arm/emulator/scenarios/vm/i23-lost-rt.txt`), where the sound
  pushed after a reconnect went from refused to played in full with the
  firmware unchanged.
- **The microphone waits for a sound to finish instead of being refused by
  it.** `rec_start()` in the firmware refuses while something is playing, also
  in silence, so an `RS` sent mid-sound left the server believing the mic was
  on when it was not. `/api/mic?on=1` and the wake loop now go through one
  place that defers until the rabbit is idle again.
- **Four microphone programs on each reconnect, down to one.** The wake loop
  sent its own `RS`, which could land between the clearing `RT` at 1.5 s and
  the connect jingle at 3.5 s — so the jingle had to take the speaker back off
  it. This is the duplicate `RS` **pacifox** measured in #28. The jingle now
  holds the speaker until it has been pushed.

## 0.15.9

- **A rabbit that lost its `RT` stayed mute for good.** The rabbit is
  half-duplex and says nothing about it: the firmware refuses to play anything
  while the microphone is capturing, and refuses it silently. So a session
  that dropped while the mic was running left the rabbit recording, and from
  then on every sound was downloaded in full, answered `200`, and never heard
  — until something sent an `RT` or it was unplugged. Three things kept it
  there: the clearing `RT` was skipped whenever we believed the capture was
  ours, the re-arm afterwards only fired when the listen flag had been read
  from disk rather than set at runtime, and the re-arm itself was a fixed 4 s
  timer that landed in the middle of the connect jingle it was meant not to
  disturb. Now: always clear, record the flag when it is written, and let the
  jingle arm the mic once its own clip has been heard. Reported by **pacifox**
  (#23, finding 5); reproduced and measured in the emulator
  (`firmware-arm/emulator/scenarios/vm/i23-lost-rt.txt`), where the sound
  pushed after a reconnect went from refused to played in full.
  One thing it does not fix: the rabbit plays a beep of its own about 1.2 s
  after it comes back and no server-side timing can get an `RT` in before it,
  so that beep is still lost.

## 0.15.8

- **A reconnecting rabbit is no longer shadowed by its own dead session.**
  Since 0.15.7 the rabbit reconnects instead of rebooting, and the server kept
  the previous session: a socket and a thread leaked per reconnect, a late
  bind on the old socket could put it back over the new one, and a session
  that died without a FIN stayed `online` in `/api/status` until a 900 s
  timeout. Sessions are now numbered, a newer one closes the older socket, a
  bind on an older one is refused, and a bound session that hears nothing for
  `xmpp_idle_s` is dropped. `connected_since` is the TCP connect time rather
  than the last resource change, so a reconnect can be told from a sound being
  played. Reported, measured and fixed by **pacifox** (#22).
- **New option `xmpp_idle_s`** (default 90, `0` disables). An idle rabbit
  writes a space every 8 s; a bound session silent for longer than this is
  gone. It existed only as an environment variable, which a Home Assistant
  user cannot reach.
- **A rabbit with no credentials can reach the warren at all.** The stream
  features advertised `violet-register` and nothing answered the query it
  invites, so a rabbit whose configuration had been reset — or that was never
  adopted by Violet — asked to register, got silence and hung up. The three
  exchanges are implemented, from OpenJabNab's `plugin_auth.cpp` (#39).
- **The resource store forgets.** It grew by one entry per `/api/led` call and
  never purged, tens of megabytes a day on an active warren. An `RT` is no
  longer sent over a live mic capture, and an unknown LED name is refused
  instead of lighting the belly. Reported by **pacifox** (#28, #31).

## 0.15.7

- **Your rabbit comes back on its own when the server restarts.** Until now a
  restart of this add-on — an update, a Home Assistant reboot, a crash — left
  the rabbit orange until someone unplugged it. Stock Violet bytecode reboots
  the rabbit when the server's socket closes, and it does: measured on
  hardware, it reboots and re-downloads its bytecode 13 seconds later, then
  dies before it even asks for `locate.jsp`. A soft reboot does not bring the
  2006 rt2501 radio back; a power cycle does. The bundled bytecode now takes
  the gentler branch Violet wrote and declined: reset to idle, base LED violet,
  wait 5 s plus a random 0-30 s, reconnect — the network stack is never torn
  down. Proven on hardware: drop at 19:41:12, operational again at 19:41:26,
  no reboot in between.
- **The mDNS resolver is back.** The bundled bytecode had been built without
  it (459 functions instead of 468), so a rabbit whose gateway drops its DNS
  queries could not resolve a `.local` server name. It can again.
- **One power cycle to pick this up**, since the rabbit only downloads its
  bytecode at boot.

  *Correction, 2026-10-22:* this said "it should be the last one". It is not,
  and the code never supported the claim. Three `reboot`s remain on the
  `locate.jsp` and code-9 paths (#23, finding 4), and a software reset leaves
  seven "already initialised" flags holding their previous values, four of
  which produce the same amber-until-unplugged on their own (#25). The flags
  are fixed in #30; the `reboot`s are not.

## 0.15.6

- **arm64/aarch64 declared (#7).** *Tested on real hardware 2026-10-22:*
  the image builds on a Pi, whisper.cpp compiles from source, and the server
  imports. The bundled `small` model takes ~51 s for 2 s of audio there, so a
  wake word on arm wants `tiny` (~6 s) or `base` (~12 s). The add-on no longer refuses
  to install on a Raspberry Pi. It builds whisper.cpp from source on the same
  musl base, so it *should* work — but it has not been built or run on real
  arm hardware, so treat it as untested until someone confirms.

- **Fixed: a fresh install had no bytecode at all** (#2). The server reads
  `/data/bootcode.hybrid`, but nothing ever put a file there — it was dropped in
  by hand on the dev machine, so every clean install logged `bootcode file not
  found` and answered `/vl/bc.jsp` with a 500. The rabbit then booted and sat
  there silently. The hybrid bytecode is now **bundled in the image** (checksum
  verified at build), and the server picks the first bytecode that exists:
  `BOOTCODE_FILE` → `/data/bootcode.hybrid` → the bundled copy → a local
  `firmware/bootcode_hybrid.bin` (not committed). A hand-built bytecode in `/data` still wins,
  and `python3 server.py` now works straight from a checkout.

## 0.15.5

- **Personality: no more autonomous nose blink.** The `personality` "sign of life"
  is now only the random LED colour dance or an ear wiggle — the occasional nose
  blink was removed by preference. (Dance ~75% / ear wiggle ~25%.)

## 0.15.4

- **Pick any voice — up to Siri/Alexa-natural.** New **`tts_entity`** option: when
  `tts_engine` is `piper`/`ha`, Nabi speaks through *any* Home Assistant TTS entity
  you name — `tts.piper` (local neural), `tts.home_assistant_cloud` (Nabu Casa),
  `tts.elevenlabs`, `tts.google_cloud`, `tts.azure`, `tts.openai`, or a self-hosted
  Wyoming voice. `tts_engine` now accepts `ha` as a clearer synonym of `piper`
  ("use the HA TTS entity"). README + DOCS gained a voice/TTS guide (local ↔ cloud
  trade-off table); the docs note `voice_pitch: 0` is the most natural setting.

## 0.15.3

- **Personality is now a real LED colour show.** When `personality` is
  `discret | normal | vif`, Nabi's autonomous "sign of life" is mostly a **random
  LED colour dance** — the 5 LEDs (belly included) light up one after another in a
  random order and random vivid colours, hold a beat, then fade out — so between
  shows the rabbit stays calm instead of sitting on a single colour. Ear wiggles
  and nose blinks still happen, less often. Previously personality only nudged the
  side LEDs and deliberately avoided the belly.

## 0.15.2

- **Docs refresh** — `DOCS.md` brought in line with the current options:
  `personality` is `off | discret | normal | vif` (was wrongly `subtle/auto/lively`);
  added `stt_model` (`tiny | base | small`, default `small`); removed the gone
  `voice_prompt` / `tts_entity` / `bootcode` references; the wake word is the
  built-in `nabi`. Passive listening ("hey Nabi") is now clearly marked **beta**.
- Clarified that **`personality: off` is not "asleep"** — a connected rabbit still
  breathes; only `/api/sleep` (and the companion's night mode) makes it dormant.
- Documented the Home Assistant packages **`proactive.yaml`** (Claude-driven
  companion: anti-repetition memory, optional silence, morning agenda+weather
  briefing, `nabaztag_notify`, night-mode that sleeps the rabbit) and
  **`rfid.yaml`**, plus a point-and-click **blueprint** to wire any house event
  to Nabi's voice.

No code changes — documentation only.
