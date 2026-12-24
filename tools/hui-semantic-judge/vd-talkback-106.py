#!/usr/bin/env python3
# device106 HUI TalkBack judge (host round, NOT yet run
# on device; needs user approval + device-judge lock):
# enable TalkBack, traverse accessibility focus with
# swipe-right gestures on a scrcpy virtual display,
# capture the focused node sequence (text/content-desc
# = what TalkBack speaks) via uiautomator dump, and
# cross-check against the semantic-bridge snapshot
# focusable label order. TalkBack secure settings are
# saved before and restored after, even on failure,
# and restoration is verified. Ports: scrcpy 27306,
# bridge forward 27406. Virtual display only.
import hashlib, json, os, re, socket, struct, subprocess
import threading, time
import xml.etree.ElementTree as ET
import zipfile

W, H, DPI = 1080, 2400, 420
HOME = os.path.expanduser("~")
INBOX = os.path.join(HOME, "phone-verify-inbox", "hui-p0")
OUT = os.path.join(HOME, "vd-hui-talkback-106")
os.makedirs(OUT, exist_ok=True)
control = None
display_id = None
stop_rec = threading.Event()
packets = []
# filled by bundle assembly (sha + manifest precheck,
# device85 lesson); placeholders replaced in pkg106
PKGS = [
 ("hui-settings-bridge-activity-PLACEHOLDER.apk",
  "com.example.hui_settings", "PLACEHOLDER",
  "settings-bridge-activity"),
 ("hui-settings-bridge-native-PLACEHOLDER.apk",
  "com.example.hui_settings", "PLACEHOLDER",
  "settings-bridge-native"),
]
TALKBACK_CANDIDATES = [
 "com.google.android.marvin.talkback/"
 "com.google.android.marvin.talkback.TalkBackService",
]


def sh(*a, **k):
    return subprocess.run(a, capture_output=True, text=True,
                          errors="replace", **k)


def adb(c):
    return sh("adb", "shell", c).stdout.strip()


