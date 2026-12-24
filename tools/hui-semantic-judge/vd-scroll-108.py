#!/usr/bin/env python3
# device108 video-judge scroll sample: scripted flings on
# the settings page (both carriers, debug-bridge build)
# under scrcpy virtual-display recording, to (a) verify
# capture cadence after the session-packet pts fix
# (device104b) and (b) collect a clean-scroll sample for
# the judder/ghost/blank gates calibrated in
# VIDEO-JUDGE-REPORT.md. Semantic snapshot before/after
# each carrier for blank-vs-empty-region adjudication.
# Virtual display only; take the device-judge lock.
# Ports: scrcpy tcp 27308, bridge forward tcp 27407.
import importlib.util, json, os, re, socket, statistics
import subprocess, threading, time

INBOX = os.path.expanduser("~/phone-verify-inbox/hui-p0")
OUT = os.path.expanduser("~/vd-hui-scroll-108")
os.makedirs(OUT, exist_ok=True)
spec = importlib.util.spec_from_file_location(
    "vd107", os.path.join(INBOX, "vd-settings-107.py"))
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)
PKG = "com.example.hui_settings"
CARRIERS = [
    ("settings-bridge-activity",
     "hui-settings-bridge-activity-618315d6.apk",
     "618315d67b2469ecc7ea897f7f01d95bdcd8bacb9adba41343683af38e005958"),
    ("settings-bridge-native",
     "hui-settings-bridge-native-f0374dcb.apk",
     "f0374dcbbb9a23a25f36996eff9b38a0edd07747f2b4cb087eac05edf1f29a90"),
]


def fling(up=True):
    """Fast swipe with release velocity (inertia scroll)."""
    x = m.W // 2
    y0, y1 = (int(m.H * 0.80), int(m.H * 0.30)) if up \
        else (int(m.H * 0.30), int(m.H * 0.80))
    m.touch(0, x, y0)
    steps = 10
    for i in range(1, steps + 1):
        time.sleep(0.012)
        # ease-out spacing: fast start, still moving at up
        frac = 1 - (1 - i / steps) ** 1.6
        m.touch(2, x, int(y0 + (y1 - y0) * frac))
    m.touch(1, x, y1)


def cadence(pkts):
    """pts/arrival delta stats for non-config packets."""
    rows = [(t, pts & ((1 << 62) - 1))
            for t, pts, _ in pkts if not (pts >> 63)]
    def stats(vals):
        if not vals:
            return None
        vals = sorted(vals)
        return {"n": len(vals),
                "median": round(statistics.median(vals), 2),
                "p95": round(vals[int(len(vals) * 0.95)], 2),
                "max": round(vals[-1], 2)}
    pts_ms = [(rows[i][1] - rows[i - 1][1]) / 1000.0
              for i in range(1, len(rows))
              if 0 < rows[i][1] - rows[i - 1][1] < 500000]
    arr_ms = [rows[i][0] - rows[i - 1][0]
              for i in range(1, len(rows))
              if 0 < rows[i][0] - rows[i - 1][0] < 500]
    return {"packets": len(pkts), "frames": len(rows),
            "pts_delta_ms": stats(pts_ms),
            "arrival_delta_ms": stats(arr_ms)}


