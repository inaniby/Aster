#!/usr/bin/env python3
# device111 semantic bridge inspect judge: any agent can
# read rendering/layout/performance via the bridge.
# hui-perf long list both carriers (debug-bridge):
# hello capabilities -> inspect (rendering/layout/
# performance/snapshot) -> program measureFrames while
# externally dragging the list -> inspect again.
# Gates: capabilities contain inspect/measureFrames;
# carrier matches; layout.nodeCount == snapshot nodes;
# measure frames >= 10 during drag, fps > 0,
# interval/draw distributions present; native
# presentMeasured true, activity presentMeasured false
# (HWUI present not measurable in-process, no fake 0).
# Virtual display only; take the device-judge lock.
# Ports: scrcpy tcp 27311, bridge forward tcp 27407.
import importlib.util, json, os, re, socket, subprocess
import threading, time, zipfile

INBOX = os.path.expanduser("~/phone-verify-inbox/hui-p0")
OUT = os.path.expanduser("~/vd-hui-inspect-111")
os.makedirs(OUT, exist_ok=True)
spec = importlib.util.spec_from_file_location(
    "vd107", os.path.join(INBOX, "vd-settings-107.py"))
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)
PKG = "com.example.hui_perf"
CARRIERS = [
    ("perf-bridge-activity", "activity",
     "hui-perf-bridge-activity-aa2ca2e5.apk",
     "aa2ca2e50d4dbeb4b3be2883ef0e121c6a298dc4f81d3cc5b71f8bcaf749daad"),
    ("perf-bridge-native", "native",
     "hui-perf-bridge-native-b4c304d2.apk",
     "b4c304d2cc37447e4839515bca6424b400fd8bf186f3593df2afc70f996d09c4"),
]


def node_px(snap, ident):
    nodes = m.snap_nodes(snap)
    n = nodes.get(ident) or {}
    vb = n.get("visibleBoundsDp")
    density = snap["snapshot"].get("density") or 2.625
    if not vb or vb[2] <= vb[0] or vb[3] <= vb[1]:
        return None
    return tuple(int(v * density) for v in vb)


