#!/usr/bin/env python3
# device107 HUI semantic bridge frame-drive judge: settings page
# dual-run (semantic bridge vs legacy uiautomator/pixel)
# with the same assertion set, plus scrcpy real-record
# stream + actions/semantic/frames jsonl for host-side
# semantic-replay/record mp4 synthesis
# (semantic_replay.py, SB B1). Settings debug-bridge
# package both carriers + settings formal both carriers
# (zero-injection对照). Package-name precheck (device85):
# sha + manifest package assertion before install.
# Ports: scrcpy tcp 27307, bridge forward tcp 27407.
# Frame-drive evidence (device107): sleep program must
# yield the UI thread -- frames log line present with
# many frames, wall time covers the sleep, and a real
# touch injected mid-sleep is processed before the
# program ends (status label changes). Old sync build
# has no frames log and blocks the touch until program
# end, so FRAME_OK cannot pass on it.
# Virtual display only, never main screen; take the
# device-judge lock for the whole round (install/IME).
#
# Skill + assertions are read from the judge bundle:
#   skills/hui-settings-full.skill.json, assertions.json
# Semantic steps use identifier hard location only.
# Legacy steps locate by uiautomator text/content-desc
# and tap bounds centers, scrolling to find targets:
# that is the old channel being compared, kept one round
# as对照 (PLAN S5), not a product path.
import hashlib, json, math, os, re, socket, statistics
import struct, subprocess, threading, time
import xml.etree.ElementTree as ET
import zipfile

W, H, DPI = 1080, 2400, 420
HOME = os.path.expanduser("~")
INBOX = os.path.join(HOME, "phone-verify-inbox", "hui-p0")
OUT = os.path.join(HOME, "vd-hui-settings-107d")
os.makedirs(OUT, exist_ok=True)
packets = []
t0 = time.time()
stop_rec = threading.Event()
control = None
display_id = None
PKGS = [
 ("hui-settings-bridge-activity-618315d6.apk",
  "com.example.hui_settings", "618315d67b2469ecc7ea897f7f01d95bdcd8bacb9adba41343683af38e005958",
  "settings-bridge-activity"),
 ("hui-settings-bridge-native-f0374dcb.apk",
  "com.example.hui_settings", "f0374dcbbb9a23a25f36996eff9b38a0edd07747f2b4cb087eac05edf1f29a90",
  "settings-bridge-native"),
 ("hui-settings-formal-activity-18c470a9.apk",
  "com.example.hui_settings", "18c470a99780abfa27eb6e75896dad1d3d37aed34f2234bd1ff01accc1537843",
  "settings-formal-activity"),
 ("hui-settings-formal-native-4e0b0803.apk",
  "com.example.hui_settings", "4e0b0803f3246ca20d6559211606b83ad49eea02037f4458a6dce82115645aac",
  "settings-formal-native"),
]
ADBD_ORIG = None
ACTIONS = []          # actions.jsonl rows (both channels)
SEMANTIC = []         # semantic.jsonl rows
SEQ = [0]


def now_ms():
    return int((time.time() - t0) * 1000)


def log_action(channel, carrier, kind, target, result,
               expect=None, actual=None, ms=None):
    row = {"seq": SEQ[0], "t_ms": now_ms(), "channel": channel,
           "carrier": carrier, "kind": kind, "target": target,
           "result": result}
    SEQ[0] += 1
    if expect is not None:
        row["expect"] = expect
    if actual is not None:
        row["actual"] = actual
    if ms is not None:
        row["ms"] = round(ms, 1)
    ACTIONS.append(row)
    return row


def sh(*a, **k):
    return subprocess.run(a, capture_output=True, text=True,
                          errors="replace", **k)


def adb(c):
    return sh("adb", "shell", c).stdout.strip()


def recvn(s, n):
    d = b""
    while len(d) < n:
        x = s.recv(n - len(d))
        if not x:
            break
        d += x
    return d


session_packets = []  # (t_ms, width, height) skipped


def session_dims(hdr):
    """(width, height) if hdr is a scrcpy session packet.

    Session packet: 12 bytes flags=0x80000000, width,
    height; re-sent mid-stream on carrier switch / size
    change (device108: 3 garbage pts in frames.jsonl
    because only the stream-head one was consumed).
    Frame header is pts u64 + size u32: pts bit63 =
    config, bit62 = keyframe, bits61..0 = pts_us, so a
    config packet's first u32 is 0x80000000 |
    (pts_us >> 32 & 0x3fffffff). It equals the session
    flags exactly only when pts_us < 2^32 (~71 min of
    uptime; scrcpy pts is uptime-based and far past
    that), and then width would be pts_us low bits and
    height the payload size. The even/plausible size
    check keeps even that corner from eating a config
    packet unless pts_us mod 2^32 is a plausible even
    width and the config payload is exactly a plausible
    even height.
    """
    if len(hdr) < 12:
        return None
    flags, sw, sh_ = struct.unpack(">III", hdr)
    if flags != 0x80000000:
        return None
    if not (16 <= sw <= 8192 and 16 <= sh_ <= 8192
            and sw % 2 == 0 and sh_ % 2 == 0):
        return None
    return sw, sh_