def main():
    m.sh("adb", "push", os.path.join(INBOX, "scrcpy-server.jar"),
         "/data/local/tmp/scrcpy-server-hui108.jar")
    m.sh("adb", "forward", "tcp:27308",
         "localabstract:scrcpy_12345808")
    log = open(os.path.join(OUT, "server.log"), "w")
    server = subprocess.Popen(
        ["adb", "shell",
         "CLASSPATH=/data/local/tmp/scrcpy-server-hui108.jar "
         "app_process / com.genymobile.scrcpy.Server 5.1 "
         "log_level=info scid=12345808 tunnel_forward=true "
         "audio=false control=true cleanup=false "
         f"new_display={m.W}x{m.H}/{m.DPI} video_codec=h264 "
         "max_fps=120"], stdout=log, stderr=subprocess.STDOUT)
    time.sleep(3)
    video = None
    for _ in range(40):
        try:
            video = socket.create_connection(
                ("127.0.0.1", 27308), timeout=5)
            break
        except OSError:
            time.sleep(.5)
    m.control = socket.create_connection(("127.0.0.1", 27308),
                                         timeout=5)
    video.settimeout(None)
    m.control.settimeout(None)
    m.t0 = time.time()
    threading.Thread(target=m.record_thread, args=(video,),
                     daemon=True).start()
    for _ in range(40):
        time.sleep(.5)
        mm = re.search(r"New display: .*\(id=(\d+)\)",
                       open(os.path.join(
                           OUT, "server.log")).read())
        if mm:
            m.display_id = mm.group(1)
            break
    print("display_id", m.display_id, flush=True)
    results = {}
    try:
        for tag, fname, want in CARRIERS:
            path = os.path.join(INBOX, fname)
            sha_ok = os.path.exists(path) and m.sha(path) == want
            print("==", tag, "sha_ok", sha_ok, flush=True)
            if not sha_ok:
                results[tag] = {"sha_ok": False}
                continue
            inst = m.sh("adb", "install", "-r", path)
            print("install", (inst.stdout + inst.stderr)
                  .strip().splitlines()[-1:], flush=True)
            m.adb("logcat -c")
            m.launch(PKG)
            m.bridge_forward(PKG)
            m.bridge_token()
            conn = socket.create_connection(
                ("127.0.0.1", m.BRIDGE_PORT), timeout=5)
            conn.settimeout(20)
            f = conn.makefile("rwb")
            m.bridge_rpc(f, {"type": "hello"})
            snap0 = m.bridge_rpc(f, {"type": "snapshot"})
            json.dump(snap0, open(os.path.join(
                OUT, f"snapshot-{tag}-before.json"), "w"),
                ensure_ascii=False)
            mark = len(m.packets)
            t_start = m.now_ms()
            for i in range(6):
                fling(up=True)
                time.sleep(1.2)
            for i in range(3):
                fling(up=False)
                time.sleep(1.2)
            time.sleep(1.0)
            seg = m.packets[mark:]
            snap1 = m.bridge_rpc(f, {"type": "snapshot"})
            json.dump(snap1, open(os.path.join(
                OUT, f"snapshot-{tag}-after.json"), "w"),
                ensure_ascii=False)
            cad = cadence(seg)
            results[tag] = {
                "sha_ok": True,
                "nodes_before": len(
                    snap0["snapshot"]["nodes"]),
                "nodes_after": len(snap1["snapshot"]["nodes"]),
                "window_ms": m.now_ms() - t_start,
                "cadence": cad}
            print("SCROLL", tag,
                  json.dumps(results[tag], ensure_ascii=False),
                  flush=True)
            conn.close()
            m.adb(f"am force-stop {PKG}")
    finally:
        time.sleep(.6)
        m.stop_rec.set()
        with open(os.path.join(OUT, "stream.h264"), "wb") as fh:
            for _, _, payload in m.packets:
                fh.write(payload)
        with open(os.path.join(OUT, "frames.jsonl"), "w") as fh:
            for t_ms, pts, payload in m.packets:
                config = bool(pts >> 63)
                fh.write(json.dumps({
                    "t_ms": t_ms,
                    "pts_us": None if config
                    else pts & ((1 << 62) - 1),
                    "size": len(payload),
                    "config": config}) + "\n")
        meta = {"session_id": "device108",
                "package": PKG,
                "display_id": m.display_id,
                "started_at": int(m.t0),
                "packets": len(m.packets),
                "results": results,
                "synth": "host: ffmpeg record.mp4 from "
                         "stream.h264 + frames.jsonl pts, "
                         "then video-judge/"
                         "video_judge_analyze.py"}
        json.dump(meta, open(os.path.join(OUT, "meta.json"),
                             "w"), ensure_ascii=False)
        print("STREAM_SAVED", len(m.packets),
              json.dumps(results, ensure_ascii=False),
              flush=True)
        m.adb(f"am force-stop {PKG}")
        try:
            m.control.close()
            video.close()
        except Exception:
            pass
        time.sleep(1)
        server.kill()
        m.sh("adb", "forward", "--remove", "tcp:27308")
        m.sh("adb", "forward", "--remove",
             f"tcp:{m.BRIDGE_PORT}")
        m.adb("rm -f /data/local/tmp/scrcpy-server-hui108.jar")
        print("scrcpy108 removed:",
              m.adb("ls /data/local/tmp/scrcpy-server-hui108.jar")
              or "(absent)", flush=True)
    print("main_after", m.adb(
        "dumpsys activity activities | "
        "grep -m1 topResumedActivity"), flush=True)


if __name__ == "__main__":
    main()