def drag(rect, up):
    l, t, r, b = rect
    x = (l + r) // 2
    margin = 90
    y0, y1 = (b - margin, t + margin) if up else (t + margin, b - margin)
    steps = max(4, abs(y1 - y0) // 64)
    m.touch(0, x, y0)
    time.sleep(0.05)
    for i in range(1, steps + 1):
        t0 = time.time()
        m.touch(2, x, int(y0 + (y1 - y0) * i / steps))
        dt = 0.016 - (time.time() - t0)
        if dt > 0:
            time.sleep(dt)
    time.sleep(0.12)
    m.touch(1, x, y1)


def main():
    m.sh("adb", "push", os.path.join(INBOX, "scrcpy-server.jar"),
         "/data/local/tmp/scrcpy-server-hui111.jar")
    m.sh("adb", "forward", "tcp:27311",
         "localabstract:scrcpy_12345811")
    log = open(os.path.join(OUT, "server.log"), "w")
    server = subprocess.Popen(
        ["adb", "shell",
         "CLASSPATH=/data/local/tmp/scrcpy-server-hui111.jar "
         "app_process / com.genymobile.scrcpy.Server 5.1 "
         "log_level=info scid=12345811 tunnel_forward=true "
         "audio=false control=true cleanup=false "
         f"new_display={m.W}x{m.H}/{m.DPI} video_codec=h264 "
         "max_fps=120"], stdout=log, stderr=subprocess.STDOUT)
    time.sleep(3)
    video = None
    for _ in range(40):
        try:
            video = socket.create_connection(("127.0.0.1", 27311), timeout=5)
            break
        except OSError:
            time.sleep(.5)
    m.control = socket.create_connection(("127.0.0.1", 27311), timeout=5)
    video.settimeout(None)
    m.control.settimeout(None)
    m.t0 = time.time()
    threading.Thread(target=m.record_thread, args=(video,), daemon=True).start()
    for _ in range(40):
        time.sleep(.5)
        mm = re.search(r"New display: .*\(id=(\d+)\)",
                       open(os.path.join(OUT, "server.log")).read())
        if mm:
            m.display_id = mm.group(1)
            break
    print("display_id", m.display_id, flush=True)
    results = {}
    try:
        for tag, carrier, fname, want in CARRIERS:
            path = os.path.join(INBOX, fname)
            sha_ok = os.path.exists(path) and m.sha(path) == want
            pkg_ok = False
            if sha_ok:
                with zipfile.ZipFile(path) as z:
                    pkg_ok = PKG.encode() in z.read("AndroidManifest.xml")
            print("==", tag, "sha_ok", sha_ok, "pkg_ok", pkg_ok, flush=True)
            if not (sha_ok and pkg_ok):
                results[tag] = {"sha_ok": sha_ok, "pkg_ok": pkg_ok, "ok": False}
                continue
            inst = m.sh("adb", "install", "-r", path)
            print("install", (inst.stdout + inst.stderr).strip().splitlines()[-1:], flush=True)
            m.adb("logcat -c")
            m.launch(PKG)
            m.bridge_forward(PKG)
            m.bridge_token()
            conn = socket.create_connection(("127.0.0.1", m.BRIDGE_PORT), timeout=5)
            conn.settimeout(30)
            f = conn.makefile("rwb")
            hello = m.bridge_rpc(f, {"type": "hello"})
            insp = m.bridge_rpc(f, {"type": "inspect"})
            json.dump(insp, open(os.path.join(OUT, f"inspect-{tag}-before.json"), "w"),
                      ensure_ascii=False)
            snap0 = {"snapshot": insp["inspect"]["snapshot"]}
            jump = node_px(snap0, "perf.jump")
            if jump:
                m.tap_px((jump[0] + jump[2]) // 2, (jump[1] + jump[3]) // 2, wait=1.0)
            snap_j = m.bridge_rpc(f, {"type": "snapshot"})
            rect = node_px(snap_j, "perf.list")
            # measureFrames in a thread while dragging externally
            holder = {}
            def measure():
                holder["res"] = m.bridge_rpc(f, {
                    "type": "program", "programId": "m111",
                    "deadlineMs": 30000,
                    "steps": [{"op": "measureFrames", "ms": 4000},
                              {"op": "inspect"}]})
            th = threading.Thread(target=measure, daemon=True)
            th.start()
            time.sleep(0.3)
            if rect:
                for seg in range(6):
                    drag(rect, up=(seg % 2 == 0))
                    time.sleep(0.2)
            th.join(timeout=20)
            insp2 = m.bridge_rpc(f, {"type": "inspect"})
            json.dump(insp2, open(os.path.join(OUT, f"inspect-{tag}-after.json"), "w"),
                      ensure_ascii=False)
            res = holder.get("res", {}).get("result", {})
            steps = res.get("steps", [])
            stats = (steps[0].get("detail", {}).get("frameStats", {})
                     if steps else {})
            ins = insp.get("inspect", {})
            checks = {
                "capabilities": "inspect" in hello.get("capabilities", [])
                    and "measureFrames" in hello.get("ops", []),
                "carrier": ins.get("rendering", {}).get("carrier") == carrier,
                "layout_nodes": ins.get("layout", {}).get("nodeCount")
                    == len(ins.get("snapshot", {}).get("nodes", [])) > 0,
                "layout_warnings": "warnings" in ins.get("layout", {}),
                "measure_ok": bool(res.get("ok")) and len(steps) == 2,
                "frames": stats.get("frames", 0) >= 10,
                "fps": stats.get("fps", 0) > 0,
                "interval_dist": bool(stats.get("intervalMs")),
                "draw_dist": bool(stats.get("drawMs")),
                "present_honest": stats.get("presentMeasured") is (carrier == "native"),
            }
            results[tag] = {"sha_ok": True, "pkg_ok": True,
                            "checks": checks,
                            "ok": all(checks.values()),
                            "frameStats": stats,
                            "layout": ins.get("layout"),
                            "rendering": ins.get("rendering")}
            print("INSPECT", tag, json.dumps(
                {"checks": checks, "fps": stats.get("fps"),
                 "frames": stats.get("frames"),
                 "intervalMs": stats.get("intervalMs"),
                 "drawMs": stats.get("drawMs"),
                 "presentMs": stats.get("presentMs"),
                 "verdict": stats.get("verdict")},
                ensure_ascii=False), flush=True)
            conn.close()
            m.adb(f"am force-stop {PKG}")
    finally:
        time.sleep(.6)
        m.stop_rec.set()
        meta = {"session_id": "device111", "package": PKG,
                "display_id": m.display_id, "packets": len(m.packets),
                "results": results,
                "ok": bool(results) and all(r.get("ok") for r in results.values())}
        json.dump(meta, open(os.path.join(OUT, "meta.json"), "w"),
                  ensure_ascii=False)
        print("META", json.dumps({"ok": meta["ok"],
              "tags": {k: v.get("ok") for k, v in results.items()}}), flush=True)
        m.adb(f"am force-stop {PKG}")
        try:
            m.control.close(); video.close()
        except Exception:
            pass
        time.sleep(1)
        server.kill()
        m.sh("adb", "forward", "--remove", "tcp:27311")
        m.sh("adb", "forward", "--remove", f"tcp:{m.BRIDGE_PORT}")
        m.adb("rm -f /data/local/tmp/scrcpy-server-hui111.jar")
        print("scrcpy110 removed:",
              m.adb("ls /data/local/tmp/scrcpy-server-hui111.jar") or "(absent)",
              flush=True)
    print("main_after", m.adb(
        "dumpsys activity activities | grep -m1 topResumedActivity"), flush=True)


if __name__ == "__main__":
    main()
