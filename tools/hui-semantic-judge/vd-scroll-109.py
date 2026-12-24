#!/usr/bin/env python3
# device109 video-judge long-list uniform-scroll sample:
# hui-perf virtual list (1000 items, 56dp) both carriers,
# debug-bridge build, scrcpy virtual-display recording
# max_fps=120. device108 settings short-list fling hit
# the end (dy median 1 downscaled px) so the ghost gate
# was undecidable; here the list is jumped to item 500
# and dragged at constant speed (touch move every ~16ms,
# fixed 64px step = 64 orig px/frame at 60fps render,
# ~18 downscaled px; ~9 if render hits 120fps -- both
# inside the |dy| 8-20 calibration band), alternating
# direction so it stays mid-list and never hits an end.
# No inertia: finger holds still 120ms before each up.
# Mid-drag semantic snapshot (finger down) for the blank
# gate: nodes must exist while ink is checked on host.
# Gates (VIDEO-JUDGE-REPORT.md): cadence median<=16.7ms
# p95<=25 >33.4ms<1%; ghost stationary>0.55 share<=10%
# on |dy|>=8, 0.02<diff<0.15, ink>0.02 frames; blank
# ink<0.01 short flash FAIL, long blank vs snapshot.
# Virtual display only; take the device-judge lock.
# Ports: scrcpy tcp 27309, bridge forward tcp 27407.
import importlib.util, json, os, re, socket, statistics
import subprocess, threading, time, zipfile

INBOX = os.path.expanduser("~/phone-verify-inbox/hui-p0")
OUT = os.path.expanduser("~/vd-hui-scroll-109")
os.makedirs(OUT, exist_ok=True)
spec = importlib.util.spec_from_file_location(
    "vd107", os.path.join(INBOX, "vd-settings-107.py"))
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)
PKG = "com.example.hui_perf"
CARRIERS = [
    ("perf-bridge-activity",
     "hui-perf-bridge-activity-6b80f890.apk",
     "6b80f8906eb109cfa13eadfb31b9f6409c527c19bd834f6df159b7a690a07948"),
    ("perf-bridge-native",
     "hui-perf-bridge-native-7f219603.apk",
     "7f219603aca46ed6a708abef387d2dc8d3dd0462ba9756e1f231f5abb0f0be1c"),
]
STEP_PX = 64        # per move event, ~16ms apart
MOVE_MS = 16
SEGMENTS = 20       # alternating, net zero displacement
RECORD_MIN = 300    # packets per carrier segment


def node_px(snap, ident):
    """visibleBoundsDp edges -> px rect (l,t,r,b)."""
    nodes = m.snap_nodes(snap)
    n = nodes.get(ident) or {}
    vb = n.get("visibleBoundsDp")
    density = snap["snapshot"].get("density") or 2.625
    if not vb or vb[2] <= vb[0] or vb[3] <= vb[1]:
        return None
    return tuple(int(v * density) for v in vb)


