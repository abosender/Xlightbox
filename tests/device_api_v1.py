"""Real-device HTTP tests. Connect computer Wi-Fi to Xlightbox first.
Temporarily changes all LEDs and effects, writes NVS, then restores the original
saved configuration. Does not test physical PWM or power cycling automatically.
"""
import argparse
import json
import time
import urllib.error
import urllib.request

parser = argparse.ArgumentParser()
parser.add_argument("--base-url", default="http://192.168.4.1")
args = parser.parse_args()
BASE = args.base_url.rstrip("/")
KEYS = ("on", "brightness", "pixels", "effect")


class NoRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


opener = urllib.request.build_opener(urllib.request.ProxyHandler({}), NoRedirect())


def request(method, path, body=None, raw=None, content_type="application/json"):
    data = raw if raw is not None else (json.dumps(body).encode() if body is not None else None)
    req = urllib.request.Request(BASE + path, data=data, method=method)
    if data is not None:
        req.add_header("Content-Type", content_type)
    try:
        response = opener.open(req, timeout=6)
    except urllib.error.HTTPError as error:
        response = error
    with response:
        return response.status, response.headers, json.loads(response.read())


def get():
    code, _, state = request("GET", "/api/v1/state")
    assert code == 200, (code, state)
    return state


def post(body):
    code, _, state = request("POST", "/api/v1/state", body)
    assert code == 200, (code, state)
    return state


def config(state):
    return {key: state[key] for key in KEYS}


def main():
    original = get()
    if not original["saved"] or not original["storageOk"]:
        raise SystemExit("Original state is unsaved/unhealthy. Save it or resolve storage first; no changes made.")
    try:
        code, _, info = request("GET", "/api/v1/info")
        assert code == 200 and info["apiVersion"] == 1 and info["ledCount"] == 8
        assert "breathe" in info["effects"]
        print("PASS: device capabilities")

        state = post({"color": "#FFFFFF", "brightness": 25, "on": True, "effect": {"type": "static"}, "save": "now"})
        assert state["saved"] and all(p["color"] == "#FFFFFF" for p in state["pixels"])
        payload = {"pixels": [{"index": 0, "color": "#FF0000"}, {"index": 7, "color": "#0000FF"}], "save": "none"}
        state = post(payload)
        revision = state["revision"]
        assert state["pixels"][0]["color"] == "#FF0000" and state["pixels"][7]["color"] == "#0000FF"
        assert state["pixels"][1]["color"] == "#FFFFFF" and not state["saved"] and state["savePolicy"] == "none"
        time.sleep(1.5)
        assert not get()["saved"], "Preview unexpectedly persisted"
        assert post(payload)["revision"] == revision, "Identical update is not idempotent"
        print("PASS: individual colors, untouched pixels, volatile preview and idempotence")

        state = post({"effect": {"type": "breathe", "periodMs": 1000, "minPercent": 0, "maxPercent": 80}, "save": "now"})
        assert state["saved"] and state["effect"]["type"] == "breathe"
        assert state["pixels"][0]["color"] == "#FF0000"
        time.sleep(2.2)
        assert get()["revision"] == state["revision"], "Animation changed configuration revision"
        off = post({"on": False, "save": "none"})
        assert not off["on"] and off["effect"]["type"] == "breathe"
        post({"on": True, "save": "none"})
        print("PASS: breathing configuration, on/off preservation and responsive state endpoint")

        before = get()
        for body in ({"pixels": [{"index": 8, "color": "#FFFFFF"}]},
                     {"pixels": [{"index": 0, "color": "#FFFFFF"}, {"index": 0, "color": "#000000"}]},
                     {"brightness": 10, "pixels": [{"index": 2, "color": "#FFFFFF"}, {"index": 3, "color": "bad"}]},
                     {"effect": {"type": "breathe", "periodMs": 499}},
                     {"effect": {"type": "breathe", "minPercent": 90, "maxPercent": 20}},
                     {"color": "#FFFFFF", "pixels": [{"index": 0, "color": "#000000"}]},
                     {"brightness": True}, {"on": 1}, {"save": True}, {"unknown": 0}):
            code, _, error = request("POST", "/api/v1/state", body)
            assert code == 400 and error["applied"] is False, error
            assert get() == before, "Rejected request changed state"
        for raw, kind, expected in ((b'{', 'application/json', 400),
                                    (b'{"on":true}garbage', 'application/json', 400),
                                    (b'{}', 'text/plain', 415),
                                    (b' ' * 2049, 'application/json', 413)):
            code, _, _ = request("POST", "/api/v1/state", raw=raw, content_type=kind)
            assert code == expected, (code, expected)
            assert get() == before
        code, headers, _ = request("PUT", "/api/v1/state", {})
        assert code == 405 and headers["Allow"] == "GET, POST"
        assert request("GET", "/api/v1/unknown")[0] == 404
        print("PASS: atomic rejection, malformed JSON, media type, size, method and route errors")

        post({"effect": {"type": "static"}, "brightness": 31, "save": "auto"})
        time.sleep(1.5)
        assert get()["saved"]
        post({"brightness": 32, "save": "none"})
        code, _, state = request("POST", "/api/v1/save", {})
        assert code == 200 and state["saved"] and state["savePolicy"] == "auto"
        print("PASS: auto-save, explicit save and stopping breath")
    finally:
        restored = post(dict(config(original), save="now"))
        assert config(restored) == config(original) and restored["saved"]
        print("Original complete saved state restored (effect phase restarts)")


if __name__ == "__main__":
    main()