def record_thread(sock):
    recvn(sock, 1)
    recvn(sock, 64)
    recvn(sock, 4)
    while not stop_rec.is_set():
        hdr = recvn(sock, 12)
        if len(hdr) < 12:
            break
        dims = session_dims(hdr)
        if dims is not None:
            session_packets.append((now_ms(),) + dims)
            print("SESSION", dims[0], dims[1],
                  "skipped", len(session_packets),
                  flush=True)
            continue
        pts, size = struct.unpack(">QI", hdr)
        payload = recvn(sock, size)
        if len(payload) < size:
            break
        # scrcpy pts: microseconds, config packet high bit
        packets.append((now_ms(), pts, payload))


def touch(action, x, y):
    control.sendall(struct.pack(
        ">BBQIIHHHII", 2, action, 0, int(x), int(y), W, H,
        0xFFFF if action != 1 else 0, 0, 0))


def tap_px(x, y, wait=1.0):
    touch(0, x, y)
    time.sleep(.12)
    touch(1, x, y)
    time.sleep(wait)


def swipe_up():
    x, y0, y1 = W // 2, int(H * 0.78), int(H * 0.35)
    touch(0, x, y0)
    for i in range(1, 9):
        time.sleep(.04)
        touch(2, x, y0 + (y1 - y0) * i // 8)
    touch(1, x, y1)
    time.sleep(1.0)


def sha(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for c in iter(lambda: f.read(1 << 20), b""):
            h.update(c)
    return h.hexdigest()


def launch(pkg):
    adb(f"am force-stop {pkg}")
    time.sleep(.5)
    out = adb(f"am start -W --display {display_id} "
              f"-n {pkg}/.TieDirectActivity")
    lines = [l for l in out.splitlines()
             if "TotalTime" in l or "Error" in l]
    time.sleep(3)
    pid = adb(f"pidof {pkg}")
    print("launch", lines, "pid", pid, flush=True)
    return lines, pid


def close_ime_if_shown(tag):
    # device104 first round: blind BACK on the virtual
    # display exited the app to the launcher when the
    # shown IME belonged to the main screen (global
    # mInputShown), so every legacy dump read the
    # launcher package. Never send BACK here; legacy
    # taps use dump bounds under whatever inset applies.
    if "mInputShown=true" in adb("dumpsys input_method"):
        print("IME_SHOWN_KEEP", tag, flush=True)


def dump_nodes(tag, pkg):
    for attempt in range(10):
        adb("rm -f /sdcard/wd104.xml")
        out = adb(f"uiautomator dump --display {display_id} "
                  "/sdcard/wd104.xml")
        if "dumped to" not in out:
            print("DUMP_FAIL", tag, attempt, out[:160],
                  flush=True)
            time.sleep(1.0)
            continue
        xml = adb("cat /sdcard/wd104.xml")
        if f'package="{pkg}"' in xml:
            return list(ET.fromstring(xml).iter("node"))
        print("DUMP_WRONG_PKG", tag, attempt, flush=True)
        time.sleep(1.0)
    return []


def node_bounds(n):
    m = re.match(r"\[(-?\d+),(-?\d+)\]\[(-?\d+),(-?\d+)\]",
                 (n.get("bounds") or "") if n is not None else "")
    return tuple(int(m.group(i)) for i in range(1, 5)) if m else None


def node_texts(n):
    return [n.get("text") or "", n.get("content-desc") or ""]


def find_exact(nodes, text):
    for n in nodes:
        if text in node_texts(n):
            return n
    return None


def find_contains(nodes, frag):
    for n in nodes:
        if any(frag in t for t in node_texts(n)):
            return n
    return None


def status_of(nodes):
    prefixes = ("姓名：", "主题：", "城市：", "通知：", "外观：",
                "深色模式：", "音量：", "范围索引：", "页签索引：",
                "条目索引：", "对话框：", "提示条：", "底栏索引：",
                "就绪")
    for n in nodes:
        for t in node_texts(n):
            if t.startswith(prefixes):
                return t
    return None


# ---------------- semantic channel ----------------

BRIDGE_PORT = 27407


def bridge_forward(pkg):
    sh("adb", "forward", "--remove", f"tcp:{BRIDGE_PORT}")
    out = sh("adb", "forward", f"tcp:{BRIDGE_PORT}",
             f"localabstract:hui-bridge-{pkg}")
    print("BRIDGE_FORWARD", pkg,
          (out.stdout + out.stderr).strip(), flush=True)


BRIDGE_TOKEN = None


def bridge_token():
    global BRIDGE_TOKEN
    for attempt in range(20):
        out = sh("adb", "logcat", "-d").stdout
        toks = [ln.rsplit("hui bridge token=", 1)[1].strip()
                for ln in out.splitlines()
                if "hui bridge token=" in ln]
        if toks:
            BRIDGE_TOKEN = toks[-1].split()[0]
            print("BRIDGE_TOKEN_LEN", len(BRIDGE_TOKEN),
                  flush=True)
            return BRIDGE_TOKEN
        time.sleep(0.5)
    raise RuntimeError("BRIDGE_TOKEN_NOT_IN_LOGCAT")


def bridge_rpc(f, obj, auth=True):
    if auth and BRIDGE_TOKEN and "token" not in obj:
        obj = dict(obj, token=BRIDGE_TOKEN)
    f.write((json.dumps(obj, ensure_ascii=False) + "\n")
            .encode("utf-8"))
    f.flush()
    line = f.readline()
    if not line:
        raise RuntimeError("BRIDGE_EOF")
    return json.loads(line.decode("utf-8"))


def subst(obj, params):
    if isinstance(obj, str):
        for k, v in params.items():
            obj = obj.replace("{{" + k + "}}", str(v))
        return obj
    if isinstance(obj, list):
        return [subst(x, params) for x in obj]
    if isinstance(obj, dict):
        return {k: subst(v, params) for k, v in obj.items()}
    return obj


def snap_nodes(snap):
    return {n.get("identifier"): n
            for n in snap["snapshot"]["nodes"]
            if n.get("identifier")}



def frame_evidence(f, tag):
    """device107: program sleep must not block UI thread.

    Runs sleep(1200)+assertNode in a thread; mid-sleep
    injects a real touch on the bottom bar third tab
    (settings.bottom#2, always visible). Pass requires:
    program ok, wall >= 1100ms (sleep really elapsed),
    logcat frames line frames>=20 and elapsedMs>=1000
    (per-frame continuation, absent in old sync build),
    and status label changed by the touch before the
    program returned (input processed mid-program).
    """
    snap = bridge_rpc(f, {"type": "snapshot"})
    nodes = snap_nodes(snap)
    density = snap["snapshot"].get("density") or 2.625
    content_offset = snap["snapshot"].get("contentOffset")
    status_before = (nodes.get("settings.status") or {}).get(
        "label")
    tab = nodes.get("settings.bottom#2") or {}
    vb = tab.get("visibleBoundsDp") or tab.get("boundsDp")
    if not vb or vb[2] <= vb[0] or vb[3] <= vb[1]:
        print("FRAME", tag, "no visible bottom#2", vb,
              flush=True)
        return {"frame_ok": False, "reason": "no-tab-bounds"}
    cx = int((vb[0] + vb[2]) / 2 * density)
    cy = int((vb[1] + vb[3]) / 2 * density)
    adb("logcat -c")
    holder = {}

    def run_program():
        t_start = time.time()
        holder["prog"] = bridge_rpc(f, {
            "type": "program",
            "programId": f"vd107-{tag}-frame",
            "deadlineMs": 30000,
            "steps": [{"op": "sleep", "ms": 1200},
                      {"op": "assertNode",
                       "selector": {
                           "identifier": "settings.dark"}}]})
        holder["wall_ms"] = (time.time() - t_start) * 1000

    th = threading.Thread(target=run_program)
    th.start()
    time.sleep(0.45)
    tap_px(cx, cy, wait=0.15)
    th.join(timeout=20)
    prog = holder.get("prog", {})
    result = prog.get("result", {})
    after = bridge_rpc(f, {"type": "snapshot"})
    status_after = (snap_nodes(after).get("settings.status")
                    or {}).get("label")
    frames = elapsed = None
    for ln in sh("adb", "logcat", "-d").stdout.splitlines():
        m = re.search(
            r"hui bridge program frames=(\d+) "
            r"elapsedMs=(\d+)", ln)
        if m:
            frames, elapsed = int(m.group(1)), int(m.group(2))
    touch_processed = (status_after is not None
                       and status_after != status_before
                       and "底栏索引" in status_after)
    frame_ok = bool(result.get("ok")
                    and holder.get("wall_ms", 0) >= 1100
                    and frames is not None and frames >= 20
                    and elapsed is not None and elapsed >= 1000
                    and touch_processed
                    and density > 1.5
                    and isinstance(content_offset, list)
                    and 0 <= cx < W and 0 <= cy < H)
    out = {"frame_ok": frame_ok,
           "program_ok": bool(result.get("ok")),
           "wall_ms": round(holder.get("wall_ms", 0), 1),
           "frames": frames, "elapsed_ms": elapsed,
           "status_before": status_before,
           "status_after": status_after,
           "touch_processed": touch_processed,
           "tap_px": [cx, cy], "density": density,
           "content_offset": content_offset,
           "tab_bounds_px": tab.get("bounds")}
    print("FRAME", tag, json.dumps(out, ensure_ascii=False),
          flush=True)
    print("FRAME_OK", tag, frame_ok, flush=True)
    return out


def semantic_run(tag, pkg, skill):
    params = {k: v["default"]
              for k, v in skill["params"].items()}
    bridge_forward(pkg)
    bridge_token()
    conn = f = None
    for attempt in range(20):
        try:
            conn = socket.create_connection(
                ("127.0.0.1", BRIDGE_PORT), timeout=5)
            conn.settimeout(15)
            f = conn.makefile("rwb")
            hello = bridge_rpc(f, {"type": "hello"})
            break
        except Exception as e:
            print("BRIDGE_CONNECT_RETRY", tag, attempt, e,
                  flush=True)
            try:
                conn.close()
            except Exception:
                pass
            conn = None
            time.sleep(1)
    if conn is None:
        return {"connect": False, "groups": {}}
    no_tok = bridge_rpc(f, {"type": "snapshot"}, auth=False)
    wrong = bridge_rpc(f, {"type": "program", "token": "wrong",
                           "steps": []}, auth=False)
    out = {"connect": True,
           "hello": hello.get("protocol") == 1, "groups": {},
           "auth_no_token": no_tok.get("error") == "unauthorized"
           and "snapshot" not in no_tok,
           "auth_wrong_token":
           wrong.get("error") == "unauthorized"}
    print("AUTH", tag, out["auth_no_token"],
          out["auth_wrong_token"], flush=True)
    snap = bridge_rpc(f, {"type": "snapshot"})
    nodes = snap_nodes(snap)
    missing = [i for i in skill["fingerprint"]["identifiers"]
               if i not in nodes]
    out["fingerprint_missing"] = missing
    out["fingerprint_ok"] = not missing
    print("FINGERPRINT", tag, "missing", missing, flush=True)
    total0 = time.time()
    for gi, group in enumerate(skill["groups"]):
        gid = group["id"]
        before = bridge_rpc(f, {"type": "snapshot"})
        steps = subst(group["steps"], params)
        start = time.time()
        prog = bridge_rpc(f, {
            "type": "program",
            "programId": f"vd107-{tag}-{gid}",
            "baseVersion": before["treeVersion"],
            "deadlineMs": 30000, "steps": steps})
        ms = (time.time() - start) * 1000
        after = bridge_rpc(f, {"type": "snapshot"})
        ref = f"snapshot-{tag}-{gi:02d}-{gid}.json"
        with open(os.path.join(OUT, ref), "w",
                  encoding="utf-8") as fh:
            json.dump(after["snapshot"], fh, ensure_ascii=False)
        SEMANTIC.append({"t_ms": now_ms(), "carrier": tag,
                         "revision": after["treeVersion"],
                         "snapshot_ref": ref})
        result = prog.get("result", {})
        ok = bool(result.get("ok"))
        vias = [s.get("via") for s in result.get("steps", [])]
        anodes = snap_nodes(after)
        status = (anodes.get("settings.status") or {}).get(
            "label")
        extra = {}
        if gid == "password":
            pw = anodes.get("settings.password") or {}
            extra["password_redacted"] = (
                pw.get("value") == ""
                and "password" in (pw.get("state") or []))
            ok = ok and extra["password_redacted"]
        if gid == "scroll":
            bnodes = snap_nodes(before)
            y0 = (bnodes.get("settings.status") or {}).get(
                "boundsDp", [0, 0])[1]
            y1 = (anodes.get("settings.status") or {}).get(
                "boundsDp", [0, 0])[1]
            extra["status_y_before"] = y0
            extra["status_y_after"] = y1
            ok = ok and y1 < y0
        out["groups"][gid] = {
            "pass": ok, "ms": round(ms, 1), "via": vias,
            "status": status,
            "error": result.get("error") or None,
            "failedStep": result.get("failedStep"),
            **extra}
        log_action("semantic", tag, "assert",
                   (steps[0].get("selector") or {}).get(
                       "identifier") if steps else None,
                   "PASS" if ok else "FAIL",
                   expect=subst(group["expect"], params),
                   actual=status, ms=ms)
        print("SEMANTIC", tag, gid, ok, round(ms, 1), vias,
              status, flush=True)
    out["total_ms"] = round((time.time() - total0) * 1000, 1)
    out["frame"] = frame_evidence(f, tag)
    # device105: token auth + hello + fingerprint are
    # judge criteria, not just group passes (old script
    # computed auth but never printed or gated on it)
    out["all_pass"] = (out["hello"] and out["auth_no_token"]
                       and out["auth_wrong_token"]
                       and out["fingerprint_ok"]
                       and out["frame"].get("frame_ok")
                       and all(g["pass"]
                               for g in out["groups"].values()))
    out["via_all_semantic"] = all(
        v in ("semantic", "assert", "wait", "snapshot",
              "sleep")
        for g in out["groups"].values() for v in g["via"])
    f.close()
    conn.close()
    sh("adb", "forward", "--remove", f"tcp:{BRIDGE_PORT}")
    return out


# ---------------- legacy channel ----------------

def legacy_tap_text(tag, pkg, text, exact=True, scrolls=6):
    for i in range(scrolls + 1):
        nodes = dump_nodes(tag, pkg)
        n = (find_exact(nodes, text) if exact
             else find_contains(nodes, text))
        b = node_bounds(n)
        if b and b[3] <= H - 80 and b[1] >= 0:
            tap_px((b[0] + b[2]) // 2, (b[1] + b[3]) // 2)
            return True, nodes
        if i < scrolls:
            swipe_up()
    print("LEGACY_NOT_FOUND", tag, text, flush=True)
    return False, dump_nodes(tag, pkg)


def legacy_expect(tag, pkg, expect):
    nodes = dump_nodes(tag, pkg)
    st = status_of(nodes)
    return st == expect, st, nodes


def legacy_edit(tag, pkg, index, text):
    nodes = dump_nodes(tag, pkg)
    edits = [n for n in nodes
             if "EditText" in (n.get("class") or "")]
    if index >= len(edits):
        return False
    b = node_bounds(edits[index])
    tap_px((b[0] + b[2]) // 2, (b[1] + b[3]) // 2, 1.2)
    adb(f"input -d {display_id} keyevent 123")  # MOVE_END
    for _ in range(24):
        adb(f"input -d {display_id} keyevent 67")  # DEL
    adb(f"input -d {display_id} text {text}")
    time.sleep(.8)
    close_ime_if_shown(tag)
    return True


def legacy_group(tag, pkg, gid, params):
    # returns (pass, actual_status)
    if gid == "name":
        legacy_edit(tag, pkg, 0, params["name"])
        ok, st, _ = legacy_expect(
            tag, pkg, "姓名：" + params["name"])
        return ok, st
    if gid == "password":
        legacy_edit(tag, pkg, 1, params["password"])
        nodes = dump_nodes(tag, pkg)
        edits = [n for n in nodes
                 if "EditText" in (n.get("class") or "")]
        ok = (len(edits) > 1
              and edits[1].get("password") == "true")
        return ok, status_of(nodes)
    if gid == "theme":
        legacy_tap_text(tag, pkg, "MD亮")
        legacy_tap_text(tag, pkg, "MD暗", scrolls=0)
        ok, st, _ = legacy_expect(tag, pkg, "主题：MD暗")
        return ok, st
    if gid == "city":
        nodes = dump_nodes(tag, pkg)
        edits = [n for n in nodes
                 if "EditText" in (n.get("class") or "")]
        if len(edits) > 2:
            b = node_bounds(edits[2])
            tap_px(b[2] - 60, (b[1] + b[3]) // 2)  # arrow zone
        legacy_tap_text(tag, pkg, "上海", scrolls=0)
        ok, st, _ = legacy_expect(tag, pkg, "城市：上海")
        return ok, st
    if gid == "volume":
        for i in range(7):
            nodes = dump_nodes(tag, pkg)
            bars = [n for n in nodes
                    if "SeekBar" in (n.get("class") or "")]
            if bars:
                b = node_bounds(bars[0])
                if b and b[3] <= H - 80:
                    tap_px(b[0] + int((b[2] - b[0]) * 0.80),
                           (b[1] + b[3]) // 2)
                    break
            swipe_up()
        nodes = dump_nodes(tag, pkg)
        st = status_of(nodes) or ""
        m = re.match(r"音量：(\d+)", st)
        return bool(m and 75 <= int(m.group(1)) <= 85), st
    if gid == "scroll":
        nodes = dump_nodes(tag, pkg)
        n = find_contains(nodes, "底栏索引：") \
            or find_contains(nodes, "提示条：")
        b0 = node_bounds(n)
        swipe_up()
        nodes = dump_nodes(tag, pkg)
        n = find_contains(nodes, "底栏索引：") \
            or find_contains(nodes, "提示条：")
        b1 = node_bounds(n)
        ok = b0 is not None and (b1 is None or b1[1] < b0[1])
        return ok, status_of(nodes)
    simple = {
        "notify": ("接收通知", "通知：关"),
        "dark-radio": ("深色", "外观：深色"),
        "light-radio": ("浅色", "外观：浅色"),
        "dark-on": ("深色模式", "深色模式：开"),
        "dark-off": ("深色模式", "深色模式：关"),
        "range": ("月", "范围索引：2"),
        "tabs": ("详情", "页签索引：1"),
        "items": ("条目三", "条目索引：2"),
        "bottom": ("发现", "底栏索引：1"),
    }
    if gid == "dark-radio":
        # 主题同步: 下拉切 MD暗 已选中深色单选, 直接点按无事件;
        # 先切浅色再切深色 (与技能 JSON 同口径)
        legacy_tap_text(tag, pkg, "浅色", scrolls=6)
    if gid in simple:
        text, expect = simple[gid]
        legacy_tap_text(tag, pkg, text,
                        scrolls=0 if gid == "bottom" else 6)
        ok, st, _ = legacy_expect(tag, pkg, expect)
        return ok, st
    if gid in ("dialog-confirm", "dialog-cancel"):
        legacy_tap_text(tag, pkg, "打开对话框")
        btn = "确定" if gid == "dialog-confirm" else "取消"
        legacy_tap_text(tag, pkg, btn, scrolls=0)
        ok, st, _ = legacy_expect(tag, pkg, "对话框：" +
                                  ("确认" if btn == "确定"
                                   else "取消"))
        return ok, st
    if gid == "snackbar":
        legacy_tap_text(tag, pkg, "显示提示条")
        legacy_tap_text(tag, pkg, "撤销", scrolls=0)
        ok, st, _ = legacy_expect(tag, pkg, "提示条：撤销")
        return ok, st
    return False, None


# legacy implementation keys: suite needle asserts this
# set equals assertions.json ids (same assertion set).
LEGACY_KEYS = {
    "name": 1, "password": 1, "theme": 1, "city": 1,
    "notify": 1, "dark-radio": 1, "light-radio": 1,
    "dark-on": 1, "dark-off": 1, "volume": 1, "range": 1,
    "tabs": 1, "items": 1, "dialog-confirm": 1,
    "dialog-cancel": 1, "snackbar": 1, "scroll": 1,
    "bottom": 1,
}


def legacy_run(tag, pkg, skill, assertions):
    params = {k: v["default"]
              for k, v in skill["params"].items()}
    out = {"groups": {}}
    total0 = time.time()
    for a in assertions["assertions"]:
        gid = a["id"]
        start = time.time()
        try:
            ok, st = legacy_group(tag, pkg, gid, params)
        except Exception as e:
            ok, st = False, "EXC " + str(e)[:120]
        ms = (time.time() - start) * 1000
        out["groups"][gid] = {"pass": bool(ok),
                              "ms": round(ms, 1), "status": st}
        log_action("legacy", tag, "assert", gid,
                   "PASS" if ok else "FAIL",
                   expect=subst(a["expect"], params),
                   actual=st, ms=ms)
        print("LEGACY", tag, gid, ok, round(ms, 1), st,
              flush=True)
        close_ime_if_shown(tag)
    out["total_ms"] = round((time.time() - total0) * 1000, 1)
    out["pass_count"] = sum(1 for g in out["groups"].values()
                            if g["pass"])
    return out


def compare(sem, leg, assertions):
    rows = []
    for a in assertions["assertions"]:
        gid = a["id"]
        s = sem["groups"].get(gid, {})
        l = leg["groups"].get(gid, {})
        if s.get("pass") and l.get("pass"):
            diff = "agree-pass"
        elif not s.get("pass") and not l.get("pass"):
            diff = "agree-fail"
        elif s.get("pass"):
            diff = "semantic-only-pass"   # legacy漏报候选
        else:
            diff = "legacy-only-pass"     # semantic漏报候选
        rows.append({"id": gid, "semantic_pass": s.get("pass"),
                     "legacy_pass": l.get("pass"),
                     "semantic_ms": s.get("ms"),
                     "legacy_ms": l.get("ms"), "diff": diff})
    def dist(vals):
        vals = sorted(v for v in vals if v is not None)
        if not vals:
            return None
        return {"median": round(statistics.median(vals), 1),
                "p95": round(vals[min(len(vals) - 1,
                                      int(len(vals) * .95))], 1),
                "max": round(vals[-1], 1)}
    summary = {
        "assertions": len(rows),
        "agree": sum(1 for r in rows
                     if r["diff"].startswith("agree")),
        "semantic_only_pass": sum(
            1 for r in rows if r["diff"] == "semantic-only-pass"),
        "legacy_only_pass": sum(
            1 for r in rows if r["diff"] == "legacy-only-pass"),
        "note": "semantic-only-pass = legacy miss candidate, "
                "legacy-only-pass = semantic miss candidate; "
                "true false-positive needs human adjudication",
        "semantic_ms": dist([r["semantic_ms"] for r in rows]),
        "legacy_ms": dist([r["legacy_ms"] for r in rows]),
        "semantic_total_ms": sem.get("total_ms"),
        "legacy_total_ms": leg.get("total_ms"),
    }
    return rows, summary


def formal_checks(tag, pkg, path):
    needles = [b"hui-bridge", b"LocalServerSocket", b"huiBridge",
               b"bad-request", b"unknown-type", b"programId",
               b"deadline-exceeded", b"stale-version",
               b"unauthorized", b"SecureRandom",
               b"hui bridge program frames",
               "HUI调试桥".encode(), "桥传输".encode()]
    with zipfile.ZipFile(path) as z:
        dex = z.read("classes.dex")
        so = z.read("lib/arm64-v8a/libp1.so")
    zero = all(dex.count(n) == 0 and so.count(n) == 0
               for n in needles)
    a11y = dex.count(b"huiSemValues") >= 1
    bridge_forward(pkg)
    absent = False
    try:
        conn = socket.create_connection(
            ("127.0.0.1", BRIDGE_PORT), timeout=5)
        conn.sendall(b'{"type":"hello"}\n')
        conn.settimeout(5)
        absent = conn.recv(4096) == b""
        conn.close()
    except Exception:
        absent = True
    sh("adb", "forward", "--remove", f"tcp:{BRIDGE_PORT}")
    print("FORMAL", tag, zero, a11y, absent, flush=True)
    return {"zero_injection": zero, "a11y_kept": a11y,
            "socket_absent": absent}


def load_bundle():
    for base in (INBOX, os.path.dirname(
            os.path.abspath(__file__))):
        sp = os.path.join(base, "skills",
                          "hui-settings-full.skill.json")
        ap = os.path.join(base, "assertions.json")
        if os.path.exists(sp) and os.path.exists(ap):
            return (json.load(open(sp, encoding="utf-8")),
                    json.load(open(ap, encoding="utf-8")))
    raise RuntimeError("skill/assertions not in bundle")


def verify(entry, skill, assertions):
    fname, pkg, want, tag = entry
    res = {"carrier": tag, "file": fname}
    path = os.path.join(INBOX, fname)
    res["sha_ok"] = os.path.exists(path) and sha(path) == want
    print("==", tag, "sha_ok", res["sha_ok"], flush=True)
    if not res["sha_ok"]:
        return res
    with zipfile.ZipFile(path) as z:
        manifest = z.read("AndroidManifest.xml")
    res["pkg_in_manifest"] = pkg.encode() in manifest
    if not res["pkg_in_manifest"]:
        return res
    inst = sh("adb", "install", "-r", path)
    res["install"] = (inst.stdout + inst.stderr).strip() \
        .splitlines()[-1:]
    adb("logcat -c")
    adb("logcat -b crash -c")
    res["launch"], pid = launch(pkg)
    close_ime_if_shown(tag)
    if tag.startswith("settings-bridge"):
        res["semantic"] = semantic_run(tag, pkg, skill)
        if os.environ.get("HUI_SKIP_LEGACY"):
            # device107d: legacy对照已在 107c 建立, 本轮
            # dump 通道单步 237s 不可接受; 跳过并明记,
            # semantic/FRAME/formal 门不变。
            res["legacy"] = {"skipped": True, "groups": {}}
            res["compare_rows"] = []
            res["compare"] = {"skipped": True}
            print("LEGACY_SKIPPED", tag, flush=True)
        else:
            # fresh state for legacy channel
            res["launch_legacy"], pid = launch(pkg)
            close_ime_if_shown(tag)
            res["legacy"] = legacy_run(tag, pkg, skill,
                                       assertions)
            rows, summary = compare(res["semantic"],
                                    res["legacy"], assertions)
            res["compare_rows"] = rows
            res["compare"] = summary
            print("COMPARE", tag, json.dumps(
                summary, ensure_ascii=False), flush=True)
    else:
        nodes = dump_nodes(tag, pkg)
        res["node_count"] = len(nodes)
        res["settings_smoke"] = len(nodes) > 0
        res["formal_checks"] = formal_checks(tag, pkg, path)
        res["formal_ok"] = all(res["formal_checks"].values())
    raw_anr = sh("adb", "logcat", "-d").stdout
    res["anr"] = [l[-160:] for l in raw_anr.splitlines()
                  if "Input dispatching timed out" in l
                  and pkg in l][:4]
    raw = sh("adb", "logcat", "-b", "crash", "-d").stdout
    res["crash"] = [l for l in raw.splitlines()
                    if ("FATAL EXCEPTION" in l or "SIGSEGV" in l)
                    and (pkg in l
                         or (pid and pid in l.split()[:6]))][:8]
    adb(f"am force-stop {pkg}")
    print("RESULT", tag, json.dumps(
        {k: v for k, v in res.items()
         if k not in ("semantic", "legacy", "compare_rows")},
        ensure_ascii=False), flush=True)
    return res


def main():
    global control, display_id, t0, ADBD_ORIG
    skill, assertions = load_bundle()
    ADBD_ORIG = adb("getprop service.adb.tcp.port")
    print("ADBD_ORIG", ADBD_ORIG, flush=True)
    sh("adb", "push", os.path.join(INBOX, "scrcpy-server.jar"),
       "/data/local/tmp/scrcpy-server-hui107d.jar")
    sh("adb", "forward", "tcp:27307",
       "localabstract:scrcpy_12345807")
    log = open(os.path.join(OUT, "server.log"), "w")
    server = subprocess.Popen(
        ["adb", "shell",
         "CLASSPATH=/data/local/tmp/scrcpy-server-hui107d.jar "
         "app_process / com.genymobile.scrcpy.Server 5.1 "
         "log_level=info scid=12345807 tunnel_forward=true "
         "audio=false control=true cleanup=false "
         f"new_display={W}x{H}/{DPI} video_codec=h264 "
         "max_fps=60"],
        stdout=log, stderr=subprocess.STDOUT)
    time.sleep(3)
    video = None
    for _ in range(40):
        try:
            video = socket.create_connection(
                ("127.0.0.1", 27307), timeout=5)
            break
        except OSError:
            time.sleep(.5)
    control = socket.create_connection(("127.0.0.1", 27307),
                                       timeout=5)
    video.settimeout(None)
    control.settimeout(None)
    t0 = time.time()
    threading.Thread(target=record_thread, args=(video,),
                     daemon=True).start()
    for _ in range(40):
        time.sleep(.5)
        m = re.search(r"New display: .*\(id=(\d+)\)",
                      open(os.path.join(OUT, "server.log")).read())
        if m:
            display_id = m.group(1)
            break
    print("display_id", display_id, flush=True)
    if not display_id:
        return
    results = []
    try:
        for e in PKGS:
            results.append(verify(e, skill, assertions))
    except Exception:
        import traceback
        traceback.print_exc()
    finally:
        time.sleep(.6)
        stop_rec.set()
        try:
            with open(os.path.join(OUT, "stream.h264"),
                      "wb") as f:
                for _, _, payload in packets:
                    f.write(payload)
            with open(os.path.join(OUT, "frames.jsonl"),
                      "w") as f:
                for t_ms, pts, payload in packets:
                    config = bool(pts >> 63)
                    f.write(json.dumps({
                        "t_ms": t_ms,
                        "pts_us": None if config
                        else pts & ((1 << 62) - 1),
                        "size": len(payload),
                        "config": config}) + "\n")
            with open(os.path.join(OUT, "actions.jsonl"), "w",
                      encoding="utf-8") as f:
                for row in ACTIONS:
                    f.write(json.dumps(row, ensure_ascii=False)
                            + "\n")
            with open(os.path.join(OUT, "semantic.jsonl"), "w",
                      encoding="utf-8") as f:
                for row in SEMANTIC:
                    f.write(json.dumps(row, ensure_ascii=False)
                            + "\n")
            with open(os.path.join(OUT, "compare.jsonl"), "w",
                      encoding="utf-8") as f:
                for r in results:
                    for row in r.get("compare_rows", []):
                        f.write(json.dumps(
                            {"carrier": r["carrier"], **row},
                            ensure_ascii=False) + "\n")
            sem_ok = all(
                r.get("semantic", {}).get("all_pass")
                for r in results
                if r["carrier"].startswith("settings-bridge"))
            formal_ok = all(
                r.get("formal_ok") for r in results
                if r["carrier"].startswith("settings-formal"))
            clean = all(not r.get("anr") and not r.get("crash")
                        for r in results)
            # device104b: 1 packet (session misparsed) must
            # not read as a recorded stream
            record_ok = len(packets) > 1
            meta = {"session_id": "device107d",
                    "package": "com.example.hui_settings",
                    "display_id": display_id,
                    "started_at": int(t0),
                    "result": "PASS" if (sem_ok and formal_ok
                                         and clean
                                         and record_ok)
                    else "FAIL",
                    "packets": len(packets),
                    "synth": "host: python3 semantic_replay.py "
                             "<this dir> -> semantic-replay.mp4"
                             " + record.mp4"}
            json.dump(meta, open(os.path.join(OUT, "meta.json"),
                                 "w"), ensure_ascii=False)
            print("STREAM_SAVED", len(packets), meta, flush=True)
        except Exception as e:
            print("STREAM_SAVE_FAIL", e, flush=True)
        for e in PKGS:
            adb(f"am force-stop {e[1]}")
        try:
            control.close()
            video.close()
        except Exception:
            pass
        time.sleep(1)
        server.kill()
        sh("adb", "forward", "--remove", "tcp:27307")
        adb("rm -f /data/local/tmp/scrcpy-server-hui107d.jar")
        print("scrcpy107 removed:",
              adb("ls /data/local/tmp/scrcpy-server-hui107d.jar")
              or "(absent)", flush=True)
        try:
            cur = adb("getprop service.adb.tcp.port")
            if ADBD_ORIG is not None and cur != ADBD_ORIG:
                adb(f"setprop service.adb.tcp.port {ADBD_ORIG}")
                print("ADBD_RESTORED", ADBD_ORIG, flush=True)
            else:
                print("ADBD_UNCHANGED", cur, flush=True)
        except Exception as e:
            print("ADBD_RESTORE_FAIL", e, flush=True)
    print("main_after", adb(
        "dumpsys activity activities | "
        "grep -m1 topResumedActivity"), flush=True)
    verdict = {}
    for r in results:
        verdict[r["carrier"]] = {
            "sha_ok": r.get("sha_ok"),
            "semantic_all_pass": r.get("semantic", {})
            .get("all_pass"),
            "fingerprint_ok": r.get("semantic", {})
            .get("fingerprint_ok"),
            "via_all_semantic": r.get("semantic", {})
            .get("via_all_semantic"),
            "auth_no_token": r.get("semantic", {})
            .get("auth_no_token"),
            "auth_wrong_token": r.get("semantic", {})
            .get("auth_wrong_token"),
            "frame": r.get("semantic", {}).get("frame"),
            "legacy_pass_count": r.get("legacy", {})
            .get("pass_count"),
            "compare": r.get("compare"),
            "formal_ok": r.get("formal_ok"),
            "anr": r.get("anr"), "crash": r.get("crash")}
    print("VERDICT", json.dumps(verdict, ensure_ascii=False),
          flush=True)


if __name__ == "__main__":
    main()
