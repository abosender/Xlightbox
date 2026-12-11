#!/usr/bin/env python3
"""Xlightbox sound-sync calibration / verification.

Proves (or disproves) that the audio a human hears and the LED levels the board
renders line up. Three hardware modes plus a hardware-free self-test:

  pulse     Timing calibration without audio. Sends an alternating level
            pattern, films the ring, detects the rising/falling edges and
            compares them with the expected schedule
            (t_send + rtt/2 + startDelayMs + index*frameMs).
  envelope  Fidelity check. Ports the app's music envelope from
            SpeechAudio.buildMusicEnvelope (peak per frame, 5..95 percentile
            range, attack 12 ms / release, 3-frame dark tail, 400-frame cap,
            frameMs promotion, 2..98 percentile stretch), POSTs it, films the
            ring and reports Pearson r / best lag / RMSE plus a CSV + PNG.
  av        Audio vs light offset. Films and records the mic at the same time,
            cross-correlates the mic RMS envelope with the LED brightness and
            reports the offset in ms (positive = light late).

Transport: direct HTTP (host joined the "Xlightbox" AP) or through a phone with
`adb -s <serial> shell curl ...` (coarse timing, results marked approximate).

Dependencies: python3, numpy, opencv-python. arecord (alsa-utils) for `av`.
Board API: http://192.168.4.1 (firmware >= 2.2.2).

Examples
  python3 tools/sound_sync_calib.py --selftest
  python3 tools/sound_sync_calib.py pulse --adb 3be7a082
  python3 tools/sound_sync_calib.py pulse --base-url http://192.168.4.1 --roi 240,180,160,120
  python3 tools/sound_sync_calib.py envelope --adb 3be7a082 --wav out.wav --out dist/calib
  python3 tools/sound_sync_calib.py av --adb 3be7a082 --tap-music --duration 6
"""

from __future__ import annotations

import argparse
import csv
import json
import math
import os
import re
import signal
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.request
import wave
from dataclasses import dataclass
from typing import Dict, List, Optional, Sequence, Tuple

import numpy as np

try:  # camera is only needed by the hardware modes
    import cv2
except Exception:  # pragma: no cover - import guard for --selftest only boxes
    cv2 = None

DEFAULT_BASE_URL = "http://192.168.4.1"
DEFAULT_ADB_SERIAL = "3be7a082"
BOARD_PATH_STATE = "/api/v1/state"
BOARD_PATH_INFO = "/api/v1/info"

APP_PACKAGE = "com.xlightbox.control"
APP_TEST_WAV = ("/home/abo/Music/led/XlightboxApp/app/src/main/assets/music/test_song.wav")

EXIT_OK = 0
EXIT_SIGNAL = 2
EXIT_ANALYSIS = 3
EXIT_TRANSPORT = 4


# --------------------------------------------------------------------------
# errors
# --------------------------------------------------------------------------


class ToolError(RuntimeError):
    """Analysis-level failure (bad input, unusable recording)."""

    exit_code = EXIT_ANALYSIS


class SignalError(ToolError):
    """The camera/mic carried no usable signal (nothing to measure)."""

    exit_code = EXIT_SIGNAL


class BoardError(ToolError):
    """The board could not be reached or rejected the request."""

    exit_code = EXIT_TRANSPORT


def _retry_hint(args: argparse.Namespace) -> str:
    """Exact commands to retry, both transports, same mode."""
    mode = args.mode or "pulse"
    out = args.out or "dist/calib"
    wav = args.wav or APP_TEST_WAV
    base = [
        "  direct (host joined the Xlightbox AP):",
        "    python3 tools/sound_sync_calib.py {} --base-url {}".format(mode, DEFAULT_BASE_URL),
        "  through the phone (coarse timing):",
        "    python3 tools/sound_sync_calib.py {} --adb {}".format(
            mode, args.adb or DEFAULT_ADB_SERIAL
        ),
    ]
    if args.roi is None:
        base.append("  pin the LED area once you can see the ring:")
        base.append(
            "    python3 tools/sound_sync_calib.py {} --adb {} --roi 240,180,160,120".format(
                mode, args.adb or DEFAULT_ADB_SERIAL
            )
        )
    if mode == "envelope":
        base.append("  output dir: {}".format(out))
        base.append("  wav: {}".format(wav))
    return "\n".join(base)


# --------------------------------------------------------------------------
# small helpers
# --------------------------------------------------------------------------


def clamp(v: float, lo: float, hi: float) -> float:
    return max(lo, min(hi, v))


def round_half_up(x: float) -> int:
    """Java Math.round() for the positive values the envelope code uses."""
    return int(math.floor(x + 0.5))


def jnum(v):
    """numpy scalar -> plain python for json.dumps."""
    if isinstance(v, (np.floating, float)):
        f = float(v)
        if not math.isfinite(f):
            return None
        return round(f, 4)
    if isinstance(v, (np.integer, int)):
        return int(v)
    if isinstance(v, (list, tuple)):
        return [jnum(x) for x in v]
    if isinstance(v, dict):
        return {k: jnum(x) for k, x in v.items()}
    return v


def pearson(a: Sequence[float], b: Sequence[float]) -> float:
    a = np.asarray(a, dtype=float)
    b = np.asarray(b, dtype=float)
    if a.size < 2 or b.size != a.size:
        return 0.0
    a = a - a.mean()
    b = b - b.mean()
    den = math.sqrt(float((a * a).sum()) * float((b * b).sum()))
    if den < 1e-12:
        return 0.0
    return float((a * b).sum() / den)


def smooth_series(y: Sequence[float], width: int = 3) -> np.ndarray:
    y = np.asarray(y, dtype=float)
    if width <= 1 or y.size < width:
        return y.copy()
    pad = width // 2
    yp = np.pad(y, pad, mode="edge")
    kernel = np.ones(width, dtype=float) / width
    return np.convolve(yp, kernel, mode="valid")


def pct(sorted_values: np.ndarray, p: float) -> float:
    """Nearest-rank percentile matching SpeechAudio.percentile()."""
    n = len(sorted_values)
    if n == 0:
        return 0.0
    idx = int(round_half_up(p / 100.0 * (n - 1)))
    return float(sorted_values[max(0, min(n - 1, idx))])


# --------------------------------------------------------------------------
# board transport
# --------------------------------------------------------------------------


@dataclass
class BoardReply:
    json: dict
    t_before: float
    t_after: float
    rtt_ms: float
    t_mid: float


class Board:
    """POST/GET /api/v1/state either directly or through `adb shell curl`."""

    def __init__(
        self,
        base_url: Optional[str] = None,
        adb_serial: Optional[str] = None,
        timeout: float = 4.0,
        verbose: bool = False,
    ):
        if adb_serial:
            self.kind = "adb"
            self.serial = adb_serial
            self.base_url = base_url or DEFAULT_BASE_URL
        else:
            self.kind = "http"
            self.serial = None
            self.base_url = (base_url or DEFAULT_BASE_URL).rstrip("/")
        self.timeout = timeout
        self.verbose = verbose
        self.info: dict = {}
        if self.kind == "adb":
            self._check_adb()

    # -- discovery ------------------------------------------------------

    def _check_adb(self) -> None:
        try:
            out = subprocess.run(
                ["adb", "-s", self.serial, "get-state"],
                capture_output=True,
                timeout=15,
            )
        except FileNotFoundError:
            raise BoardError(
                "adb not found. Install platform-tools, or use --base-url once the "
                "host is on the Xlightbox AP."
            )
        except subprocess.TimeoutExpired:
            raise BoardError("adb get-state timed out for {}".format(self.serial))
        state = out.stdout.decode("utf-8", "replace").strip()
        if state != "device":
            listing = subprocess.run(["adb", "devices"], capture_output=True, timeout=15)
            raise BoardError(
                "phone {} is not ready (state={!r}).\n{}".format(
                    self.serial, state, listing.stdout.decode("utf-8", "replace").strip()
                )
            )

    # -- request --------------------------------------------------------

    def request(self, method: str, path: str, body: Optional[dict] = None) -> BoardReply:
        payload = None
        if body is not None:
            payload = json.dumps(body, separators=(",", ":")).encode("utf-8")
            if len(payload) > 2048:
                raise ToolError(
                    "request body is {} bytes; the board caps state requests at 2048 "
                    "(fewer levels or smaller numbers)".format(len(payload))
                )
        if self.kind == "http":
            reply = self._request_http(method, path, payload)
        else:
            reply = self._request_adb(method, path, payload)
        return reply

    def _request_http(self, method: str, path: str, payload: Optional[bytes]) -> BoardReply:
        url = self.base_url + path
        headers = {"Content-Type": "application/json"} if payload else {}
        req = urllib.request.Request(url, data=payload, method=method, headers=headers)
        t_before = time.perf_counter()
        try:
            with urllib.request.urlopen(req, timeout=self.timeout) as resp:
                raw = resp.read()
        except urllib.error.HTTPError as exc:
            detail = exc.read().decode("utf-8", "replace")
            raise BoardError(
                "board rejected {} {} (HTTP {}): {}".format(method, path, exc.code, detail[:300])
            )
        except (urllib.error.URLError, OSError) as exc:
            reason = getattr(exc, "reason", exc)
            raise BoardError(
                "cannot reach {} ({}). Is the host on the Xlightbox AP "
                "(SSID Xlightbox, password 12345678)?".format(url, reason)
            )
        t_after = time.perf_counter()
        return self._parse(raw, t_before, t_after, url)

    def _request_adb(self, method: str, path: str, payload: Optional[bytes]) -> BoardReply:
        url = self.base_url + path
        parts = ["curl", "-sS", "-m", str(max(1, int(round(self.timeout))))]
        if method != "GET":
            parts += [
                "-X",
                method,
                "-H",
                "'Content-Type: application/json'",
                "--data-binary",
                "@-",
            ]
        parts.append("'{}'".format(url))
        remote = " ".join(parts)
        cmd = ["adb", "-s", self.serial, "shell", remote]
        if self.verbose:
            print("$ " + " ".join(cmd), file=sys.stderr)
        t_before = time.perf_counter()
        try:
            proc = subprocess.run(
                cmd,
                input=payload or b"",
                capture_output=True,
                timeout=self.timeout + 12,
            )
        except subprocess.TimeoutExpired:
            raise BoardError(
                "adb shell curl timed out after {:.0f}s; the phone may be off the "
                "Xlightbox AP".format(self.timeout)
            )
        t_after = time.perf_counter()
        out = proc.stdout.decode("utf-8", "replace")
        if proc.returncode != 0 or not out.strip():
            err = proc.stderr.decode("utf-8", "replace").strip()
            raise BoardError(
                "adb shell curl failed (exit {}): {}\nThe phone must be on the "
                "Xlightbox AP for 192.168.4.1 to answer.".format(proc.returncode, err[:300])
            )
        return self._parse(out.encode("utf-8"), t_before, t_after, url)

    def _parse(self, raw: bytes, t_before: float, t_after: float, url: str) -> BoardReply:
        text = raw.decode("utf-8", "replace")
        start = text.find("{")
        end = text.rfind("}")
        if start < 0 or end <= start:
            raise BoardError("board returned non-JSON from {}: {!r}".format(url, text[:200]))
        try:
            data = json.loads(text[start : end + 1])
        except json.JSONDecodeError as exc:
            raise BoardError("board returned invalid JSON from {}: {}".format(url, exc))
        return BoardReply(
            json=data,
            t_before=t_before,
            t_after=t_after,
            rtt_ms=(t_after - t_before) * 1000.0,
            t_mid=0.5 * (t_before + t_after),
        )

    # -- helpers --------------------------------------------------------

    def probe(self) -> dict:
        reply = self.request("GET", BOARD_PATH_INFO)
        self.info = reply.json
        return self.info

    def post_sound(
        self,
        levels: Sequence[int],
        frame_ms: int,
        start_delay_ms: int,
        brightness: int,
        color: Optional[str] = None,
        min_percent: int = 0,
        max_percent: int = 100,
    ) -> BoardReply:
        effect = {
            "type": "sound",
            "frameMs": int(frame_ms),
            "levels": [int(x) for x in levels],
            "minPercent": int(min_percent),
            "maxPercent": int(max_percent),
            "startDelayMs": int(start_delay_ms),
        }
        body = {"on": True, "brightness": int(brightness), "effect": effect, "save": "none"}
        if color:
            body["color"] = color
        return self.request("POST", BOARD_PATH_STATE, body)

    def post_static(self, brightness: int, color: str = "#FFFFFF") -> BoardReply:
        body = {
            "on": True,
            "brightness": int(brightness),
            "color": color,
            "effect": {"type": "static"},
            "save": "none",
        }
        return self.request("POST", BOARD_PATH_STATE, body)


