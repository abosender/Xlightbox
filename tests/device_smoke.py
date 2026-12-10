"""Run only while connected to the real Xlightbox AP. Temporarily changes light;
restores its original state in finally. Python standard library only.
"""
import json
import socket
import struct
import time
import urllib.error
import urllib.parse
import urllib.request

BASE = "http://192.168.4.1"


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


opener = urllib.request.build_opener(urllib.request.ProxyHandler({}), NoRedirect())


def request(path, data=None):
    req = urllib.request.Request(BASE + path, data=None if data is None else urllib.parse.urlencode(data).encode())
    try:
        response = opener.open(req, timeout=6)
    except urllib.error.HTTPError as error:
        response = error
    with response:
        return response.status, response.headers, response.read()


def state():
    code, _, body = request("/api/state")
    assert code == 200, (code, body)
    return json.loads(body)


def post(color, brightness, on, save="1"):
    return request("/api/light", dict(color=color, brightness=brightness, on=on, save=save))


def main():
    initial = state()
    code, _, body = request("/api/v1/state")
    advanced_original = json.loads(body) if code == 200 else None
    if advanced_original and not advanced_original["saved"]:
        raise SystemExit("Save the current configuration before running this test; no changes made.")
    try:
        for probe in ("/generate_204", "/hotspot-detect.html", "/connecttest.txt", "/arbitrary-path"):
            code, headers, _ = request(probe)
            assert code == 302 and headers.get("Location") == BASE + "/", (probe, code)
        assert request("/")[0] == 200
        assert request("/api/missing")[0] == 404
        assert request("/api/light")[0] == 404
        print("PASS: portal redirects, page and API methods")

        # DNS wildcard resolves an arbitrary name to the AP address.
        query_id = 0x584C
        name = b"\x08anything\x07example\x03com\0"
        query = struct.pack("!HHHHHH", query_id, 0x0100, 1, 0, 0, 0) + name + struct.pack("!HH", 1, 1)
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as dns:
            dns.settimeout(4)
            dns.sendto(query, ("192.168.4.1", 53))
            answer, _ = dns.recvfrom(1024)
        ident, flags, _, answers, _, _ = struct.unpack("!HHHHHH", answer[:12])
        assert ident == query_id and flags & 0x8000 and flags & 0xF == 0 and answers > 0
        assert answer[-4:] == socket.inet_aton("192.168.4.1")
        print("PASS: wildcard DNS")

        for color, level, on in (("#FF0000", 25, "1"), ("#00FF00", 25, "1"), ("#0000FF", 25, "1"), ("#123456", 0, "0"), ("#FFFFFF", 100, "1")):
            code, _, body = post(color, level, on)
            data = json.loads(body)
            assert code == 200 and data["saved"] and data["storageOk"], data
            assert (data["color"], data["brightness"], data["on"]) == (color, level, on == "1")
            time.sleep(0.2)
        before = state()
        for data in ({"color": "bad", "brightness": 30, "on": "1"},
                     {"color": "#FFFFFF", "brightness": "-1", "on": "1"},
                     {"color": "#FFFFFF", "brightness": "101", "on": "1"},
                     {"color": "#FFFFFF", "brightness": "25x", "on": "1"},
                     {"color": "#FFFFFF", "brightness": "25", "on": "yes"},
                     {"color": "#FFFFFF", "brightness": "25", "on": "1", "save": "bad"},
                     {"brightness": 20}):
            assert request("/api/light", data)[0] == 400
            assert state() == before, "Invalid request modified state"
        print("PASS: state boundaries, immediate save, invalid input leaves state intact")

        assert post("#321654", 33, "1", save="0")[0] == 200
        time.sleep(2)
        data = state()
        assert data["saved"] and data["color"] == "#321654"
        print("PASS: deferred auto-save")
    finally:
        if advanced_original:
            payload = {key: advanced_original[key] for key in ("on", "brightness", "pixels", "effect")}
            payload["save"] = "now"
            req = urllib.request.Request(BASE + "/api/v1/state", data=json.dumps(payload).encode(),
                                         headers={"Content-Type": "application/json"})
            with opener.open(req, timeout=6) as response:
                code, body = response.status, response.read()
        else:
            code, _, body = post(initial["color"], initial["brightness"], "1" if initial["on"] else "0")
        assert code == 200 and json.loads(body)["saved"], "Could not restore original light state"
        print("Original light state restored")
    print("Still test cold boot, real LED colors, phone popup, BOOT reset and temperature manually.")


if __name__ == "__main__":
    main()
