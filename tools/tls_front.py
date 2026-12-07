#!/usr/bin/env python3
"""TLS front for the simulator: plays the Tidbyt's HTTPS server (its own EC P-256 key, self-signed) in front of the
sim's --secure-port, so hooks, connect.py and tb.py can be tested end to end with real TLS and curl's
--pinnedpubkey. Dev/test only: runs in the foreground of a session, installs nothing, keeps nothing running.

  python3 tools/tls_front.py --listen 127.0.0.1:8443 --to 127.0.0.1:8065 --keys DIR
    → prints "tls front ready https://127.0.0.1:8443 pin <base64>" (the pin to give the sim: --tls-pin)

Bytes are piped both ways unchanged; a client hang-up closes the sim side too (so a parked prompt clears, like on the
device). Each handshake's time is logged (a Mac, not an ESP32: see docs for device estimates).
"""
import argparse
import importlib.util
import logging
import socket
import ssl
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
log = logging.getLogger("tls-front")


def _connect_module():
    spec = importlib.util.spec_from_file_location("tidbyt_connect", ROOT / "web" / "connect.py")
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def make_keys(d: Path) -> tuple[Path, Path]:
    """An EC P-256 key + self-signed certificate (like the device's), made once per directory."""
    d.mkdir(parents=True, exist_ok=True)
    key, crt = d / "key.pem", d / "cert.pem"
    if not (key.exists() and crt.exists()):
        t0 = time.time()
        subprocess.run(["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes",
                        "-keyout", str(key), "-out", str(crt), "-days", "3650", "-subj", "/CN=claude-tidbyt-sim"],
                       check=True, capture_output=True)
        key.chmod(0o600)
        log.info("made a P-256 key + self-signed certificate in %s (%.0f ms)", d, (time.time() - t0) * 1000)
    return key, crt


def cert_pin(crt: Path) -> str:
    return _connect_module().spki_pin(ssl.PEM_cert_to_DER_cert(crt.read_text()))


def pipe(a: socket.socket, b: socket.socket) -> None:
    try:
        while True:
            d = a.recv(65536)
            if not d:
                break
            b.sendall(d)
    except OSError:
        pass
    finally:
        for s in (a, b):  # either side gone → both gone (hang-up reaches the sim)
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass


def serve(listen: tuple[str, int], to: tuple[str, int], key: Path, crt: Path, ready=print) -> None:
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_2
    ctx.maximum_version = ssl.TLSVersion.TLSv1_2  # the device's mbedTLS build speaks TLS 1.2 (1.3 is off)
    ctx.load_cert_chain(str(crt), str(key))
    srv = socket.create_server(listen, reuse_port=False)
    srv.listen(64)
    stats = {"ok": 0, "fail": 0}
    ready(f"tls front ready https://{listen[0]}:{srv.getsockname()[1]} pin {cert_pin(crt)}")
    sys.stdout.flush()

    def handle(raw: socket.socket, peer) -> None:
        t0 = time.perf_counter()
        try:
            raw.settimeout(10)
            tls = ctx.wrap_socket(raw, server_side=True)
            tls.settimeout(None)
        except (ssl.SSLError, OSError) as e:
            stats["fail"] += 1
            log.warning("handshake from %s failed: %s", peer, e)
            raw.close()
            return
        stats["ok"] += 1
        log.info("handshake from %s:%s ok in %.1f ms (%s, %s) [%d ok, %d failed]", peer[0], peer[1],
                 (time.perf_counter() - t0) * 1000, tls.version(), tls.cipher()[0], stats["ok"], stats["fail"])
        try:
            up = socket.create_connection(to, timeout=5)
            up.settimeout(None)
        except OSError as e:
            log.error("sim at %s:%s unreachable: %s", *to, e)
            tls.close()
            return
        t = threading.Thread(target=pipe, args=(up, tls), daemon=True)
        t.start()
        pipe(tls, up)
        t.join(timeout=2)
        tls.close()
        up.close()

    while True:
        c, peer = srv.accept()
        threading.Thread(target=handle, args=(c, peer), daemon=True).start()


def hostport(s: str) -> tuple[str, int]:
    h, _, p = s.rpartition(":")
    return h or "127.0.0.1", int(p)


def main() -> None:
    logging.basicConfig(level=logging.INFO, format="%(asctime)s [tls-front] %(levelname)s %(message)s", stream=sys.stderr)
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--listen", default="127.0.0.1:8443")
    p.add_argument("--to", required=True, help="the sim's --secure-port, host:port")
    p.add_argument("--keys", default=str(ROOT / "logs" / "tls-front"), help="where the key + certificate live")
    p.add_argument("--print-pin", action="store_true", help="make the key if needed, print its pin, exit")
    a = p.parse_args()
    key, crt = make_keys(Path(a.keys))
    if a.print_pin:
        print(cert_pin(crt))
        return
    try:
        serve(hostport(a.listen), hostport(a.to), key, crt)
    except KeyboardInterrupt:
        log.info("stopped")


if __name__ == "__main__":
    main()
