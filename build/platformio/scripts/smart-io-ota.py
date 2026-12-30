"""Private keys of a Smart IO board and firmware updates over HTTPS."""
import argparse
import getpass
import hashlib
import hmac
import http.client
import json
import os
from pathlib import Path
import secrets
import ssl
import subprocess
import sys
import tempfile

HOST = "smart-io.local"


def save(path, text):
    if path.exists() and path.read_text() == text:
        return
    with tempfile.NamedTemporaryFile(mode="w", dir=path.parent, delete=False) as out:
        out.write(text)
    os.replace(out.name, path)


def prepare(keys):
    keys.mkdir(mode=0o700, parents=True, exist_ok=True)
    header = keys / "ota_config.h"
    identity = keys / "identity.json"
    if not identity.exists():
        if header.exists():
            raise SystemExit(f"Missing {identity}. Restore the backup of {keys} before rebuilding.")
        with tempfile.TemporaryDirectory(dir=keys) as tmp:
            key, cert = Path(tmp)/"key.pem", Path(tmp)/"cert.pem"
            subprocess.run(["openssl", "req", "-new", "-x509", "-nodes", "-sha256",
                            "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1",
                            "-days", "3650", "-subj", "/CN=" + HOST,
                            "-keyout", str(key), "-out", str(cert)], check=True)
            data = dict(key=key.read_text(), cert=cert.read_text(), token=secrets.token_hex(32),
                        ap="SmartIO-" + secrets.token_hex(3), password=secrets.token_hex(10))
            save(identity, json.dumps(data))
    data = json.loads(identity.read_text())
    wifi = keys / "wifi.json"
    if wifi.exists():
        data.update(json.loads(wifi.read_text()))
    else:
        data.update(ssid="", wifi_password="")
    # Escape UTF-8 bytes, including any quotes, backslashes or non-ASCII SSIDs.
    def literal(text):
        return '"' + ''.join('\\%03o' % b for b in text.encode("utf-8")) + '"'
    names = ("key", "cert", "token", "ap", "password", "ssid", "wifi_password")
    save(header, "".join(
        f"static const char {name}[] = {literal(data[name])};\n" for name in names))
    return data


def request(data, host, image=None):
    # Pin our local leaf certificate even when using the fallback AP address.
    # No HTTP headers or firmware are sent until the TLS peer is verified.
    expected = ssl.PEM_cert_to_DER_cert(data["cert"])
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    ctx.check_hostname = False
    ctx.verify_mode = ssl.CERT_NONE
    conn = http.client.HTTPSConnection(host, context=ctx, timeout=10)
    try:
        conn.connect()
        if not hmac.compare_digest(conn.sock.getpeercert(binary_form=True), expected):
            raise SystemExit("Wrong board certificate. Check the host and the backup of the keys.")
        conn.sock.settimeout(120)
        headers = {"X-SmartIO-Token": data["token"], "Connection": "close"}
        if image is None:
            conn.request("GET", "/status", headers=headers)
        else:
            if not image.startswith(b"\xe9") or len(image) > 0x640000 or data["token"].encode() not in image:
                raise SystemExit("Expected firmware.bin built with the keys of this board.")
            headers["X-SHA256"] = hashlib.sha256(image).hexdigest()
            conn.request("POST", "/update", body=image, headers=headers)
        response = conn.getresponse()
        message = response.read(256).decode("ascii", "replace")
        if response.status != 200 or (image is not None and message != "OK"):
            raise SystemExit(f"Smart IO HTTP {response.status} {message}")
        return message
    finally:
        conn.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--keys", type=Path, required=True, help="folder with the keys and the Wi-Fi network")
    parser.add_argument("command", choices=["prepare", "wifi", "ap", "status", "upload"])
    parser.add_argument("image", nargs="?", type=Path)
    parser.add_argument("--host", default=HOST)
    args = parser.parse_args()
    data = prepare(args.keys)
    if args.command == "wifi":
        ssid = input("2.4 GHz Wi-Fi SSID: ")
        password = getpass.getpass("Wi-Fi password: ")
        if not 1 <= len(ssid.encode()) <= 32 or not 8 <= len(password.encode()) <= 63:
            raise SystemExit("Expected 1..32 SSID bytes and 8..63 password bytes.")
        save(args.keys / "wifi.json", json.dumps(dict(ssid=ssid, wifi_password=password)))
        prepare(args.keys)
        print("Saved the build default. A profile saved or cleared on the module takes precedence.")
    elif args.command == "ap":
        print("Fallback Wi-Fi:", data["ap"], "Password:", data["password"])
    elif args.command == "prepare":
        if not data["ssid"]:
            print("No build-time Wi-Fi default. Set one with make smart-io-wifi or use the fallback AP.")
    else:
        if args.command == "upload" and not args.image:
            parser.error("upload requires firmware.bin")
        image = args.image.read_bytes() if args.command == "upload" else None
        try:
            print("Smart IO", args.host, request(data, args.host, image))
        except (OSError, http.client.HTTPException) as error:
            sys.exit(f"OTA failed ({error}). Start OTA mode and check smart-io.local or SMART_IO_HOST.")


if __name__ == "__main__":
    main()
