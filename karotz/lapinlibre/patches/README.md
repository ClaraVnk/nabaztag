# Terrier OS's patches to LapinLibre

Applied by `Containerfile` on the fork's commit (`LL_COMMIT`) before the
build, in name order, as one commit "Terrier OS patches" (a fixed date, so
the commit and `git describe` are the same from one build to the next).
`test-patches.sh` checks that they still apply to `LL_COMMIT` and that the
Python they touch compiles. Nothing here is sent upstream by the build:
Clara decides what is reported to LapinLibre.

| patch | what, and why |
|---|---|
| 0001 | inetd takes 600 web connections a minute, not 60: past the count BusyBox inetd stops httpd for ten minutes, and the Terrier client on the rabbit opens one connection per LED or ear order (`test-inetd-rate.sh`, 2026-11-24). |
| 0003 | the install removes `/usr/etc/inetd.conf` as it does `inittab`, so the new one (0001) is copied at the next boot; `linuxrc` copies these files only when missing. |
| 0002 | `LL_BUILD_VERSION` names the release (Terrier OS 1.0.0, `../VERSION`); the LapinLibre commit stays in `/karotz/etc/lapinlibre-base`. |
| 0004 | the web API answers the rabbit itself only (127.0.0.1) when the install drew the password (the client's, run on the rabbit): nothing on the network reaches it; a password the owner chose keeps it open to the local network, with the login (Clara, 2026-11-24, "fermé par défaut"). The setup network keeps its own rules (hotspot.sh). `test-web-local.sh`. |
| 0005 | PMF as wpa_supplicant's global default (`pmf=1`, `sae_check_mfp=1`) instead of `ieee80211w=1` in the network block, in `applysettings.sh` and the setup network's `take()`: on a kernel whose Wi-Fi driver cannot do BIP the rabbit then joins in WPA2 without PMF, where the per-network value made it loop cyan/red (nabaztag #301, 2026-12-03). The kernel side is `../../kernel/rt73usb-mfp.patch`. |
| 0006 | `hotspot.sh press` opens `/dev/rabbit_button` once and reads it with ash's `read -n 1 -t 60`, which waits in `poll()`: the driver's `read()` never blocks, so `dd` in a loop spun (56 s of CPU in 322 s on a head that gave nothing), and a 30 ms `usleep` between tries still took 42%. 0% on a Karotz, three taps still counted (nabaztag #302, 2026-12-03). |
| 0007 | an empty `WEB_PASSWORD` keeps the rabbit's password, as every other empty setting; `none` removes it (refused with the Terrier client, which needs one). An update empties every setting (`../make-ota.py`), and the empty value removed the hash and `web_local_only`: after each update from the page the web API answered the whole local network without a login (Terrier OS review, 2026-12-20). `test-keep-web-password.sh`; without the patch it fails ("the password's hash is gone"). |
| 0008 | the web API takes a request only when its Host is an address, the rabbit's name, that name under `.local` or `localhost` (or absent): a page on another site could point its own name at the rabbit (DNS rebinding), and the browser's Host and Origin then matched, so `same_origin` passed. The setup network answers every name on purpose and keeps its own rules (Terrier OS review, 2026-12-20). `test-web-host.sh`. |
| 0009 | Wi-Fi networks are joined in RSN (WPA2/WPA3) only, not WPA1/TKIP, in `applysettings.sh` and the setup network's `take()` (Terrier OS review, 2026-12-20). |
| 0010 | mpd's admin password (multimedia-daemon's, every right) is the rabbit's own, drawn at the first start into `/usr/etc/conf/mpd_admin_password` (0600) and read by the daemon; it was the public `karotz_admin`, and with `MPD_PASSWORD` mpd listens on the network. Both passwords are escaped for `sed`: an `&` in `MPD_PASSWORD` became the matched text (Terrier OS review, 2026-12-20). `test-mpd-password.sh`. |
| 0011 | the install copies mtd1 aside before writing the kernel; when the read-back differs twice it puts the copy back and stops, instead of carrying on: the bootloader runs whatever mtd1 holds, with no checksum and no fallback (`../../kernel/FLASH-PLAN.md`). A copy that cannot be read stops the install before anything is erased (Terrier OS review, 2026-12-20). `test-mtd1-restore.sh`. |