# --------------------------------------------------------------------------
# camera
# --------------------------------------------------------------------------


@dataclass
class CameraRig:
    index: int = 0
    fps: float = 60.0
    width: int = 640
    height: int = 480
    exposure: Optional[float] = None
    verbose: bool = False
    cap: object = None
    actual_fps: float = 0.0
    actual_size: Tuple[int, int] = (0, 0)
    exposure_locked: bool = False

    def open(self) -> None:
        if cv2 is None:
            raise ToolError(
                "opencv-python is missing: pip install numpy opencv-python"
            )
        cap = cv2.VideoCapture(self.index, cv2.CAP_V4L2)
        if not cap.isOpened():
            cap.release()
            cap = cv2.VideoCapture(self.index)
        if not cap.isOpened():
            nodes = sorted(
                n for n in os.listdir("/dev") if n.startswith("video")
            )
            raise SignalError(
                "camera {} could not be opened (available: {}). Pass --camera 0..3."
                .format(self.index, ", ".join("/dev/" + n for n in nodes) or "none")
            )
        cap.set(cv2.CAP_PROP_FOURCC, cv2.VideoWriter_fourcc(*"MJPG"))
        cap.set(cv2.CAP_PROP_FRAME_WIDTH, self.width)
        cap.set(cv2.CAP_PROP_FRAME_HEIGHT, self.height)
        cap.set(cv2.CAP_PROP_FPS, self.fps)
        cap.set(cv2.CAP_PROP_BUFFERSIZE, 1)
        if self.exposure is not None:
            cap.set(cv2.CAP_PROP_AUTO_EXPOSURE, 1)  # V4L2 manual mode
            cap.set(cv2.CAP_PROP_EXPOSURE, float(self.exposure))
            self.exposure_locked = abs(cap.get(cv2.CAP_PROP_AUTO_EXPOSURE) - 1) < 0.5
        self.cap = cap
        self.actual_fps = float(cap.get(cv2.CAP_PROP_FPS) or 0.0)
        self.actual_size = (
            int(cap.get(cv2.CAP_PROP_FRAME_WIDTH) or 0),
            int(cap.get(cv2.CAP_PROP_FRAME_HEIGHT) or 0),
        )
        # let auto-exposure settle before anything is measured
        for _ in range(10):
            cap.grab()
        if self.verbose:
            print(
                "camera {}: {}x{} @ {:.1f} fps (asked {}), exposure {}".format(
                    self.index,
                    self.actual_size[0],
                    self.actual_size[1],
                    self.actual_fps,
                    self.fps,
                    "manual" if self.exposure_locked else "auto",
                ),
                file=sys.stderr,
            )

    def close(self) -> None:
        if self.cap is not None:
            self.cap.release()
            self.cap = None

    def read(self):
        ok, frame = self.cap.read()
        if not ok or frame is None:
            raise SignalError("camera {} stopped delivering frames".format(self.index))
        return frame


def select_roi(cam: CameraRig, frames: int = 6) -> Tuple[int, int, int, int]:
    """Brightest blob in the top 25% of pixel intensities -> ROI box.

    The ring must be lit for this to find it; the modes post a white static
    effect before calling it.
    """
    acc = None
    for _ in range(frames):
        frame = cam.read()
        gray = cv2.cvtColor(frame, cv2.COLOR_BGR2GRAY).astype(np.float32)
        acc = gray if acc is None else acc + gray
    gray = acc / float(frames)
    gray = cv2.GaussianBlur(gray, (5, 5), 0)
    thr = max(float(np.percentile(gray, 75.0)), 20.0)
    mask = (gray >= thr).astype(np.uint8) * 255
    mask = cv2.morphologyEx(mask, cv2.MORPH_CLOSE, np.ones((9, 9), np.uint8))
    mask = cv2.morphologyEx(mask, cv2.MORPH_OPEN, np.ones((5, 5), np.uint8))
    count, labels, stats, _ = cv2.connectedComponentsWithStats(mask, 8)
    best = None
    for i in range(1, count):
        x, y, w, h, area = (int(v) for v in stats[i])
        if area < 64:
            continue
        score = float(area) * float(gray[y : y + h, x : x + w].mean())
        if best is None or score > best[0]:
            best = (score, x, y, w, h)
    if best is None:
        raise SignalError(
            "camera sees no bright region (max {:.0f}/255, p99 {:.0f}). Aim the camera "
            "at the lit ring, or pass --roi x,y,w,h.".format(
                float(gray.max()), float(np.percentile(gray, 99.0))
            )
        )
    _, x, y, w, h = best
    fh, fw = gray.shape[:2]
    mx, my = int(round(w * 0.12)), int(round(h * 0.12))
    x, y = x - mx, y - my
    w, h = w + 2 * mx, h + 2 * my
    w, h = max(w, 24), max(h, 24)
    x = int(clamp(x, 0, fw - 1))
    y = int(clamp(y, 0, fh - 1))
    w = int(clamp(w, 8, fw - x))
    h = int(clamp(h, 8, fh - y))
    if w * h > 0.85 * fw * fh and cam.verbose:
        print(
            "warning: auto ROI covers {:.0f}% of the frame; pass --roi for a tighter box"
            .format(100.0 * w * h / (fw * fh)),
            file=sys.stderr,
        )
    return x, y, w, h


@dataclass
class Capture:
    t: np.ndarray
    luma: np.ndarray
    roi: Tuple[int, int, int, int]
    fps: float
    duration_s: float


def capture(
    cam: CameraRig,
    roi: Tuple[int, int, int, int],
    duration_s: float,
    start_event: Optional[threading.Event] = None,
) -> Capture:
    """Grab frames for duration_s and return per-frame mean ROI luma.

    Timestamps are time.perf_counter() taken right after retrieve(), so they
    share the clock with the transport (t_before/t_after) and with arecord.
    """
    x, y, w, h = roi
    if start_event is not None:
        start_event.set()
    t0 = time.perf_counter()
    ts: List[float] = []
    luma: List[float] = []
    while True:
        if not cam.cap.grab():
            break
        now = time.perf_counter()
        ok, frame = cam.cap.retrieve()
        if not ok or frame is None:
            break
        region = frame[y : y + h, x : x + w]
        if region.size == 0:
            raise SignalError("ROI {}x{} at {},{} is outside the frame".format(w, h, x, y))
        gray = cv2.cvtColor(region, cv2.COLOR_BGR2GRAY)
        ts.append(now)
        luma.append(float(gray.mean()))
        if now - t0 >= duration_s:
            break
    if len(ts) < 10:
        raise SignalError(
            "camera delivered only {} frames in {:.1f}s".format(len(ts), duration_s)
        )
    t = np.asarray(ts, dtype=float)
    fps = (len(t) - 1) / max(1e-6, (t[-1] - t[0]))
    return Capture(t=t, luma=np.asarray(luma, dtype=float), roi=roi, fps=fps, duration_s=duration_s)


# --------------------------------------------------------------------------
# analysis: edge detection / pulse
# --------------------------------------------------------------------------


def _crossing_time(t: np.ndarray, y: np.ndarray, i: int, level: float) -> float:
    """Sub-frame crossing time of `level` between samples i-1 and i."""
    j = i - 1
    while j > 0 and (y[j] - level) * (y[i] - level) > 0:
        j -= 1
        i -= 1
        if i <= 0:
            break
    a, b = y[j], y[i]
    if abs(b - a) < 1e-9:
        return float(t[i])
    frac = (level - a) / (b - a)
    return float(t[j] + clamp(frac, 0.0, 1.0) * (t[i] - t[j]))


def detect_edges(
    t: Sequence[float],
    y: Sequence[float],
    min_contrast: float = 6.0,
    hysteresis: float = 0.3,
    smooth_width: int = 3,
) -> Tuple[List[dict], dict]:
    """Hysteresis mid-line crossing detector on the ROI luma series."""
    t = np.asarray(t, dtype=float)
    y = smooth_series(np.asarray(y, dtype=float), smooth_width)
    lo = float(np.percentile(y, 10.0))
    hi = float(np.percentile(y, 90.0))
    contrast = hi - lo
    stats = {"low": lo, "high": hi, "contrast": contrast, "ok": contrast >= min_contrast}
    if contrast < min_contrast:
        return [], stats
    mid = lo + 0.5 * contrast
    low_th = lo + hysteresis * contrast
    high_th = hi - hysteresis * contrast
    state = 1 if y[0] >= mid else 0
    edges: List[dict] = []
    for i in range(1, len(y)):
        cur = y[i]
        if state == 0 and cur >= high_th:
            edges.append({"t": _crossing_time(t, y, i, mid), "dir": "rise"})
            state = 1
        elif state == 1 and cur <= low_th:
            edges.append({"t": _crossing_time(t, y, i, mid), "dir": "fall"})
            state = 0
    return edges, stats


