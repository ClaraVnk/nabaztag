#!/usr/bin/env python3
"""The Terrier's tools/v1_warren.py, with the site's GET /vl/v1/snd added.

In production frame 13's sound is fetched from the site (terrier/ui.py,
v1_snd -> v1native.serve_sound); the Terrier's warren serves p3.jsp and
/vl/v1/fw but answers /vl/v1/snd 404, so a native v1 in the emulator never
got a sound from it (2026-12-20). This runs that same warren with its boot
handler extended by the site's route, calling the same function: no copy of
the Terrier's code.

    python3 v1_terrier_snd.py <Terrier checkout> [v1_warren.py arguments]
"""
import runpy
import sys

terrier = sys.argv.pop(1)
sys.path.insert(0, terrier)

from terrier import protocol  # noqa: E402

_make = protocol.make_boot_handler


def make_boot_handler(*a, **k):
    base = _make(*a, **k)

    class WithSnd(base):
        def do_GET(self):
            if self.path.startswith("/vl/v1/snd?"):
                from urllib.parse import parse_qs, urlsplit
                from terrier import v1native
                q = parse_qs(urlsplit(self.path).query, keep_blank_values=True)
                code, ctype, body = v1native.serve_sound(q)
                print(f"v1-warren: snd {self.path} -> {code}, {len(body)} B", flush=True)
                self.send_response(code)
                self.send_header("Content-Type", ctype)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
                return None
            return super().do_GET()
    return WithSnd


protocol.make_boot_handler = make_boot_handler
sys.argv[0] = terrier + "/tools/v1_warren.py"
runpy.run_path(sys.argv[0], run_name="__main__")