def uniform_drag(rect, up, mid_snapshot=None):
    """Constant-speed drag inside the list rect only."""
    l, t, r, b = rect
    x = (l + r) // 2
    margin = 90
    y0, y1 = (b - margin, t + margin) if up \
        else (t + margin, b - margin)
    steps = max(4, abs(y1 - y0) // STEP_PX)
    m.touch(0, x, y0)
    time.sleep(0.05)
    for i in range(1, steps + 1):
        t_start = time.time()
        m.touch(2, x, int(y0 + (y1 - y0) * i / steps))
        if mid_snapshot is not None and i == steps // 2:
            mid_snapshot()  # finger still down, mid-scroll
        dt = MOVE_MS / 1000.0 - (time.time() - t_start)
        if dt > 0:
            time.sleep(dt)
    time.sleep(0.12)  # kill release velocity: no fling
    m.touch(1, x, y1)
    return steps


def cadence(pkts):
    """pts delta stats, garbage/non-monotonic filtered
    (defense layer; record_thread skips session packets
    at the source since device109)."""
    rows = []
    for t, pts, _ in pkts:
        if pts >> 63:
            continue
        v = pts & ((1 << 62) - 1)
        if rows and not (0 < v - rows[-1][1] <= 5_000_000):
            continue
        rows.append((t, v))
    def stats(vals):
        if not vals:
            return None
        vals = sorted(vals)
        return {"n": len(vals),
                "median": round(statistics.median(vals), 2),
                "p95": round(vals[int(len(vals) * 0.95)], 2),
                "max": round(vals[-1], 2),
                "over_33_4_pct": round(
                    100.0 * sum(1 for v in vals if v > 33.4)
                    / len(vals), 2)}
    pts_ms = [(rows[i][1] - rows[i - 1][1]) / 1000.0
              for i in range(1, len(rows))
              if 0 < rows[i][1] - rows[i - 1][1] < 500000]
    return {"packets": len(pkts), "frames": len(rows),
            "pts_delta_ms": stats(pts_ms)}


def main():
    m.sh("adb", "push", os.path.join(INBOX, "scrcpy-server.jar"),
         "/data/local/tmp/scrcpy-server-hui109.jar")
    m.sh("adb", "forward", "tcp:27309",
         "localabstract:scrcpy_12345809")
    log = open(os.path.join(OUT, "server.log"), "w")
    server = subprocess.Popen(
        ["adb", "shell",
         "CLASSPATH=/data/local/tmp/scrcpy-server-hui109.jar "
         "app_process / com.genymobile.scrcpy.Server 5.1 "
         "log_level=info scid=12345809 tunnel_forward=true "
         "audio=false control=true cleanup=false "
         f"new_display={m.W}x{m.H}/{m.DPI} video_codec=h264 "
         "max_fps=120"], stdout=log, stderr=subprocess.STDOUT)
    time.sleep(3)
    video = None
    for _ in range(40):
        try:
            video = socket.create_connection(
                ("127.0.0.1", 27309), timeout=5)
            break
        except OSError:
            time.sleep(.5)
    m.control = socket.create_connection(("127.0.0.1", 27309),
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
            pkg_ok = False
            if sha_ok:
                with zipfile.ZipFile(path) as z:
                    pkg_ok = PKG.encode() in z.read(
                        "AndroidManifest.xml")
            print("==", tag, "sha_ok", sha_ok,
                  "pkg_ok", pkg_ok, flush=True)
            if not (sha_ok and pkg_ok):
                results[tag] = {"sha_ok": sha_ok,
                                "pkg_ok": pkg_ok}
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
            # jump to item 500 so drags stay mid-list
            jump = node_px(snap0, "perf.jump")
            if jump:
                m.tap_px((jump[0] + jump[2]) // 2,
                         (jump[1] + jump[3]) // 2, wait=1.0)
            snap_j = m.bridge_rpc(f, {"type": "snapshot"})
            json.dump(snap_j, open(os.path.join(
                OUT, f"snapshot-{tag}-jump500.json"), "w"),
                ensure_ascii=False)
            rect = node_px(snap_j, "perf.list")
            status = (m.snap_nodes(snap_j).get(
                "perf.status") or {}).get("label")
            print("LIST_RECT", tag, rect, "status", status,
                  flush=True)
            if not rect:
                results[tag] = {"sha_ok": True,
                                "error": "no-perf.list-bounds"}
                conn.close()
                m.adb(f"am force-stop {PKG}")
                continue
            mid = {}
            def mid_snapshot():
                s = m.bridge_rpc(f, {"type": "snapshot"})
                mid["t_ms"] = m.now_ms()
                mid["nodes"] = len(s["snapshot"]["nodes"])
                json.dump(s, open(os.path.join(
                    OUT, f"snapshot-{tag}-mid.json"), "w"),
                    ensure_ascii=False)
            mark = len(m.packets)
            sess_mark = len(m.session_packets)
            t_start = m.now_ms()
            steps = 0
            for seg_i in range(SEGMENTS):
                steps += uniform_drag(
                    rect, up=(seg_i % 2 == 0),
                    mid_snapshot=mid_snapshot
                    if seg_i == SEGMENTS // 2 else None)
                time.sleep(0.25)
            time.sleep(1.0)
            seg = m.packets[mark:]
            snap1 = m.bridge_rpc(f, {"type": "snapshot"})
            json.dump(snap1, open(os.path.join(
                OUT, f"snapshot-{tag}-after.json"), "w"),
                ensure_ascii=False)
            cad = cadence(seg)
            record_ok = len(seg) >= RECORD_MIN
            results[tag] = {
                "sha_ok": True, "pkg_ok": True,
                "list_rect_px": rect,
                "status_after_jump": status,
                "nodes_before": len(
                    snap0["snapshot"]["nodes"]),
                "nodes_mid": mid.get("nodes"),
                "mid_t_ms": mid.get("t_ms"),
                "nodes_after": len(
                    snap1["snapshot"]["nodes"]),
                "drag_steps": steps,
                "window_ms": m.now_ms() - t_start,
                "session_skipped": len(m.session_packets)
                - sess_mark,
                "record_ok": record_ok,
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
        meta = {"session_id": "device109",
                "package": PKG,
                "display_id": m.display_id,
                "started_at": int(m.t0),
                "packets": len(m.packets),
                "session_packets_skipped":
                    len(m.session_packets),
                "results": results,
                "synth": "host: semantic_replay.py synth_record "
                         "(garbage-pts filtered) or ffmpeg "
                         "record.mp4 from stream.h264 + "
                         "frames.jsonl pts, then "
                         "video-judge/video_judge_analyze.py; "
                         "blank vs snapshot-*-mid.json"}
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
        m.sh("adb", "forward", "--remove", "tcp:27309")
        m.sh("adb", "forward", "--remove",
             f"tcp:{m.BRIDGE_PORT}")
        m.adb("rm -f /data/local/tmp/scrcpy-server-hui109.jar")
        print("scrcpy109 removed:",
              m.adb("ls /data/local/tmp/scrcpy-server-hui109.jar")
              or "(absent)", flush=True)
    print("main_after", m.adb(
        "dumpsys activity activities | "
        "grep -m1 topResumedActivity"), flush=True)


if __name__ == "__main__":
    main()