def sha(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for c in iter(lambda: f.read(1 << 20), b""):
            h.update(c)
    return h.hexdigest()


def recvn(s, n):
    d = b""
    while len(d) < n:
        x = s.recv(n - len(d))
        if not x:
            break
        d += x
    return d


def record_thread(sock):
    recvn(sock, 1)
    recvn(sock, 64)
    recvn(sock, 4)
    hdr = recvn(sock, 12)
    if len(hdr) == 12:
        flags, sw, sh_ = struct.unpack(">III", hdr)
        print("SESSION", hex(flags), sw, sh_, flush=True)
        if flags != 0x80000000:
            pts, size = struct.unpack(">QI", hdr)
            payload = recvn(sock, size)
            if len(payload) == size:
                packets.append(payload)
    while not stop_rec.is_set():
        hdr = recvn(sock, 12)
        if len(hdr) < 12:
            break
        pts, size = struct.unpack(">QI", hdr)
        payload = recvn(sock, size)
        if len(payload) < size:
            break
        packets.append(payload)


def touch(action, x, y):
    control.sendall(struct.pack(
        ">BBQIIHHHII", 2, action, 0, int(x), int(y), W, H,
        0xFFFF if action != 1 else 0, 0, 0))


def swipe_right():
    # TalkBack next-item gesture: one-finger swipe right
    y, x0, x1 = H // 2, int(W * 0.2), int(W * 0.8)
    touch(0, x0, y)
    for i in range(1, 9):
        time.sleep(.03)
        touch(2, x0 + (x1 - x0) * i // 8, y)
    touch(1, x1, y)
    time.sleep(1.2)


def dump_nodes(pkg):
    for attempt in range(10):
        adb("rm -f /sdcard/wd106.xml")
        out = adb(f"uiautomator dump --display {display_id} "
                  "/sdcard/wd106.xml")
        if "dumped to" not in out:
            time.sleep(1.0)
            continue
        xml = adb("cat /sdcard/wd106.xml")
        if f'package="{pkg}"' in xml:
            return list(ET.fromstring(xml).iter("node"))
        time.sleep(1.0)
    return []


def focused_stop(nodes):
    # TalkBack focus surfaces in dump as focused=true on
    # the virtual node (accessibility focus sync, B8);
    # record every candidate so a口径 miss is visible
    # in the log instead of silently passing.
    cands = [n for n in nodes
             if n.get("focused") == "true"
             and (n.get("text") or n.get("content-desc"))]
    if not cands:
        return None
    n = cands[0]
    return {"text": n.get("text") or "",
            "desc": n.get("content-desc") or "",
            "class": n.get("class") or "",
            "bounds": n.get("bounds") or "",
            "checkable": n.get("checkable"),
            "checked": n.get("checked")}


BRIDGE_PORT = 27406
BRIDGE_TOKEN = None


def bridge_snapshot(pkg):
    global BRIDGE_TOKEN
    sh("adb", "forward", "--remove", f"tcp:{BRIDGE_PORT}")
    sh("adb", "forward", f"tcp:{BRIDGE_PORT}",
       f"localabstract:hui-bridge-{pkg}")
    for _ in range(20):
        out = sh("adb", "logcat", "-d").stdout
        toks = [ln.rsplit("hui bridge token=", 1)[1].strip()
                for ln in out.splitlines()
                if "hui bridge token=" in ln]
        if toks:
            BRIDGE_TOKEN = toks[-1]
            break
        time.sleep(0.5)
    conn = socket.create_connection(("127.0.0.1", BRIDGE_PORT),
                                    timeout=5)
    f = conn.makefile("rwb")
    for obj in ({"type": "hello"}, {"type": "snapshot"}):
        obj = dict(obj, token=BRIDGE_TOKEN)
        f.write((json.dumps(obj) + "\n").encode())
        f.flush()
        resp = json.loads(f.readline().decode())
    f.close()
    conn.close()
    sh("adb", "forward", "--remove", f"tcp:{BRIDGE_PORT}")
    return resp["snapshot"]["nodes"]


def expected_labels(nodes):
    out = []
    for n in nodes:
        acts = n.get("actions") or []
        if ("focus" in acts or "tap" in acts) \
                and (n.get("label") or "") \
                and "visible" in (n.get("state") or []):
            out.append(n["label"])
    return out


def find_talkback():
    listing = adb("cmd package query-services --components "
                  "-a android.accessibilityservice."
                  "AccessibilityService")
    print("A11Y_SERVICES", listing[:800], flush=True)
    for cand in TALKBACK_CANDIDATES:
        if cand.split("/")[0] in listing:
            return cand
    for line in listing.splitlines():
        if "talkback" in line.lower():
            return line.strip()
    return None


def judge_carrier(entry, tb):
    fname, pkg, want, tag = entry
    res = {"carrier": tag}
    path = os.path.join(INBOX, fname)
    res["sha_ok"] = os.path.exists(path) and sha(path) == want
    print("==", tag, "sha_ok", res["sha_ok"], flush=True)
    if not res["sha_ok"]:
        return res
    with zipfile.ZipFile(path) as z:
        res["pkg_in_manifest"] = pkg.encode() in \
            z.read("AndroidManifest.xml")
    if not res["pkg_in_manifest"]:
        return res
    inst = sh("adb", "install", "-r", path)
    res["install"] = (inst.stdout + inst.stderr).strip() \
        .splitlines()[-1:]
    adb("logcat -c")
    adb("logcat -b crash -c")
    adb(f"am force-stop {pkg}")
    time.sleep(.5)
    adb(f"am start -W --display {display_id} "
        f"-n {pkg}/.TieDirectActivity")
    time.sleep(3)
    nodes = bridge_snapshot(pkg)
    expected = expected_labels(nodes)
    res["expected_labels"] = expected
    slider = [n for n in nodes
              if n.get("identifier") == "settings.volume"]
    res["slider_label"] = slider[0].get("label") \
        if slider else None
    print("EXPECTED", tag, expected, flush=True)
    print("SLIDER_LABEL", tag, res["slider_label"],
          flush=True)
    dump = dump_nodes(pkg)
    descs = [n.get("content-desc") or "" for n in dump]
    res["dump_desc_has_slider"] = any(
        "音量" in d for d in descs)
    res["dump_nodes"] = len(dump)
    stops = []
    for i in range(40):
        swipe_right()
        stop = focused_stop(dump_nodes(pkg))
        print("STOP", tag, i, stop, flush=True)
        if stop:
            stops.append(stop)
        if len(stops) >= 3 and \
                stops[-1] == stops[-2] == stops[-3]:
            break
    res["stops"] = stops
    spoken = [s["desc"] or s["text"] for s in stops]
    res["spoken"] = spoken
    distinct = []
    for s in spoken:
        if s and (not distinct or distinct[-1] != s):
            distinct.append(s)
    res["distinct_stops"] = distinct
    # traversal order must be a subsequence of the
    # semantic focusable label order (skips/repeats ok,
    # reordering is not)
    idx = 0
    ordered = True
    for s in distinct:
        found = False
        while idx < len(expected):
            if expected[idx] == s or s.startswith(
                    expected[idx]):
                found = True
                idx += 1
                break
            idx += 1
        if not found:
            ordered = False
            break
    res["ordered"] = ordered
    res["empty_stops"] = sum(
        1 for s in stops if not s["desc"] and not s["text"])
    raw = sh("adb", "logcat", "-d").stdout
    res["utterance_log_lines"] = [
        l[-200:] for l in raw.splitlines()
        if "talkback" in l.lower()
        and ("utterance" in l.lower()
             or "speak" in l.lower())][:20]
    res["anr"] = [l[-160:] for l in raw.splitlines()
                  if "Input dispatching timed out" in l
                  and pkg in l][:4]
    crash = sh("adb", "logcat", "-b", "crash", "-d").stdout
    res["crash"] = [l for l in crash.splitlines()
                    if ("FATAL EXCEPTION" in l
                        or "SIGSEGV" in l)
                    and pkg in l][:8]
    res["pass"] = bool(
        res["slider_label"] == "音量"
        and res["dump_desc_has_slider"]
        and len(distinct) >= 8
        and ordered
        and res["empty_stops"] == 0
        and not res["anr"] and not res["crash"])
    print("RESULT", tag, json.dumps(
        {k: v for k, v in res.items() if k != "stops"},
        ensure_ascii=False), flush=True)
    adb(f"am force-stop {pkg}")
    return res


def main():
    global control, display_id
    tb = find_talkback()
    print("TALKBACK", tb, flush=True)
    if not tb:
        print("VERDICT FAIL talkback-not-found", flush=True)
        return
    orig_services = adb(
        "settings get secure enabled_accessibility_services")
    orig_enabled = adb(
        "settings get secure accessibility_enabled")
    print("A11Y_ORIG", orig_services, orig_enabled,
          flush=True)
    sh("adb", "push", os.path.join(INBOX, "scrcpy-server.jar"),
       "/data/local/tmp/scrcpy-server-hui106.jar")
    sh("adb", "forward", "tcp:27306",
       "localabstract:scrcpy_12345806")
    log = open(os.path.join(OUT, "server.log"), "w")
    server = subprocess.Popen(
        ["adb", "shell",
         "CLASSPATH=/data/local/tmp/scrcpy-server-hui106.jar "
         "app_process / com.genymobile.scrcpy.Server 5.1 "
         "log_level=info scid=12345806 tunnel_forward=true "
         "audio=false control=true cleanup=false "
         f"new_display={W}x{H}/{DPI} video_codec=h264 "
         "max_fps=60"],
        stdout=log, stderr=subprocess.STDOUT)
    time.sleep(3)
    video = None
    for _ in range(40):
        try:
            video = socket.create_connection(
                ("127.0.0.1", 27306), timeout=5)
            break
        except OSError:
            time.sleep(.5)
    control = socket.create_connection(("127.0.0.1", 27306),
                                       timeout=5)
    threading.Thread(target=record_thread, args=(video,),
                     daemon=True).start()
    for _ in range(40):
        time.sleep(.5)
        m = re.search(r"New display: .*\(id=(\d+)\)",
                      open(os.path.join(
                          OUT, "server.log")).read())
        if m:
            display_id = m.group(1)
            break
    print("display_id", display_id, flush=True)
    results = []
    try:
        # enable TalkBack (whole-device service: lock +
        # approval required; restored in finally)
        adb(f"settings put secure "
            f"enabled_accessibility_services {tb}")
        adb("settings put secure accessibility_enabled 1")
        time.sleep(3)
        print("A11Y_ON", adb(
            "settings get secure "
            "enabled_accessibility_services"), flush=True)
        for e in PKGS:
            results.append(judge_carrier(e, tb))
    except Exception:
        import traceback
        traceback.print_exc()
    finally:
        # restore TalkBack settings exactly, verify
        if orig_services in ("null", ""):
            adb("settings delete secure "
                "enabled_accessibility_services")
        else:
            adb(f"settings put secure "
                f"enabled_accessibility_services "
                f"{orig_services}")
        if orig_enabled in ("null", ""):
            adb("settings delete secure accessibility_enabled")
        else:
            adb(f"settings put secure accessibility_enabled "
                f"{orig_enabled}")
        time.sleep(2)
        now_s = adb("settings get secure "
                    "enabled_accessibility_services")
        now_e = adb("settings get secure accessibility_enabled")
        restored = (now_s == orig_services
                    and now_e == orig_enabled)
        print("A11Y_RESTORED", restored, now_s, now_e,
              flush=True)
        stop_rec.set()
        try:
            control.close()
            video.close()
        except Exception:
            pass
        time.sleep(1)
        server.kill()
        sh("adb", "forward", "--remove", "tcp:27306")
        adb("rm -f /data/local/tmp/scrcpy-server-hui106.jar")
        print("scrcpy106 removed:",
              adb("ls /data/local/tmp/"
                  "scrcpy-server-hui106.jar")
              or "(absent)", flush=True)
    verdict = {r["carrier"]: {
        "pass": r.get("pass"),
        "slider_label": r.get("slider_label"),
        "distinct_stops": r.get("distinct_stops"),
        "ordered": r.get("ordered"),
        "empty_stops": r.get("empty_stops"),
        "utterance_log_count": len(
            r.get("utterance_log_lines") or []),
        "anr": r.get("anr"), "crash": r.get("crash")}
        for r in results}
    meta = {"session_id": "device106",
            "result": "PASS" if results and all(
                r.get("pass") for r in results)
            and restored else "FAIL",
            "packets": len(packets),
            "a11y_restored": restored}
    json.dump(meta, open(os.path.join(OUT, "meta.json"), "w"),
              ensure_ascii=False)
    json.dump(results, open(os.path.join(
        OUT, "talkback.json"), "w", encoding="utf-8"),
        ensure_ascii=False)
    print("VERDICT", json.dumps(verdict, ensure_ascii=False),
          flush=True)
    print("META", meta, flush=True)


if __name__ == "__main__":
    main()
