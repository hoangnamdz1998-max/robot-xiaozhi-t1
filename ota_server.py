import http.server
import json
import os
import socket
import urllib.request

PORT = 8088
BIN_PATH = os.path.join(os.path.dirname(os.path.abspath(__file__)), "xiaozhi-esp32", "build", "xiaozhi.bin")
TARGET_VERSION = "1.6.9"
PUSH_OTA = True
UPSTREAM_OTA = "https://api.tenclass.net/xiaozhi/ota/"


def get_lan_ip() -> str:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("8.8.8.8", 80))
        return s.getsockname()[0]
    except Exception:
        return "127.0.0.1"
    finally:
        s.close()


class OtaHandler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path.startswith("/xiaozhi.bin"):
            if not os.path.exists(BIN_PATH):
                self.send_error(404, "xiaozhi.bin not found")
                return
            size = os.path.getsize(BIN_PATH)
            print(f"[OTA] Sending {BIN_PATH} ({size} bytes) to {self.client_address[0]}...")
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Content-Length", str(size))
            self.end_headers()
            with open(BIN_PATH, "rb") as f:
                while True:
                    chunk = f.read(16384)
                    if not chunk:
                        break
                    self.wfile.write(chunk)
            print(f"[OTA] Finished sending xiaozhi.bin to {self.client_address[0]}! Wait for robot reboot...")
            return

        if self.path.startswith("/ota"):
            payload = {
                "version": TARGET_VERSION,
                "url": f"http://{LAN_IP}:{PORT}/xiaozhi.bin",
                "notes": "Chon bai hat ngau nhien + Web OTA kiem tra & chon phien ban",
                "firmware": {
                    "version": TARGET_VERSION,
                    "url": f"http://{LAN_IP}:{PORT}/xiaozhi.bin",
                    "force": 1,
                },
            }
            body = json.dumps(payload).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return

        self.send_error(404, "Not found")

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        req_body = self.rfile.read(length) if length > 0 else b""
        ua = self.headers.get("User-Agent", "")
        cur_ver = ""
        if "/" in ua:
            cur_ver = ua.rsplit("/", 1)[-1].strip()
        try:
            j = json.loads(req_body.decode("utf-8", "ignore"))
            cur_ver = j.get("application", {}).get("version", cur_ver)
        except Exception:
            pass

        print(f"[OTA] POST {self.path} from {self.client_address[0]} (current_version={cur_ver or 'unknown'})")

        resp_obj = {}
        try:
            fwd_headers = {"Content-Type": "application/json"}
            for h in ("Activation-Version", "Device-Id", "Client-Id", "User-Agent", "Accept-Language"):
                if self.headers.get(h):
                    fwd_headers[h] = self.headers.get(h)
            req = urllib.request.Request(UPSTREAM_OTA, data=req_body or None, headers=fwd_headers, method="POST")
            with urllib.request.urlopen(req, timeout=10) as r:
                resp_obj = json.loads(r.read().decode("utf-8", "ignore"))
        except Exception as e:
            print(f"[OTA] Upstream forward note: {e}")

        if PUSH_OTA and cur_ver != TARGET_VERSION:
            resp_obj["firmware"] = {
                "version": TARGET_VERSION,
                "url": f"http://{LAN_IP}:{PORT}/xiaozhi.bin",
                "force": 1,
            }
            print(f"[OTA] -> Instructing robot to upgrade {cur_ver} -> {TARGET_VERSION}")
        else:
            resp_obj["firmware"] = {"version": cur_ver or TARGET_VERSION, "url": ""}
            print(f"[OTA] -> Robot connected on version {cur_ver or 'unknown'} (no OTA push).")

        out = json.dumps(resp_obj).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(out)))
        self.end_headers()
        self.wfile.write(out)


if __name__ == "__main__":
    LAN_IP = get_lan_ip()
    if not os.path.exists(BIN_PATH):
        print(f"ERROR: Missing firmware binary at {BIN_PATH}")
        raise SystemExit(1)
    print("=" * 64)
    print(f"Robot Xiaozhi T1 LAN OTA Server (target v{TARGET_VERSION})")
    print(f"Firmware: {BIN_PATH} ({os.path.getsize(BIN_PATH)} bytes)")
    print(f"Paste this URL into 192.168.4.1 -> tab Nang cao -> OTA URL:")
    print(f"  http://{LAN_IP}:{PORT}/ota")
    print("=" * 64)
    http.server.ThreadingHTTPServer(("0.0.0.0", PORT), OtaHandler).serve_forever()