def analyze_pulse(
    t: Sequence[float],
    y: Sequence[float],
    apply_t: float,
    frame_ms: int,
    start_delay_ms: int,
    block_frames: int,
    pulses: int,
    min_contrast: float = 6.0,
) -> dict:
    """Match detected edges against the nominal sound schedule."""
    edges, estats = detect_edges(t, y, min_contrast=min_contrast)
    if not estats["ok"]:
        raise SignalError(
            "camera sees no LED signal in the ROI: contrast {:.1f}/255 (need {:.0f}). "
            "Aim the camera at the ring, raise window --brightness, or pass a tighter "
            "--roi.".format(estats["contrast"], min_contrast)
        )
    block_ms = block_frames * frame_ms
    expected = []
    for m in range(2 * pulses):
        # levels = [0]*k + ([100]*k + [0]*k)*pulses  ->  edge m at (m+1)*k frames
        expected.append(
            {
                "index": m,
                "dir": "rise" if m % 2 == 0 else "fall",
                "t_expected": apply_t + (start_delay_ms + (m + 1) * block_ms) / 1000.0,
            }
        )
    tol = min(block_ms * 0.5, 250.0) / 1000.0
    used = set()
    rows = []
    for exp in expected:
        best = None
        for k, edge in enumerate(edges):
            if k in used or edge["dir"] != exp["dir"]:
                continue
            dt = edge["t"] - exp["t_expected"]
            if abs(dt) <= tol and (best is None or abs(dt) < abs(best[0])):
                best = (dt, k, edge)
        if best is None:
            rows.append(
                {
                    "index": exp["index"],
                    "dir": exp["dir"],
                    "t_expected_ms": (exp["t_expected"] - apply_t) * 1000.0,
                    "t_measured_ms": None,
                    "offset_ms": None,
                    "matched": False,
                }
            )
            continue
        dt, k, edge = best
        used.add(k)
        rows.append(
            {
                "index": exp["index"],
                "dir": exp["dir"],
                "t_expected_ms": (exp["t_expected"] - apply_t) * 1000.0,
                "t_measured_ms": (edge["t"] - apply_t) * 1000.0,
                "offset_ms": dt * 1000.0,
                "matched": True,
            }
        )
    matched = [r for r in rows if r["matched"]]
    if len(matched) < max(3, len(expected) // 2):
        raise SignalError(
            "only {}/{} pattern edges found in the ROI; the ring is probably not in "
            "frame (contrast {:.1f}/255). Re-aim the camera or pass --roi."
            .format(len(matched), len(expected), estats["contrast"])
        )
    offs = np.array([r["offset_ms"] for r in matched], dtype=float)
    median = float(np.median(offs))
    stdev = float(np.std(offs, ddof=1)) if len(offs) > 1 else 0.0
    mad = float(np.median(np.abs(offs - median)))
    iqr = float(np.percentile(offs, 75) - np.percentile(offs, 25))
    rises = [r for r in matched if r["dir"] == "rise"]
    measured_frame_ms = None
    if len(rises) >= 2:
        spans = []
        for a, b in zip(rises, rises[1:]):
            spans.append(
                (b["t_measured_ms"] - a["t_measured_ms"]) / float(2 * block_frames)
            )
        measured_frame_ms = float(np.median(spans))
    recommended = int(round(clamp(start_delay_ms - median, 0, 2000)))
    return {
        "edges": rows,
        "matched": len(matched),
        "expected": len(expected),
        "match_ratio": len(matched) / float(len(expected)),
        "contrast": estats["contrast"],
        "offset_median_ms": median,
        "offset_mean_ms": float(offs.mean()),
        "offset_stdev_ms": stdev,
        "offset_mad_ms": mad,
        "offset_iqr_ms": iqr,
        "offset_max_abs_ms": float(np.max(np.abs(offs))),
        "measured_frame_ms": measured_frame_ms,
        "nominal_frame_ms": frame_ms,
        "recommended_start_delay_ms": recommended,
        "start_delay_ms": start_delay_ms,
    }


# --------------------------------------------------------------------------
# PORTED FROM SpeechAudio.java (MUSIC PATH) -- keep in sync with the app
# --------------------------------------------------------------------------
# Source: XlightboxApp/app/src/main/java/com/xlightbox/control/SpeechAudio.java
#         buildMusicEnvelope(), normalizeRange(), fadeTail(), frameMsFor(),
#         percentile(), onePoleAlpha(), clampReleaseMs().
# The app peak-normalises the PCM to TARGET_PEAK before this call; for the
# music path that is a no-op because the 5..95 percentile range normalisation
# subtracts the same dB offset from lo and hi, so it is intentionally omitted.
# If the Java side changes any constant below, change it here too.

MUSIC_RANGE_LOW_PCT = 5.0
MUSIC_RANGE_HIGH_PCT = 95.0
MUSIC_MIN_RANGE_DB = 6.0
MUSIC_GAMMA_MIN = 1.15
MUSIC_GAMMA_SPAN = 0.75
ATTACK_MS = 12.0
MAX_LEVELS = 400
DEFAULT_FRAME_MS = 40
RELEASE_MIN_MS = 10
RELEASE_MAX_MS = 200
RANGE_LOW_PCT = 2.0
RANGE_HIGH_PCT = 98.0
RANGE_MIN_SPAN = 8.0


def _clamp_release_ms(release_ms: int) -> float:
    return float(max(RELEASE_MIN_MS, min(RELEASE_MAX_MS, release_ms)))


def _frame_ms_for(sample_count: int, sample_rate: int) -> int:
    duration_ms = sample_count * 1000.0 / sample_rate
    frame_ms = DEFAULT_FRAME_MS
    if duration_ms / frame_ms > MAX_LEVELS:
        frame_ms = int(math.ceil(duration_ms / MAX_LEVELS / 20.0) * 20)
        frame_ms = max(20, min(100, frame_ms))
    return frame_ms


def _one_pole_alpha(frame_ms: int, tau_ms: float) -> float:
    return 1.0 - math.exp(-frame_ms / max(1.0, tau_ms))


def music_envelope(
    samples: Sequence[float],
    sample_rate: int,
    dynamics: int = 18,
    release_ms: int = 50,
) -> Tuple[List[int], int]:
    """Port of SpeechAudio.buildMusicEnvelope -> (levels, frameMs)."""
    samples = np.asarray(samples, dtype=np.float64)
    if samples.size == 0 or sample_rate <= 0:
        return [0], DEFAULT_FRAME_MS
    dynamics_pct = max(0, min(100, int(dynamics)))
    release = _clamp_release_ms(release_ms)
    frame_ms = _frame_ms_for(int(samples.size), sample_rate)
    window_samples = max(1, int(round_half_up(sample_rate * frame_ms / 1000.0)))
    windows = int(min(MAX_LEVELS, max(1, math.ceil(samples.size / float(window_samples)))))

    # pass 1: per-frame peak in dBFS
    db = np.empty(windows, dtype=np.float64)
    for w in range(windows):
        start = w * window_samples
        end = min(int(samples.size), start + window_samples)
        peak = float(np.max(np.abs(samples[start:end]))) if end > start else 0.0
        db[w] = 20.0 * math.log10(peak + 1e-9)

    ordered = np.sort(db)
    lo = pct(ordered, MUSIC_RANGE_LOW_PCT)
    hi = pct(ordered, MUSIC_RANGE_HIGH_PCT)
    if hi - lo < MUSIC_MIN_RANGE_DB:
        hi = lo + MUSIC_MIN_RANGE_DB
    span = hi - lo
    gamma = MUSIC_GAMMA_MIN + MUSIC_GAMMA_SPAN * dynamics_pct / 100.0
    attack_alpha = _one_pole_alpha(frame_ms, ATTACK_MS)
    release_alpha = _one_pole_alpha(frame_ms, release)

    # pass 2: range normalisation + contrast gamma + ballistics
    levels = [0] * windows
    smoothed = 0.0
    for w in range(windows):
        x = max(0.0, min(1.0, (db[w] - lo) / span))
        target = math.pow(x, gamma)
        alpha = attack_alpha if target > smoothed else release_alpha
        smoothed += (target - smoothed) * alpha
        levels[w] = round_half_up(100.0 * max(0.0, min(1.0, smoothed)))

    # 3-frame dark tail, then the 2..98 percentile stretch to 0..100
    fade = min(3, len(levels))
    for i in range(len(levels) - fade, len(levels)):
        levels[i] = 0
    _normalize_range(levels)
    return levels, frame_ms


def _normalize_range(levels: List[int]) -> None:
    if not levels:
        return
    ordered = np.sort(np.asarray(levels, dtype=np.float64))
    hi = pct(ordered, RANGE_HIGH_PCT)
    lo = pct(ordered, RANGE_LOW_PCT)
    if hi - lo < RANGE_MIN_SPAN:
        hi = float(ordered[-1])
        lo = float(ordered[0])
    span = hi - lo
    if span >= 1.0:
        for i, lv in enumerate(levels):
            if lv == 0:
                continue  # keep silence dark
            levels[i] = int(max(0, min(100, round_half_up(100.0 * (lv - lo) / span))))


# ==========================================================================
# end of ported section
# ==========================================================================


def read_wav(path: str) -> Tuple[np.ndarray, int]:
    """Read a PCM16 WAV into mono float samples (-1..1)."""
    if not os.path.isfile(path):
        raise ToolError("WAV not found: {}".format(path))
    try:
        with wave.open(path, "rb") as wav:
            channels = wav.getnchannels()
            sampwidth = wav.getsampwidth()
            rate = wav.getframerate()
            raw = wav.readframes(wav.getnframes())
    except (wave.Error, EOFError) as exc:
        raise ToolError("cannot read WAV {}: {}".format(path, exc))
    if sampwidth != 2:
        raise ToolError(
            "{} is {}-bit; this tool needs 16-bit PCM (convert: ffmpeg -i in.wav "
            "-ac 1 -ar 24000 -c:a pcm_s16le out.wav)".format(path, sampwidth * 8)
        )
    if not raw:
        raise ToolError("{} has no samples".format(path))
    data = np.frombuffer(raw, dtype="<i2").astype(np.float32) / 32768.0
    if channels > 1:
        data = data.reshape(-1, channels).mean(axis=1)
    return data, rate


def lag_scan(
    grid_t: np.ndarray,
    reference: np.ndarray,
    meas_t: np.ndarray,
    meas_y: np.ndarray,
    lag_range_ms: float,
    step_ms: float,
    min_overlap: float = 0.5,
) -> Tuple[np.ndarray, np.ndarray]:
    """Pearson r for reference[i] vs meas(grid_t[i] + lag), over valid lags.

    lag > 0 means the measurement is late (light late when meas is LED).
    """
    lags = np.arange(-lag_range_ms, lag_range_ms + 1e-9, step_ms)
    rs = np.full(lags.shape, np.nan)
    min_pts = max(6, int(min_overlap * len(grid_t)))
    for k, lag in enumerate(lags):
        tt = grid_t + lag / 1000.0
        ok = (tt >= meas_t[0]) & (tt <= meas_t[-1])
        if ok.sum() < min_pts:
            continue
        m = np.interp(tt[ok], meas_t, meas_y)
        rs[k] = pearson(reference[ok], m)
    return lags, rs


def pick_peak(lags: np.ndarray, rs: np.ndarray, exclude_ms: float) -> dict:
    if not np.any(np.isfinite(rs)):
        raise ToolError("no usable lag overlap; the series do not share a time span")
    idx = int(np.nanargmax(rs))
    peak_r = float(rs[idx])
    peak_lag = float(lags[idx])
    mask = np.isfinite(rs) & (np.abs(lags - peak_lag) > exclude_ms)
    second = float(np.nanmax(rs[mask])) if np.any(mask) else 0.0
    return {
        "lag_ms": peak_lag,
        "r": peak_r,
        "second_r": second,
        "prominence": peak_r - second,
        "r_at_zero": float(rs[int(np.argmin(np.abs(lags)))]) if np.any(np.isfinite(rs)) else 0.0,
    }


def analyze_envelope(
    cap_t: np.ndarray,
    cap_y: np.ndarray,
    levels: Sequence[int],
    frame_ms: int,
    apply_t: float,
    start_delay_ms: int,
    lag_frames: int = 10,
) -> dict:
    levels_arr = np.asarray(levels, dtype=float)
    grid = apply_t + (start_delay_ms + frame_ms * (np.arange(len(levels_arr)) + 0.5)) / 1000.0
    ok = (grid >= cap_t[0]) & (grid <= cap_t[-1])
    if ok.sum() < 12:
        raise ToolError(
            "recording covers only {} of {} envelope frames; increase --duration"
            .format(int(ok.sum()), len(levels_arr))
        )
    grid = grid[ok]
    lv = levels_arr[ok]
    lags, rs = lag_scan(grid, lv, cap_t, cap_y, lag_frames * frame_ms, float(frame_ms))
    peak = pick_peak(lags, rs, exclude_ms=2.0 * frame_ms)
    lag_frames_found = peak["lag_ms"] / float(frame_ms)
    aligned = np.interp(grid + peak["lag_ms"] / 1000.0, cap_t, cap_y)
    # affine fit measured -> 0..100 level units
    if np.ptp(aligned) < 1e-6:
        raise SignalError("LED brightness never changed during the envelope; nothing to compare")
    slope, intercept = np.polyfit(aligned, lv, 1)
    fit = slope * aligned + intercept
    rmse_fit = float(np.sqrt(np.mean((lv - fit) ** 2)))
    rmse_raw = float(np.sqrt(np.mean((lv - aligned) ** 2)))
    return {
        "frames": int(len(lv)),
        "r": peak["r"],
        "r_at_zero": peak["r_at_zero"],
        "best_lag_frames": lag_frames_found,
        "best_lag_ms": peak["lag_ms"],
        "prominence": peak["prominence"],
        "rmse_levels": rmse_fit,
        "rmse_normalised": rmse_fit / 100.0,
        "rmse_raw_levels": rmse_raw,
        "fit_slope": float(slope),
        "fit_intercept": float(intercept),
        "grid_t": grid,
        "levels": lv,
        "measured_raw": aligned,
        "measured_fit": fit,
    }


def write_envelope_csv(path: str, apply_t: float, result: dict, frame_ms: int) -> None:
    with open(path, "w", newline="", encoding="utf-8") as fh:
        writer = csv.writer(fh)
        writer.writerow(
            ["frame", "t_ms", "level", "led_luma", "led_level_fit", "abs_error"]
        )
        for i, (t, lv, raw, fit) in enumerate(
            zip(result["grid_t"], result["levels"], result["measured_raw"], result["measured_fit"])
        ):
            writer.writerow(
                [
                    i,
                    round((t - apply_t) * 1000.0, 2),
                    int(lv),
                    round(float(raw), 2),
                    round(float(fit), 2),
                    round(abs(float(lv) - float(fit)), 2),
                ]
            )


def write_envelope_png(path: str, apply_t: float, result: dict, frame_ms: int) -> None:
    if cv2 is None:
        raise ToolError("opencv-python is missing: pip install numpy opencv-python")
    width, height = 1280, 620
    left, right, top, bottom = 80, 40, 70, 80
    img = np.full((height, width, 3), 255, dtype=np.uint8)

    t_ms = (result["grid_t"] - apply_t) * 1000.0
    x_min, x_max = float(t_ms.min()), float(t_ms.max())
    if x_max - x_min < 1.0:
        x_max = x_min + 1.0

    def px(ms: float) -> int:
        return int(left + (ms - x_min) / (x_max - x_min) * (width - left - right))

    def py(v: float) -> int:
        return int(height - bottom - clamp(v, -5, 105) / 100.0 * (height - top - bottom))

    # grid
    for v in range(0, 101, 20):
        cv2.line(img, (left, py(v)), (width - right, py(v)), (226, 226, 226), 1)
        cv2.putText(img, str(v), (left - 42, py(v) + 5), cv2.FONT_HERSHEY_SIMPLEX, 0.45, (90, 90, 90), 1, cv2.LINE_AA)
    step = 200.0
    t = math.ceil(x_min / step) * step
    while t <= x_max:
        cv2.line(img, (px(t), top), (px(t), height - bottom), (238, 238, 238), 1)
        cv2.putText(img, "{:.0f}".format(t), (px(t) - 18, height - bottom + 22), cv2.FONT_HERSHEY_SIMPLEX, 0.45, (90, 90, 90), 1, cv2.LINE_AA)
        t += step
    cv2.rectangle(img, (left, top), (width - right, height - bottom), (150, 150, 150), 1)
    cv2.putText(img, "ms since POST", ((left + width - right) // 2 - 55, height - bottom + 48), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (60, 60, 60), 1, cv2.LINE_AA)
    cv2.putText(img, "level 0..100", (8, top - 8), cv2.FONT_HERSHEY_SIMPLEX, 0.45, (60, 60, 60), 1, cv2.LINE_AA)

    def poly(values, colour, thickness):
        pts = np.array(
            [[px(float(t_ms[i])), py(float(v))] for i, v in enumerate(values)], dtype=np.int32
        )
        if len(pts) > 1:
            cv2.polylines(img, [pts], False, colour, thickness, cv2.LINE_AA)

    poly(result["levels"], (200, 110, 30), 2)          # BGR -> blue-ish: app level
    poly(result["measured_fit"], (40, 40, 215), 2)     # red: camera, affine-fitted

    title = "Xlightbox sound envelope vs LED brightness (frameMs={} ms)".format(frame_ms)
    cv2.putText(img, title, (left, 34), cv2.FONT_HERSHEY_SIMPLEX, 0.62, (30, 30, 30), 1, cv2.LINE_AA)
    stats = "r={:.3f}  lag={:+.0f} ms ({:+.1f} frames)  RMSE={:.1f} levels".format(
        result["r"], result["best_lag_ms"], result["best_lag_frames"], result["rmse_levels"]
    )
    cv2.putText(img, stats, (left, 56), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (60, 60, 60), 1, cv2.LINE_AA)
    cv2.line(img, (width - right - 300, 30), (width - right - 270, 30), (200, 110, 30), 2)
    cv2.putText(img, "app level", (width - right - 262, 35), cv2.FONT_HERSHEY_SIMPLEX, 0.45, (60, 60, 60), 1, cv2.LINE_AA)
    cv2.line(img, (width - right - 300, 52), (width - right - 270, 52), (40, 40, 215), 2)
    cv2.putText(img, "LED (camera)", (width - right - 262, 57), cv2.FONT_HERSHEY_SIMPLEX, 0.45, (60, 60, 60), 1, cv2.LINE_AA)
    if not cv2.imwrite(path, img):
        raise ToolError("could not write plot to {}".format(path))


# --------------------------------------------------------------------------
# analysis: audio
# --------------------------------------------------------------------------


def frame_rms(
    samples: np.ndarray, sample_rate: int, frame_ms: float, hop_ms: float
) -> Tuple[np.ndarray, np.ndarray]:
    """Non-overlapping-window RMS sampled every hop_ms (centres in samples)."""
    frame = max(1, int(round(sample_rate * frame_ms / 1000.0)))
    hop = max(1, int(round(sample_rate * hop_ms / 1000.0)))
    if samples.size < frame:
        raise ToolError("audio recording too short ({} samples)".format(samples.size))
    energies = samples.astype(np.float64) ** 2
    csum = np.concatenate(([0.0], np.cumsum(energies)))
    starts = np.arange(0, samples.size - frame + 1, hop)
    means = (csum[starts + frame] - csum[starts]) / frame
    centres = starts + frame / 2.0
    return centres, np.sqrt(np.maximum(means, 0.0))


def analyze_av(
    cap_t: np.ndarray,
    cap_y: np.ndarray,
    audio_t: np.ndarray,
    audio_rms: np.ndarray,
    frame_ms: float,
    lag_range_ms: float = 1000.0,
    step_ms: float = 2.0,
) -> dict:
    lo, hi = float(audio_rms.min()), float(audio_rms.max())
    if hi < 1e-4:
        raise SignalError(
            "microphone heard nothing (RMS max {:.4f}). Check `arecord -l` and pass "
            "--audio-device (e.g. plughw:0,6); also check the speaker volume."
            .format(hi)
        )
    if hi / max(lo, 1e-6) < 2.0:
        raise SignalError(
            "microphone signal is flat (RMS {:.4f}..{:.4f}); it is not hearing the "
            "clip. Raise the speaker volume or pass --audio-device.".format(lo, hi)
        )
    valid = (audio_t >= cap_t[0]) & (audio_t <= cap_t[-1])
    if valid.sum() < 50:
        raise ToolError("audio and camera recordings barely overlap; nothing to correlate")
    lags, rs = lag_scan(audio_t[valid], audio_rms[valid], cap_t, cap_y, lag_range_ms, step_ms)
    peak = pick_peak(lags, rs, exclude_ms=3.0 * frame_ms)
    if peak["r"] < 0.2:
        raise SignalError(
            "mic and light do not correlate (peak r {:.3f}); the mic is probably not "
            "hearing the clip (check --audio-device, speaker volume) or the camera is "
            "off the ring.".format(peak["r"])
        )
    aligned = np.interp(audio_t[valid] + peak["lag_ms"] / 1000.0, cap_t, cap_y)
    if np.ptp(aligned) < 1e-6:
        raise SignalError(
            "LED brightness never changed during the recording; the camera is not "
            "seeing the ring (or the light stayed on one level). Re-aim it or pass --roi."
        )
    slope, intercept = np.polyfit(audio_rms[valid], aligned, 1)
    pred = slope * audio_rms[valid] + intercept
    rmse = float(np.sqrt(np.mean((aligned - pred) ** 2)))
    scale = max(1e-6, float(np.ptp(aligned)))
    conf = "high" if peak["r"] >= 0.6 and peak["prominence"] >= 0.15 else (
        "medium" if peak["r"] >= 0.4 and peak["prominence"] >= 0.08 else "low"
    )
    return {
        "offset_ms": peak["lag_ms"],
        "r": peak["r"],
        "r_at_zero": peak["r_at_zero"],
        "prominence": peak["prominence"],
        "confidence": conf,
        "frames": int(valid.sum()),
        "audio_rms_min": lo,
        "audio_rms_max": hi,
        "rmse_normalised": rmse / scale,
    }


# --------------------------------------------------------------------------
# adb UI automation (music button)
# --------------------------------------------------------------------------


def adb(*cmd: str, serial: Optional[str] = None, timeout: float = 30.0, input_bytes: Optional[bytes] = None) -> str:
    full = ["adb"]
    if serial:
        full += ["-s", serial]
    full += list(cmd)
    try:
        proc = subprocess.run(full, input=input_bytes, capture_output=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        raise ToolError("adb command timed out: {}".format(" ".join(full)))
    out = proc.stdout.decode("utf-8", "replace")
    if proc.returncode != 0:
        err = proc.stderr.decode("utf-8", "replace").strip()
        raise ToolError("adb command failed ({}): {}\n{}".format(proc.returncode, " ".join(full), err[:400]))
    return out


def ui_dump(serial: str) -> str:
    adb("shell", "uiautomator", "dump", "/sdcard/xlightbox_calib_ui.xml", serial=serial)
    xml = adb("shell", "cat", "/sdcard/xlightbox_calib_ui.xml", serial=serial)
    if "<node" not in xml:
        raise ToolError("uiautomator returned no view hierarchy")
    return xml


def find_bounds(xml: str, id_suffix: str) -> Optional[Tuple[int, int, int, int]]:
    for chunk in xml.split("<node")[1:]:
        if id_suffix not in chunk:
            continue
        match = re.search(r'bounds="\[(\d+),(\d+)\]\[(\d+),(\d+)\]"', chunk)
        if match:
            x1, y1, x2, y2 = (int(v) for v in match.groups())
            if x2 > x1 and y2 > y1:
                return x1, y1, x2, y2
    return None


def screen_size(serial: str) -> Tuple[int, int]:
    text = adb("shell", "wm", "size", serial=serial)
    match = re.search(r"(\d+)x(\d+)", text)
    if not match:
        return 1080, 2400
    return int(match.group(1)), int(match.group(2))


def tap(serial: str, x: int, y: int) -> None:
    adb("shell", "input", "tap", str(x), str(y), serial=serial)


def prepare_music_tap(serial: str, verbose: bool = False) -> Tuple[int, int, bool]:
    """Open the settings dialog and find the music button; returns centre + opened."""
    sw, sh = screen_size(serial)
    xml = ui_dump(serial)
    if APP_PACKAGE not in xml:
        raise ToolError(
            "the Xlightbox app ({}) is not on screen. Open it, make sure it is "
            "connected to the board, then retry. Or use --no-tap.".format(APP_PACKAGE)
        )
    box = find_bounds(xml, "settingsButton")
    opened = False
    if box is None:
        raise ToolError("settingsButton not found in the UI hierarchy; open the app's settings once manually")
    tap(serial, (box[0] + box[2]) // 2, (box[1] + box[3]) // 2)
    opened = True
    time.sleep(0.8)
    xml = ui_dump(serial)
    box = find_bounds(xml, "musicButton")
    if box is None:
        raise ToolError(
            "musicButton not found after opening settings; scroll the panel so the "
            "Music button is visible, then retry (or use --no-tap)."
        )
    cx, cy = (box[0] + box[2]) // 2, (box[1] + box[3]) // 2
    if not (0 <= cx < sw and 0 <= cy < sh):
        raise ToolError(
            "musicButton centre {},{} is off screen ({}x{}); scroll it into view"
            .format(cx, cy, sw, sh)
        )
    if verbose:
        print("musicButton bounds={} tap={},{}".format(box, cx, cy), file=sys.stderr)
    return cx, cy, opened


# --------------------------------------------------------------------------
# arecord
# --------------------------------------------------------------------------


@dataclass
class MicRecording:
    path: str
    samples: np.ndarray
    sample_rate: int
    t_first_data: float
    t_base: float  # estimated perf_counter time of sample 0
    uncertainty_ms: float
    period_ms: float


def record_mic(
    path: str,
    duration_s: float,
    rate: int = 24000,
    channels: int = 1,
    device: Optional[str] = None,
    period_size: int = 256,
    verbose: bool = False,
) -> "MicRecorderHandle":
    if not shutil_which("arecord"):
        raise ToolError(
            "arecord not found (alsa-utils). Install it, or run `av` on a host with "
            "ALSA capture."
        )
    cmd = [
        "arecord",
        "-q",
        "-f",
        "S16_LE",
        "-r",
        str(rate),
        "-c",
        str(channels),
        "-t",
        "wav",
        "--period-size",
        str(period_size),
        "--buffer-size",
        str(period_size * 8),
        "-d",
        str(int(math.ceil(duration_s)) + 4),
    ]
    if device:
        cmd += ["-D", device]
    cmd.append(path)
    if os.path.exists(path):
        os.unlink(path)
    if verbose:
        print("$ " + " ".join(cmd), file=sys.stderr)
    t_start = time.perf_counter()
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    return MicRecorderHandle(proc=proc, path=path, t_start=t_start, period_size=period_size,
                             rate=rate, channels=channels)


def shutil_which(name: str) -> Optional[str]:
    for directory in os.environ.get("PATH", "").split(os.pathsep):
        candidate = os.path.join(directory, name)
        if os.path.isfile(candidate) and os.access(candidate, os.X_OK):
            return candidate
    return None


@dataclass
class MicRecorderHandle:
    proc: subprocess.Popen
    path: str
    t_start: float
    period_size: int
    rate: int
    channels: int

    def wait_for_data(self, timeout_s: float = 3.0) -> float:
        header = 44
        period_bytes = self.period_size * 2 * self.channels
        deadline = time.perf_counter() + timeout_s
        while time.perf_counter() < deadline:
            if self.proc.poll() is not None:
                err = b""
                if self.proc.stderr is not None:
                    err = self.proc.stderr.read() or b""
                raise ToolError(
                    "arecord exited before recording: {}".format(
                        err.decode("utf-8", "replace").strip()[:400]
                    )
                )
            try:
                size = os.path.getsize(self.path)
            except OSError:
                size = 0
            if size >= header + period_bytes:
                return time.perf_counter()
            time.sleep(0.002)
        raise ToolError("arecord produced no audio within {:.0f}s".format(timeout_s))

    def stop(self) -> MicRecording:
        if self.proc.poll() is None:
            self.proc.send_signal(signal.SIGINT)
        try:
            self.proc.wait(timeout=6)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait(timeout=3)
        samples, rate = read_wav(self.path)
        period_ms = 1000.0 * self.period_size / float(rate)
        t_first = getattr(self, "_t_first_data", self.t_start)
        t_base = t_first - period_ms / 1000.0
        uncertainty = period_ms / 2.0 + 2.0
        return MicRecording(
            path=self.path,
            samples=samples,
            sample_rate=rate,
            t_first_data=t_first,
            t_base=t_base,
            uncertainty_ms=uncertainty,
            period_ms=period_ms,
        )


# --------------------------------------------------------------------------
# mode: pulse
# --------------------------------------------------------------------------


def make_board(args: argparse.Namespace) -> Board:
    board = Board(
        base_url=args.base_url,
        adb_serial=args.adb,
        timeout=args.timeout,
        verbose=args.verbose,
    )
    board.probe()
    return board


def board_summary(board: Board) -> dict:
    info = board.info or {}
    return {
        "firmware": info.get("firmwareVersion"),
        "deviceId": info.get("deviceId"),
        "ledCount": info.get("ledCount"),
        "transport": board.kind,
        "endpoint": board.base_url,
    }


def parse_roi(text: Optional[str]) -> Optional[Tuple[int, int, int, int]]:
    if not text:
        return None
    parts = [p.strip() for p in text.split(",")]
    if len(parts) != 4:
        raise ToolError("--roi needs four comma-separated integers: x,y,w,h")
    try:
        x, y, w, h = (int(p) for p in parts)
    except ValueError:
        raise ToolError("--roi values must be integers: x,y,w,h")
    if w <= 0 or h <= 0:
        raise ToolError("--roi width/height must be positive")
    return x, y, w, h


def run_pulse(args: argparse.Namespace) -> dict:
    board = make_board(args)
    cam = CameraRig(index=args.camera, fps=args.fps, exposure=args.exposure, verbose=args.verbose)
    cam.open()
    try:
        if args.roi is not None:
            roi = parse_roi(args.roi)
        else:
            board.post_static(brightness=100)
            time.sleep(0.5)
            roi = select_roi(cam)
        frame_ms = args.frame_ms
        block = args.block_frames
        pulses = args.pulses
        pattern = [0] * block + ([100] * block + [0] * block) * pulses
        pattern_ms = len(pattern) * frame_ms
        min_window = pattern_ms / 1000.0 + 0.4
        window_s = max(args.duration, min_window) if args.duration else min_window
        pre_roll = 0.35
        # force a replay: the board ignores an identical sound config, so the
        # dark pre-roll must be a *different* config than the pattern
        reply_black = board.post_sound(
            levels=[0], frame_ms=frame_ms, start_delay_ms=0, brightness=args.brightness,
            color="#FFFFFF",
        )
        time.sleep(0.25)
        holder: Dict[str, object] = {}

        def worker() -> None:
            try:
                holder["cap"] = capture(cam, roi, duration_s=pre_roll + window_s)
            except BaseException as exc:  # propagate to the main thread
                holder["error"] = exc

        thread = threading.Thread(target=worker, daemon=True)
        thread.start()
        time.sleep(pre_roll)
        reply = board.post_sound(
            levels=pattern,
            frame_ms=frame_ms,
            start_delay_ms=args.start_delay,
            brightness=args.brightness,
        )
        thread.join(timeout=pre_roll + window_s + 5.0)
        if "error" in holder:
            raise holder["error"]  # type: ignore[misc]
        if "cap" not in holder:
            raise SignalError("camera capture did not finish")
        cap: Capture = holder["cap"]  # type: ignore[assignment]
        apply_t = reply.t_mid
        result = analyze_pulse(
            cap.t,
            cap.luma,
            apply_t=apply_t,
            frame_ms=frame_ms,
            start_delay_ms=args.start_delay,
            block_frames=block,
            pulses=pulses,
            min_contrast=args.min_contrast,
        )
        result.update(
            {
                "mode": "pulse",
                "transport": board.kind,
                "approximate": board.kind == "adb",
                "board": board_summary(board),
                "camera": {
                    "index": args.camera,
                    "size": [cam.actual_size[0], cam.actual_size[1]],
                    "roi": list(roi),
                    "roi_auto": args.roi is None,
                    "fps_measured": round(cap.fps, 2),
                    "fps_requested": args.fps,
                    "exposure": "manual" if cam.exposure_locked else "auto",
                },
                "pattern": {
                    "frame_ms": frame_ms,
                    "start_delay_ms": args.start_delay,
                    "block_frames": block,
                    "pulses": pulses,
                    "levels": len(pattern),
                },
                "timing": {
                    "rtt_ms": round(reply.rtt_ms, 1),
                    "pre_black_rtt_ms": round(reply_black.rtt_ms, 1),
                    "apply_time_model": "t_post_mid + startDelayMs + index*frameMs",
                },
            }
        )
        result["recommendation"] = {
            "start_delay_ms": result["recommended_start_delay_ms"],
            "delta_ms": result["recommended_start_delay_ms"] - args.start_delay,
            "note": (
                "offset folds in camera/exposure latency and transport asymmetry; "
                "use `av` for the absolute audio alignment"
            ),
        }
        return result
    finally:
        cam.close()


# --------------------------------------------------------------------------
# mode: envelope
# --------------------------------------------------------------------------


def resolve_wav(args: argparse.Namespace) -> str:
    if args.wav:
        return args.wav
    if os.path.isfile(APP_TEST_WAV):
        return APP_TEST_WAV
    raise ToolError(
        "no --wav given and the app's default clip is missing ({}). Pass --wav file.wav"
        .format(APP_TEST_WAV)
    )


def run_envelope(args: argparse.Namespace) -> dict:
    wav_path = resolve_wav(args)
    samples, rate = read_wav(wav_path)
    levels, frame_ms = music_envelope(samples, rate, args.dynamics, args.release)
    level_ms = len(levels) * frame_ms
    board = make_board(args)
    cam = CameraRig(index=args.camera, fps=args.fps, exposure=args.exposure, verbose=args.verbose)
    cam.open()
    try:
        if args.roi is not None:
            roi = parse_roi(args.roi)
        else:
            board.post_static(brightness=100)
            time.sleep(0.5)
            roi = select_roi(cam)
        pre_roll = 0.35
        window_s = args.duration if args.duration else min(level_ms / 1000.0 + 0.6, 14.0)
        board.post_sound(
            levels=[0], frame_ms=frame_ms, start_delay_ms=0, brightness=args.brightness,
            color="#FFFFFF",
        )
        time.sleep(0.25)
        holder: Dict[str, object] = {}

        def worker() -> None:
            try:
                holder["cap"] = capture(cam, roi, duration_s=pre_roll + window_s)
            except BaseException as exc:
                holder["error"] = exc

        thread = threading.Thread(target=worker, daemon=True)
        thread.start()
        time.sleep(pre_roll)
        reply = board.post_sound(
            levels=levels,
            frame_ms=frame_ms,
            start_delay_ms=args.start_delay,
            brightness=args.brightness,
        )
        thread.join(timeout=pre_roll + window_s + 5.0)
        if "error" in holder:
            raise holder["error"]  # type: ignore[misc]
        if "cap" not in holder:
            raise SignalError("camera capture did not finish")
        cap: Capture = holder["cap"]  # type: ignore[assignment]

        result = analyze_envelope(
            cap.t,
            cap.luma,
            levels=levels,
            frame_ms=frame_ms,
            apply_t=reply.t_mid,
            start_delay_ms=args.start_delay,
            lag_frames=args.lag_frames,
        )
        out_dir = args.out or "dist/calib"
        os.makedirs(out_dir, exist_ok=True)
        stamp = time.strftime("%Y%m%d-%H%M%S")
        csv_path = os.path.join(out_dir, "envelope-{}.csv".format(stamp))
        png_path = os.path.join(out_dir, "envelope-{}.png".format(stamp))
        write_envelope_csv(csv_path, reply.t_mid, result, frame_ms)
        write_envelope_png(png_path, reply.t_mid, result, frame_ms)
        public = {k: v for k, v in result.items() if not isinstance(v, np.ndarray)}
        public.update(
            {
                "mode": "envelope",
                "transport": board.kind,
                "approximate": board.kind == "adb",
                "board": board_summary(board),
                "camera": {
                    "index": args.camera,
                    "size": [cam.actual_size[0], cam.actual_size[1]],
                    "roi": list(roi),
                    "roi_auto": args.roi is None,
                    "fps_measured": round(cap.fps, 2),
                    "fps_requested": args.fps,
                    "exposure": "manual" if cam.exposure_locked else "auto",
                },
                "envelope": {
                    "wav": wav_path,
                    "sample_rate": rate,
                    "duration_s": round(samples.size / float(rate), 3),
                    "levels": len(levels),
                    "frame_ms": frame_ms,
                    "dynamics": args.dynamics,
                    "release_ms": args.release,
                    "start_delay_ms": args.start_delay,
                    "brightness": args.brightness,
                    "level_min": int(min(levels)),
                    "level_max": int(max(levels)),
                },
                "timing": {"rtt_ms": round(reply.rtt_ms, 1)},
                "files": {"csv": csv_path, "png": png_path},
            }
        )
        return public
    finally:
        cam.close()


# --------------------------------------------------------------------------
# mode: av
# --------------------------------------------------------------------------


def run_av(args: argparse.Namespace) -> dict:
    if not args.tap_music and not args.no_tap:
        raise ToolError("choose one audio source: --tap-music (app clip) or --no-tap (play it yourself)")
    wav_path = resolve_wav(args) if not args.tap_music else args.wav
    levels: Optional[List[int]] = None
    rate = 24000
    frame_ms = args.frame_ms
    if wav_path:
        samples, rate = read_wav(wav_path)
        levels, frame_ms = music_envelope(samples, rate, args.dynamics, args.release)
    elif not args.tap_music:
        raise ToolError("--no-tap needs --wav (the clip the mic should hear)")

    out_dir = args.out or "dist/calib"
    os.makedirs(out_dir, exist_ok=True)
    stamp = time.strftime("%Y%m%d-%H%M%S")

    board: Optional[Board] = None
    tap_point = None
    dialog_opened = False
    if args.tap_music:
        if not args.adb:
            raise ToolError("--tap-music needs --adb <serial> (the phone plays the clip)")
        tap_point = prepare_music_tap(args.adb, verbose=args.verbose)
        try:
            board = make_board(args)
        except BoardError as exc:
            board = None
            if args.verbose:
                print("warning: board probe failed ({}); continuing with UI tap".format(exc), file=sys.stderr)
    else:
        board = make_board(args)

    cam = CameraRig(index=args.camera, fps=args.fps, exposure=args.exposure, verbose=args.verbose)
    cam.open()
    mic: Optional[MicRecorderHandle] = None
    try:
        if args.roi is not None:
            roi = parse_roi(args.roi)
        elif board is not None:
            board.post_static(brightness=100)
            time.sleep(0.5)
            roi = select_roi(cam)
        else:
            raise ToolError("--roi is required when the board cannot be reached to light the ring")

        clip_s = (len(levels) * frame_ms / 1000.0) if levels else args.duration
        pre_roll = 0.5
        window_s = args.duration if args.duration else min(clip_s + 0.5, 12.0)
        mic_path = os.path.join(out_dir, "mic-{}.wav".format(stamp))
        mic = record_mic(
            mic_path,
            duration_s=pre_roll + window_s + 1.5,
            rate=args.sample_rate,
            device=args.audio_device,
            verbose=args.verbose,
        )
        t_first = mic.wait_for_data()
        mic._t_first_data = t_first  # type: ignore[attr-defined]

        holder: Dict[str, object] = {}

        def worker() -> None:
            try:
                holder["cap"] = capture(cam, roi, duration_s=pre_roll + window_s)
            except BaseException as exc:
                holder["error"] = exc

        thread = threading.Thread(target=worker, daemon=True)
        thread.start()
        time.sleep(pre_roll)

        trigger_cmd = None
        t_post = None
        reply = None
        player = None
        if args.tap_music:
            assert tap_point is not None
            cx, cy, dialog_opened = tap_point
            t_before = time.perf_counter()
            tap(args.adb, cx, cy)
            t_post = 0.5 * (t_before + time.perf_counter())
        else:
            assert board is not None and levels is not None
            reply = board.post_sound(
                levels=levels,
                frame_ms=frame_ms,
                start_delay_ms=args.start_delay,
                brightness=args.brightness,
                color="#FFFFFF",
            )
            t_post = reply.t_mid
            if not args.no_play:
                if not shutil_which("aplay"):
                    raise ToolError("aplay not found (alsa-utils); use --no-play and play the clip yourself")
                player_cmd = ["aplay", "-q"]
                if args.play_device:
                    player_cmd += ["-D", args.play_device]
                player_cmd.append(wav_path)
                if args.verbose:
                    print("$ " + " ".join(player_cmd), file=sys.stderr)
                player = subprocess.Popen(player_cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
                trigger_cmd = " ".join(player_cmd)

        thread.join(timeout=pre_roll + window_s + 6.0)
        if player is not None and player.poll() is None:
            # the measured window is over; do not wait for a 20 s clip to finish
            player.terminate()
            try:
                player.wait(timeout=2.0)
            except subprocess.TimeoutExpired:
                player.kill()
        if "error" in holder:
            raise holder["error"]  # type: ignore[misc]
        if "cap" not in holder:
            raise SignalError("camera capture did not finish")
        cap: Capture = holder["cap"]  # type: ignore[assignment]

        mic_done = mic.stop()
        mic = None
        centres, rms = frame_rms(
            mic_done.samples, mic_done.sample_rate, frame_ms=frame_ms, hop_ms=args.hop_ms
        )
        audio_t = mic_done.t_base + centres / float(mic_done.sample_rate)
        result = analyze_av(
            cap.t,
            cap.luma,
            audio_t,
            rms,
            frame_ms=frame_ms,
            lag_range_ms=args.lag_ms,
            step_ms=args.hop_ms,
        )
        result.update(
            {
                "mode": "av",
                "transport": board.kind if board else "none",
                "approximate": True,
                "board": board_summary(board) if board else None,
                "camera": {
                    "index": args.camera,
                    "size": [cam.actual_size[0], cam.actual_size[1]],
                    "roi": list(roi),
                    "roi_auto": args.roi is None,
                    "fps_measured": round(cap.fps, 2),
                    "exposure": "manual" if cam.exposure_locked else "auto",
                },
                "audio": {
                    "source": "app tap" if args.tap_music else ("aplay" if trigger_cmd else "external"),
                    "wav": wav_path,
                    "frame_ms": frame_ms,
                    "mic": mic_done.path,
                    "sample_rate": mic_done.sample_rate,
                    "start_uncertainty_ms": round(mic_done.uncertainty_ms, 1),
                    "period_ms": round(mic_done.period_ms, 1),
                },
                "timing": {
                    "start_delay_ms": args.start_delay,
                    "rtt_ms": round(reply.rtt_ms, 1) if reply else None,
                    "tap_time_set": t_post is not None,
                },
                "recommendation": {
                    "start_delay_ms": int(round(clamp(args.start_delay - result["offset_ms"], 0, 2000))),
                    "note": (
                        "positive offset = light late; subtract it from the sender's "
                        "startDelayMs (app uses 150 ms)"
                    ),
                },
            }
        )
        if args.tap_music and dialog_opened and not args.keep_dialog:
            try:
                adb("shell", "input", "keyevent", "4", serial=args.adb)
            except ToolError:
                pass
        return result
    finally:
        if mic is not None:
            try:
                mic.stop()
            except Exception:
                pass
        cam.close()


# --------------------------------------------------------------------------
# self-test (no hardware)
# --------------------------------------------------------------------------


def _synth_camera_clock(duration_s: float, fps: float) -> np.ndarray:
    return -0.2 + np.arange(int(round((duration_s + 0.2) * fps))) / fps


def _level_at(t: float, frame_ms: int, start_delay_ms: int, block: int, pulses: int) -> int:
    pattern = [0] * block + ([100] * block + [0] * block) * pulses
    idx = (t * 1000.0 - start_delay_ms) / frame_ms
    if idx < 0:
        return 0
    idx = int(min(idx, len(pattern) - 1))
    return pattern[idx]


def selftest_pulse(rng: np.random.Generator) -> dict:
    frame_ms, start_delay, block, pulses = 60, 150, 4, 6
    offset_ms, jitter_ms = 27.0, 3.0
    pattern_ms = (start_delay + (2 * pulses) * block * frame_ms) / 1000.0
    t = _synth_camera_clock(pattern_ms + 0.5, 60.0)
    levels = np.array(
        [_level_at(tt - offset_ms / 1000.0, frame_ms, start_delay, block, pulses) for tt in t]
    )
    y = 12.0 + 0.9 * levels + rng.normal(0.0, jitter_ms * 0.3, size=t.size)
    y += 1.5 * np.sin(2 * np.pi * 0.7 * (t - t[0]))  # slow ambient drift
    res = analyze_pulse(t, y, apply_t=0.0, frame_ms=frame_ms, start_delay_ms=start_delay,
                        block_frames=block, pulses=pulses, min_contrast=6.0)
    assert res["offset_median_ms"] is not None
    assert abs(res["offset_median_ms"] - offset_ms) <= 16.7, res["offset_median_ms"]
    assert res["offset_stdev_ms"] <= 12.0, res["offset_stdev_ms"]
    assert res["match_ratio"] >= 0.9, res["match_ratio"]
    assert abs(res["measured_frame_ms"] - frame_ms) <= 4.0, res["measured_frame_ms"]

    # a second run with the light early and a missing edge must still recover
    t2 = _synth_camera_clock(pattern_ms + 0.5, 60.0)
    lv2 = np.array(
        [_level_at(tt + 33.0 / 1000.0, frame_ms, start_delay, block, pulses) for tt in t2]
    )
    y2 = 10.0 + 0.8 * lv2 + rng.normal(0.0, 1.0, size=t2.size)
    res2 = analyze_pulse(t2, y2, apply_t=0.0, frame_ms=frame_ms, start_delay_ms=start_delay,
                         block_frames=block, pulses=pulses)
    assert abs(res2["offset_median_ms"] + 33.0) <= 16.7, res2["offset_median_ms"]
    return {"pulse_detected_ms": res["offset_median_ms"], "stdev_ms": res["offset_stdev_ms"],
            "early_detected_ms": res2["offset_median_ms"],
            "matched": "{}/{}".format(res["matched"], res["expected"])}


def selftest_envelope(rng: np.random.Generator) -> dict:
    rate = 24000
    t_audio = np.arange(int(rate * 3.0)) / rate
    env = 0.25 + 0.75 * np.abs(np.sin(2 * np.pi * 1.3 * t_audio))
    samples = (env * 0.6 * np.sin(2 * np.pi * 220.0 * t_audio)).astype(np.float32)
    silence = (t_audio > 2.2) & (t_audio < 2.45)
    samples[silence] = 0.0
    levels, frame_ms = music_envelope(samples, rate, dynamics=18, release_ms=50)
    assert frame_ms == 40, frame_ms
    assert len(levels) == 75, len(levels)
    assert max(levels) == 100, max(levels)
    assert min(levels) == 0, min(levels)
    assert levels[-3:] == [0, 0, 0], levels[-6:]

    # longer clip -> frameMs promotion and the 400 level cap
    long_samples = np.tile(samples, 6)
    lv_long, fm_long = music_envelope(long_samples, rate, 18, 50)
    assert fm_long > 40 and 20 <= fm_long <= 100, fm_long
    assert len(lv_long) <= 400, len(lv_long)

    # camera sees the held levels with gamma, noise and a known 2-frame lag
    apply_t = 0.2
    lag_frames_true = 2

    def held(t_query: np.ndarray) -> np.ndarray:
        idx = np.floor((t_query - apply_t) * 1000.0 / frame_ms).astype(int)
        out = np.zeros(t_query.size)
        inside = (idx >= 0) & (idx < len(levels))
        out[inside] = np.asarray(levels, dtype=float)[idx[inside]]
        return out

    cam_fps = 60.0
    dense_t = np.arange(-0.1, 3.1, 1.0 / cam_fps) + apply_t
    cam_y = 15.0 + 90.0 * (held(dense_t - lag_frames_true * frame_ms / 1000.0) / 100.0) ** 0.8
    cam_y = cam_y + rng.normal(0.0, 1.2, size=cam_y.size)
    res = analyze_envelope(dense_t, cam_y, levels, frame_ms, apply_t, 0, lag_frames=10)
    assert res["r"] > 0.9, res["r"]
    assert abs(res["best_lag_frames"] - lag_frames_true) <= 1.0, res["best_lag_frames"]
    assert res["rmse_levels"] < 15.0, res["rmse_levels"]
    return {"levels": len(levels), "frame_ms": frame_ms,
            "promoted_frame_ms": fm_long, "r": round(res["r"], 3),
            "lag_frames": res["best_lag_frames"], "rmse": round(res["rmse_levels"], 2)}


def selftest_av(rng: np.random.Generator) -> dict:
    frame_ms, hop_ms = 60.0, 2.0
    rate = 24000
    dur = 5.0
    t = np.arange(int(rate * dur)) / rate
    env = np.zeros_like(t)
    for start, length, amp in [
        (0.5, 0.18, 0.9), (0.9, 0.25, 0.35), (1.4, 0.12, 0.7), (1.8, 0.3, 0.5),
        (2.3, 0.15, 0.85), (2.7, 0.22, 0.4), (3.1, 0.2, 0.75), (3.5, 0.3, 0.55),
    ]:
        sel = slice(int(start * rate), int((start + length) * rate))
        env[sel] = amp * np.hanning(sel.stop - sel.start)
    audio = (env * np.sin(2 * np.pi * 300 * t)).astype(np.float32)
    audio += rng.normal(0, 0.01, audio.size).astype(np.float32)
    centres, rms = frame_rms(audio, rate, frame_ms=frame_ms, hop_ms=hop_ms)

    true_offset_ms = 42.0
    # LED is the audio envelope delayed by true_offset_ms
    led = np.interp(centres / rate - true_offset_ms / 1000.0, t, env, left=0.0)
    led = 20.0 + 200.0 * led
    led = led + rng.normal(0.0, 2.0, size=led.size)
    audio_t = centres / rate
    res = analyze_av(audio_t, led, audio_t, rms, frame_ms=frame_ms,
                     lag_range_ms=600.0, step_ms=hop_ms)
    assert abs(res["offset_ms"] - true_offset_ms) <= 16.7, res["offset_ms"]
    assert res["r"] > 0.9, res["r"]
    assert res["confidence"] in ("high", "medium"), res["confidence"]
    return {"offset_ms": res["offset_ms"], "r": round(res["r"], 3),
            "prominence": round(res["prominence"], 3), "confidence": res["confidence"]}


def run_selftest(args: argparse.Namespace) -> int:
    rng = np.random.default_rng(7)
    checks = []

    def check(name: str, fn):
        try:
            detail = fn()
        except AssertionError as exc:
            checks.append((name, False, "assertion: {}".format(exc)))
            print("FAIL {}: {}".format(name, exc))
            return
        except Exception as exc:  # noqa: BLE001 - report, keep going
            checks.append((name, False, "{}: {}".format(type(exc).__name__, exc)))
            print("FAIL {}: {}: {}".format(name, type(exc).__name__, exc))
            return
        checks.append((name, True, detail))
        print("PASS {}: {}".format(name, json.dumps(detail)))

    check("envelope port", lambda: selftest_envelope(rng))
    check("pulse edge/offset", lambda: selftest_pulse(rng))
    check("av cross-correlation", lambda: selftest_av(rng))
    # edge detector must refuse a flat ROI (this machine's camera often sees nothing)
    try:
        detect_edges(np.arange(200) / 60.0, np.full(200, 33.0), min_contrast=6.0)
    except AssertionError:
        pass
    flat_edges, flat_stats = detect_edges(np.arange(200) / 60.0, np.full(200, 33.0), min_contrast=6.0)
    ok_flat = (not flat_stats["ok"]) and not flat_edges
    checks.append(("flat ROI rejected", ok_flat, "contrast={:.2f}".format(flat_stats["contrast"])))
    print("{} flat ROI rejected: contrast={:.2f}".format("PASS" if ok_flat else "FAIL", flat_stats["contrast"]))

    failed = [c for c in checks if not c[1]]
    print("")
    print("SELFTEST {} ({}/{} checks)".format(
        "PASS" if not failed else "FAIL", len(checks) - len(failed), len(checks)))
    if args.json:
        print(json.dumps({"mode": "selftest", "pass": not failed,
                          "checks": [{"name": n, "ok": o, "detail": jnum(d)} for n, o, d in checks]},
                         indent=2))
    return EXIT_OK if not failed else EXIT_ANALYSIS


# --------------------------------------------------------------------------
# reporting
# --------------------------------------------------------------------------


def format_pulse(result: dict) -> str:
    cam = result["camera"]
    pat = result["pattern"]
    timing = result["timing"]
    lines = []
    lines.append("mode        : pulse (timing, no audio)")
    lines.append(
        "transport   : {}{}".format(
            result["transport"],
            " (adb: approximate timing, rtt {:.0f} ms)".format(timing["rtt_ms"])
            if result["approximate"] else " (direct HTTP, rtt {:.1f} ms)".format(timing["rtt_ms"]),
        )
    )
    board = result.get("board") or {}
    lines.append("board       : {} firmware {}".format(board.get("deviceId"), board.get("firmware")))
    lines.append(
        "camera      : cam{} {}x{} @ {:.1f} fps, exposure {}, ROI {}x{}+{},{} ({})".format(
            cam["index"], cam["size"][0], cam["size"][1], cam["fps_measured"], cam["exposure"],
            cam["roi"][2], cam["roi"][3], cam["roi"][0], cam["roi"][1],
            "auto" if cam["roi_auto"] else "manual",
        )
    )
    lines.append(
        "pattern     : {} levels, frameMs {}, startDelay {}, {} pulses x {} frames".format(
            pat["levels"], pat["frame_ms"], pat["start_delay_ms"], pat["pulses"], pat["block_frames"]
        )
    )
    lines.append(
        "edges       : {}/{} matched, ROI contrast {:.1f}/255".format(
            result["matched"], result["expected"], result["contrast"]
        )
    )
    lines.append(
        "offset      : median {:+.1f} ms, mean {:+.1f} ms, stdev {:.1f} ms, "
        "MAD {:.1f} ms, IQR {:.1f} ms".format(
            result["offset_median_ms"], result["offset_mean_ms"], result["offset_stdev_ms"],
            result["offset_mad_ms"], result["offset_iqr_ms"],
        )
    )
    if result["measured_frame_ms"]:
        lines.append(
            "frame clock : measured {:.1f} ms vs nominal {} ms (error {:+.1f} ms)".format(
                result["measured_frame_ms"], result["nominal_frame_ms"],
                result["measured_frame_ms"] - result["nominal_frame_ms"],
            )
        )
    lines.append("")
    lines.append("idx dir  expected_ms  measured_ms  offset_ms")
    for row in result["edges"]:
        if row["matched"]:
            lines.append(
                "{:>3} {:<4} {:>11.1f}  {:>11.1f}  {:>+9.1f}".format(
                    row["index"], row["dir"], row["t_expected_ms"], row["t_measured_ms"],
                    row["offset_ms"],
                )
            )
        else:
            lines.append(
                "{:>3} {:<4} {:>11.1f}  {:>11}  {:>9}".format(
                    row["index"], row["dir"], row["t_expected_ms"], "-", "missed"
                )
            )
    rec = result["recommendation"]
    lines.append("")
    lines.append(
        "startDelayMs: {} -> {} (delta {:+.0f} ms)".format(
            result["start_delay_ms"], rec["start_delay_ms"], rec["delta_ms"]
        )
    )
    lines.append("note        : " + rec["note"])
    return "\n".join(lines)


def format_envelope(result: dict) -> str:
    env = result["envelope"]
    cam = result["camera"]
    lines = [
        "mode        : envelope (fidelity vs {}".format(os.path.basename(env["wav"]) + ")"),
        "transport   : {}{}".format(
            result["transport"],
            " (adb: approximate)" if result["approximate"] else "",
        ),
        "board       : {} firmware {}".format(
            (result.get("board") or {}).get("deviceId"),
            (result.get("board") or {}).get("firmware"),
        ),
        "clip        : {:.2f}s @ {} Hz, {} levels @ {} ms, dynamics {}, release {} ms".format(
            env["duration_s"], env["sample_rate"], env["levels"], env["frame_ms"],
            env["dynamics"], env["release_ms"],
        ),
        "levels      : min {} max {}".format(env["level_min"], env["level_max"]),
        "camera      : cam{} {}x{} @ {:.1f} fps, exposure {}, ROI {}x{}+{},{} ({})".format(
            cam["index"], cam["size"][0], cam["size"][1], cam["fps_measured"], cam["exposure"],
            cam["roi"][2], cam["roi"][3], cam["roi"][0], cam["roi"][1],
            "auto" if cam["roi_auto"] else "manual",
        ),
        "frames used : {}".format(result["frames"]),
        "pearson r   : {:.3f} (r at zero lag {:.3f})".format(result["r"], result["r_at_zero"]),
        "best lag    : {:+.1f} ms ({:+.1f} frames)".format(result["best_lag_ms"], result["best_lag_frames"]),
        "peak prom.  : {:.3f}".format(result["prominence"]),
        "RMSE        : {:.1f} levels ({:.1%} of full scale)".format(
            result["rmse_levels"], result["rmse_normalised"]
        ),
        "files       : {}".format(result["files"]["csv"]),
        "              {}".format(result["files"]["png"]),
    ]
    if abs(result["best_lag_frames"]) > 1.5:
        lines.append(
            "WARNING     : lag {:.0f} ms exceeds one frame; the sender's startDelayMs or the "
            "audio start is off".format(result["best_lag_ms"])
        )
    if result["r"] < 0.6:
        lines.append(
            "WARNING     : r < 0.6; the light does not follow the envelope (wrong effect, "
            "camera aimed off the ring, or exposure auto-gain swamping the signal)"
        )
    return "\n".join(lines)


def format_av(result: dict) -> str:
    audio = result["audio"]
    cam = result["camera"]
    lines = [
        "mode        : av (audio vs light)",
        "transport   : {}{}".format(
            result["transport"], " (adb: approximate timing)" if result["approximate"] else ""
        ),
        "audio       : {} ({}), frameMs {}, mic {} @ {} Hz".format(
            audio["source"], os.path.basename(audio["wav"]) if audio["wav"] else "-",
            audio["frame_ms"], os.path.basename(audio["mic"]), audio["sample_rate"],
        ),
        "camera      : cam{} {}x{} @ {:.1f} fps, exposure {}, ROI {}x{}+{},{} ({})".format(
            cam["index"], cam["size"][0], cam["size"][1], cam["fps_measured"], cam["exposure"],
            cam["roi"][2], cam["roi"][3], cam["roi"][0], cam["roi"][1],
            "auto" if cam["roi_auto"] else "manual",
        ),
        "offset      : {:+.0f} ms ({}), confidence {}".format(
            result["offset_ms"], "light late" if result["offset_ms"] >= 0 else "light early",
            result["confidence"],
        ),
        "correlation : peak r {:.3f}, r at zero {:.3f}, prominence {:.3f}".format(
            result["r"], result["r_at_zero"], result["prominence"]
        ),
        "mic start   : +-{:.0f} ms uncertainty (ALSA period {:.0f} ms)".format(
            audio["start_uncertainty_ms"], audio["period_ms"]
        ),
        "recommended : startDelayMs {} (was {}, subtract the offset)".format(
            result["recommendation"]["start_delay_ms"], result["timing"]["start_delay_ms"]
        ),
        "note        : positive = light arrives after the sound; content comparison, "
        "phone output latency included",
    ]
    return "\n".join(lines)


# --------------------------------------------------------------------------
# CLI
# --------------------------------------------------------------------------


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="sound_sync_calib.py",
        description="Xlightbox sound-sync calibration: prove whether audio and LED levels line up.",
        epilog=(
            "modes:\n"
            "  pulse     timing of the sound effect against the nominal schedule\n"
            "  envelope  LED brightness vs the app's music envelope (r, lag, RMSE, CSV+PNG)\n"
            "  av        audio vs light offset from mic + camera\n"
            "\n"
            "examples:\n"
            "  %(prog)s --selftest\n"
            "  %(prog)s pulse --adb 3be7a082\n"
            "  %(prog)s pulse --base-url http://192.168.4.1 --roi 240,180,160,120\n"
            "  %(prog)s envelope --adb 3be7a082 --out dist/calib\n"
            "  %(prog)s av --adb 3be7a082 --tap-music --duration 6\n"
        ),
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument("mode", nargs="?", choices=["pulse", "envelope", "av"], help="what to measure")
    parser.add_argument("--selftest", action="store_true", help="run the synthetic analysis tests (no hardware)")
    parser.add_argument("--base-url", default=None,
                        help="direct HTTP board URL (default {})".format(DEFAULT_BASE_URL))
    parser.add_argument("--adb", nargs="?", const=DEFAULT_ADB_SERIAL, default=None,
                        help="run requests as `adb -s SERIAL shell curl` (default serial {})"
                        .format(DEFAULT_ADB_SERIAL))
    parser.add_argument("--camera", type=int, default=0, help="camera index / /dev/videoN (default 0)")
    parser.add_argument("--roi", default=None, help="ROI x,y,w,h; omit to auto-pick the brightest blob")
    parser.add_argument("--fps", type=float, default=60.0, help="requested camera fps (default 60)")
    parser.add_argument("--duration", type=float, default=None,
                        help="seconds to film after the trigger (mode default: fits the pattern)")
    parser.add_argument("--out", default="dist/calib", help="output dir for CSV/PNG/mic WAV (default dist/calib)")
    parser.add_argument("--json", action="store_true", help="print the result as JSON on stdout")
    parser.add_argument("--verbose", action="store_true", help="log commands and camera details to stderr")
    parser.add_argument("--timeout", type=float, default=4.0, help="HTTP timeout in seconds (default 4)")
    parser.add_argument("--brightness", type=int, default=None,
                        help="board brightness for the test (default 100 for pulse/av, 60 for envelope)")
    parser.add_argument("--frame-ms", type=int, default=60, help="sound frameMs for pulse/av (default 60)")
    parser.add_argument("--start-delay", type=int, default=150,
                        help="startDelayMs to test/assume (default 150, same as the app)")
    parser.add_argument("--exposure", type=float, default=None,
                        help="lock manual camera exposure (V4L2 units, e.g. 60); default auto")
    parser.add_argument("--min-contrast", type=float, default=6.0,
                        help="minimum ROI luma contrast 0..255 to call it a signal (default 6)")
    parser.add_argument("--pulses", type=int, default=6, help="pulse mode: number of light pulses (default 6)")
    parser.add_argument("--block-frames", type=int, default=4,
                        help="pulse mode: frames per on/off block (default 4)")
    parser.add_argument("--wav", default=None, help="WAV for envelope/av (default the app's test_song.wav)")
    parser.add_argument("--dynamics", type=int, default=18, help="music dynamics 0..100 (default 18, app default)")
    parser.add_argument("--release", type=int, default=50, help="release ms 10..200 (default 50, app default)")
    parser.add_argument("--lag-frames", type=int, default=10,
                        help="envelope: +-frames searched for the best lag (default 10)")
    parser.add_argument("--tap-music", action="store_true",
                        help="av: open settings via adb and tap the Music button")
    parser.add_argument("--no-tap", action="store_true",
                        help="av: POST the envelope yourself instead of tapping the app")
    parser.add_argument("--no-play", action="store_true",
                        help="av --no-tap: do not aplay the clip locally (play it yourself)")
    parser.add_argument("--keep-dialog", action="store_true",
                        help="av --tap-music: leave the settings dialog open afterwards")
    parser.add_argument("--audio-device", default=None,
                        help="ALSA capture device for arecord (e.g. plughw:0,6 for the DMIC)")
    parser.add_argument("--play-device", default=None,
                        help="ALSA playback device for aplay (default: ALSA default)")
    parser.add_argument("--sample-rate", type=int, default=24000, help="mic sample rate (default 24000)")
    parser.add_argument("--hop-ms", type=float, default=2.0, help="av: envelope hop / lag step in ms (default 2)")
    parser.add_argument("--lag-ms", type=float, default=1000.0,
                        help="av: +-ms searched for the audio/light offset (default 1000)")
    return parser


def default_brightness(mode: str) -> int:
    return 60 if mode == "envelope" else 100


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.selftest:
        return run_selftest(args)
    if not args.mode:
        parser.print_help()
        print("\nerror: pick a mode (pulse, envelope, av) or --selftest", file=sys.stderr)
        return EXIT_ANALYSIS
    if args.base_url and args.adb:
        print("note: both --base-url and --adb given; using the adb transport", file=sys.stderr)
    if args.brightness is None:
        args.brightness = default_brightness(args.mode)
    if args.start_delay < 0 or args.start_delay > 2000:
        print("error: --start-delay must be 0..2000 ms", file=sys.stderr)
        return EXIT_ANALYSIS
    if args.frame_ms not in (20, 40, 60, 80, 100) and args.mode == "pulse":
        print("note: frameMs {} is not one of 20/40/60/80/100".format(args.frame_ms), file=sys.stderr)

    try:
        if args.mode == "pulse":
            result = run_pulse(args)
            text = format_pulse(result)
        elif args.mode == "envelope":
            result = run_envelope(args)
            text = format_envelope(result)
        else:
            result = run_av(args)
            text = format_av(result)
    except ToolError as exc:
        if args.json:
            print(json.dumps({"mode": args.mode, "error": str(exc),
                              "exitCode": exc.exit_code}, ensure_ascii=False, indent=2))
        print("error: {}".format(exc), file=sys.stderr)
        print("", file=sys.stderr)
        print("retry:", file=sys.stderr)
        print(_retry_hint(args), file=sys.stderr)
        return exc.exit_code
    except KeyboardInterrupt:
        print("\ninterrupted", file=sys.stderr)
        return 130

    if args.json:
        print(json.dumps(jnum(result), indent=2, ensure_ascii=False))
        print(text, file=sys.stderr)
    else:
        print(text)
    return EXIT_OK


if __name__ == "__main__":
    sys.exit(main())
