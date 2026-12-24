#!/usr/bin/env python3
# HUI semantic bridge S5 / SB B1 video pipeline (host side).
#
# Inputs (one judge round directory, written by
# vd-settings-104.py on the device, pulled to host):
#   actions.jsonl   {seq,t_ms,kind,target,action,expect,
#                    actual,result} semantic action/assert
#                    stream (SB plan section 6)
#   semantic.jsonl  {t_ms,revision,snapshot_ref|diff}
#                    snapshot_ref points at snapshot-*.json
#                    in the same directory
#   frames.jsonl    {t_ms,pts_us,size,config} scrcpy
#                    packet index (real frame timestamps)
#   stream.h264     raw annexb packets in arrival order
#
# Outputs:
#   semantic-replay.mp4  wireframe replay: node boundsDp
#                        rects from the latest snapshot,
#                        current target highlighted, plus
#                        a mov_text subtitle track carrying
#                        step/assert text (Chinese stays in
#                        subtitles, no font dependency).
#   record.mp4           real-record evidence mux: decoded
#                        frames re-encoded with per-frame
#                        durations from frames.jsonl pts
#                        (timing not flattened to fixed
#                        fps), same subtitle track.
#                        Frame-interval numbers, not this
#                        video's playback feel, are the
#                        fluency evidence (SB section 6
#                       成立条件); no fluency verdict is
#                        derived here.
#
# Synthesis tool: ffmpeg (SB-13: B1 walks the ffmpeg path
# first, Lib-Media is the later main pipeline; product
# format mp4+subtitles is the same). Judge-side tool only,
# never enters the app package.
#
# Retention (SB-12): mp4 + jsonl stay with the round;
# raw frames are deleted after synthesis; failed rounds
# kept whole, successful rounds keep only the newest N
# (default 5, prune_rounds).
import argparse, json, os, shutil, struct, subprocess
import sys, tempfile, zlib

W, H = 540, 1170  # replay canvas (half of 1080x2400)


def read_jsonl(path):
    out = []
    if os.path.exists(path):
        for line in open(path, encoding="utf-8"):
            line = line.strip()
            if line:
                out.append(json.loads(line))
    return out


def write_png(path, w, h, pix):
    # pix: bytearray RGB w*h*3. Minimal PNG writer so the
    # pipeline needs no PIL.
    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", zlib.crc32(tag + data)
                               & 0xFFFFFFFF)
    raw = b"".join(b"\x00" + bytes(pix[y * w * 3:(y + 1) * w * 3])
                   for y in range(h))
    png = (b"\x89PNG\r\n\x1a\n"
           + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2,
                                         0, 0, 0))
           + chunk(b"IDAT", zlib.compress(raw, 6))
           + chunk(b"IEND", b""))
    open(path, "wb").write(png)


def rect(pix, w, h, x0, y0, x1, y1, rgb, thick=2):
    x0, x1 = max(0, int(x0)), min(w - 1, int(x1))
    y0, y1 = max(0, int(y0)), min(h - 1, int(y1))
    if x1 <= x0 or y1 <= y0:
        return
    for t in range(thick):
        for x in range(x0, x1 + 1):
            for y in (y0 + t, y1 - t):
                if 0 <= y < h:
                    i = (y * w + x) * 3
                    pix[i:i + 3] = bytes(rgb)
        for y in range(y0, y1 + 1):
            for x in (x0 + t, x1 - t):
                if 0 <= x < w:
                    i = (y * w + x) * 3
                    pix[i:i + 3] = bytes(rgb)


def fill(pix, w, h, x0, y0, x1, y1, rgb):
    x0, x1 = max(0, int(x0)), min(w, int(x1))
    y0, y1 = max(0, int(y0)), min(h, int(y1))
    row = bytes(rgb) * max(0, x1 - x0)
    for y in range(y0, y1):
        i = (y * w + x0) * 3
        pix[i:i + len(row)] = row


def load_snapshots(round_dir, semantic):
    snaps = []  # (t_ms, snapshot dict)
    for row in semantic:
        ref = row.get("snapshot_ref")
        if ref:
            p = os.path.join(round_dir, ref)
            if os.path.exists(p):
                snaps.append((row.get("t_ms", 0),
                              json.load(open(p,
                                             encoding="utf-8"))))
        elif isinstance(row.get("snapshot"), dict):
            snaps.append((row.get("t_ms", 0), row["snapshot"]))
    snaps.sort(key=lambda s: s[0])
    return snaps


def snapshot_at(snaps, t_ms):
    cur = None
    for t, s in snaps:
        if t <= t_ms:
            cur = s
        else:
            break
    return cur or (snaps[0][1] if snaps else None)


def render_frame(snap, target, result):
    pix = bytearray([24, 26, 32] * (W * H))
    if snap:
        size_dp = snap.get("sizeDp") or [411, 914]
        sx, sy = W / max(1.0, size_dp[0]), H / max(1.0, size_dp[1])
        for n in snap.get("nodes", []):
            b = n.get("boundsDp") or [0, 0, 0, 0]
            ident = n.get("identifier") or n.get("id")
            if target and ident == target:
                fill(pix, W, H, b[0] * sx, b[1] * sy,
                     (b[0] + b[2]) * sx, (b[1] + b[3]) * sy,
                     (120, 40, 40) if result == "FAIL"
                     else (30, 110, 60))
                rect(pix, W, H, b[0] * sx, b[1] * sy,
                     (b[0] + b[2]) * sx, (b[1] + b[3]) * sy,
                     (255, 210, 60), 3)
            else:
                rect(pix, W, H, b[0] * sx, b[1] * sy,
                     (b[0] + b[2]) * sx, (b[1] + b[3]) * sy,
                     (110, 125, 150), 1)
    # bottom status band: green pass / red fail / grey info
    band = {"PASS": (30, 140, 70), "FAIL": (180, 40, 40)}.get(
        result, (70, 75, 85))
    fill(pix, W, H, 0, H - 36, W, H, band)
    return pix


def srt_time(ms):
    ms = max(0, int(ms))
    return "%02d:%02d:%02d,%03d" % (ms // 3600000,
                                    ms // 60000 % 60,
                                    ms // 1000 % 60, ms % 1000)


def write_srt(actions, path, t0):
    lines = []
    for i, a in enumerate(actions):
        start = a.get("t_ms", 0) - t0
        nxt = (actions[i + 1].get("t_ms", a.get("t_ms", 0) + 800)
               if i + 1 < len(actions) else a.get("t_ms", 0) + 1200)
        end = max(start + 400, nxt - t0)
        if a.get("result") == "FAIL":
            end = max(end, start + 2000)  # failure freeze 2s
        text = "#%s %s %s %s" % (a.get("seq", i), a.get("kind", ""),
                                 a.get("target") or "",
                                 a.get("result", ""))
        if a.get("expect"):
            text += " expect=" + str(a["expect"])
        if a.get("actual"):
            text += " actual=" + str(a["actual"])
        lines.append("%d\n%s --> %s\n%s\n" % (
            i + 1, srt_time(start), srt_time(end), text))
    open(path, "w", encoding="utf-8").write("\n".join(lines))


def run_ffmpeg(args):
    r = subprocess.run(["ffmpeg", "-y", "-v", "error"] + args,
                       capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError("ffmpeg failed: " + r.stderr[-800:])
    return r


def synth_semantic_replay(round_dir, actions, snaps, out_mp4):
    if not actions:
        raise RuntimeError("no actions to replay")
    t0 = min(a.get("t_ms", 0) for a in actions)
    tmp = tempfile.mkdtemp(prefix="hui-replay-")
    try:
        concat = []
        for i, a in enumerate(actions):
            snap = snapshot_at(snaps, a.get("t_ms", 0))
            pix = render_frame(snap, a.get("target"),
                               a.get("result"))
            name = "f%04d.png" % i
            write_png(os.path.join(tmp, name), W, H, pix)
            if i + 1 < len(actions):
                dur = (actions[i + 1].get("t_ms", 0)
                       - a.get("t_ms", 0)) / 1000.0
            else:
                dur = 1.2
            if a.get("result") == "FAIL":
                dur = max(dur, 2.0)
            dur = min(max(dur, 0.2), 5.0)
            concat.append("file '%s'\nduration %.3f" % (name, dur))
        concat.append("file 'f%04d.png'" % (len(actions) - 1))
        open(os.path.join(tmp, "list.txt"), "w").write(
            "\n".join(concat))
        srt = os.path.join(tmp, "subs.srt")
        write_srt(actions, srt, t0)
        run_ffmpeg(["-f", "concat", "-safe", "0", "-i",
                    os.path.join(tmp, "list.txt"),
                    "-i", srt,
                    "-map", "0:v", "-map", "1:s",
                    "-c:v", "libx264", "-pix_fmt", "yuv420p",
                    "-r", "30", "-c:s", "mov_text",
                    "-metadata:s:s:0", "language=zho",
                    out_mp4])
    finally:
        shutil.rmtree(tmp, ignore_errors=True)  # raw frames删


def clean_frame_pts(frames):
    """Defense layer for session-packet garbage pts
    (device108: 3 rows ~2^61 in frames.jsonl; unfiltered
    concat durations dropped 1227 -> 514 frames).
    Returns (kept_frames, dropped_count): non-config
    frames whose pts_us is monotonic and within 5s of a
    kept neighbour. A garbage value is isolated (both
    neighbours far away), so neighbour distance rejects
    it without a magnitude threshold that could eat a
    legit uptime-based pts; non-monotonic rows drop too.
    """
    cand = [f for f in frames if not f.get("config")
            and f.get("pts_us") is not None]
    kept = []
    for i, f in enumerate(cand):
        pts = f["pts_us"]
        # window +-2: a real frame next to a garbage row
        # still sees its real neighbour two slots away;
        # sign must match slot order (garbage ~2^61 fails
        # both directions against real neighbours)
        near = False
        for j in (i - 2, i - 1, i + 1, i + 2):
            if 0 <= j < len(cand):
                d = pts - cand[j]["pts_us"]
                if 0 < abs(d) <= 5_000_000 \
                        and (d > 0) == (j < i):
                    near = True
        if not near:
            continue
        if kept and pts <= kept[-1]["pts_us"]:
            continue
        kept.append(f)
    return kept, len(cand) - len(kept)


def synth_record(round_dir, actions, frames, out_mp4):
    stream = os.path.join(round_dir, "stream.h264")
    if not os.path.exists(stream) or not frames:
        return None
    t0 = min(a.get("t_ms", 0) for a in actions) if actions else 0
    tmp = tempfile.mkdtemp(prefix="hui-record-")
    try:
        # decode access units to frames, then re-encode with
        # concat durations from packet pts (timing preserved,
        # not flattened to a fixed frame rate)
        run_ffmpeg(["-i", stream, "-fps_mode", "passthrough",
                    os.path.join(tmp, "f%05d.png")])
        pngs = sorted(f for f in os.listdir(tmp)
                      if f.endswith(".png"))
        data, dropped = clean_frame_pts(frames)
        if not pngs:
            return None
        concat = []
        for i, name in enumerate(pngs):
            if i < len(data) and i + 1 < len(data):
                dur = (data[i + 1].get("pts_us", 0)
                       - data[i].get("pts_us", 0)) / 1e6
            else:
                dur = 1 / 60.0
            dur = min(max(dur, 0.004), 2.0)
            concat.append("file '%s'\nduration %.4f" % (name, dur))
        concat.append("file '%s'" % pngs[-1])
        open(os.path.join(tmp, "list.txt"), "w").write(
            "\n".join(concat))
        srt = os.path.join(tmp, "subs.srt")
        write_srt(actions, srt, t0)
        run_ffmpeg(["-f", "concat", "-safe", "0", "-i",
                    os.path.join(tmp, "list.txt"),
                    "-i", srt,
                    "-map", "0:v", "-map", "1:s",
                    "-c:v", "libx264", "-pix_fmt", "yuv420p",
                    "-fps_mode", "vfr", "-c:s", "mov_text",
                    "-metadata:s:s:0", "language=zho",
                    out_mp4])
        return {"decoded_frames": len(pngs),
                "packets": len(data),
                "dropped_garbage_pts": dropped}
    finally:
        shutil.rmtree(tmp, ignore_errors=True)  # raw frames删


def frame_interval_stats(frames):
    kept, dropped = clean_frame_pts(frames)
    pts = [f["pts_us"] for f in kept]
    if len(pts) < 3:
        return None
    iv = sorted((b - a) / 1000.0 for a, b in zip(pts, pts[1:])
                if b > a)
    if not iv:
        return None
    def pct(p):
        return iv[min(len(iv) - 1, int(len(iv) * p))]
    return {"frames": len(pts),
            "dropped_garbage_pts": dropped,
            "interval_ms_median": pct(0.5),
            "interval_ms_p95": pct(0.95),
            "interval_ms_max": iv[-1],
            "long_frames_over_25ms": sum(1 for x in iv if x > 25)}


def prune_rounds(root, keep=5):
    # SB-12: failed rounds kept whole; successful rounds
    # keep only the newest `keep`. A round is a subdir with
    # meta.json {result: PASS|FAIL, started_at}.
    rounds = []
    for name in sorted(os.listdir(root)):
        p = os.path.join(root, name)
        meta_p = os.path.join(p, "meta.json")
        if os.path.isdir(p) and os.path.exists(meta_p):
            meta = json.load(open(meta_p, encoding="utf-8"))
            rounds.append((meta.get("started_at", name), p, meta))
    rounds.sort()
    ok = [r for r in rounds if r[2].get("result") == "PASS"]
    removed = []
    for _, p, _ in ok[:-keep] if keep > 0 else ok:
        shutil.rmtree(p)
        removed.append(os.path.basename(p))
    return removed


def synth(round_dir):
    actions = read_jsonl(os.path.join(round_dir, "actions.jsonl"))
    semantic = read_jsonl(os.path.join(round_dir, "semantic.jsonl"))
    frames = read_jsonl(os.path.join(round_dir, "frames.jsonl"))
    snaps = load_snapshots(round_dir, semantic)
    out = {}
    replay = os.path.join(round_dir, "semantic-replay.mp4")
    synth_semantic_replay(round_dir, actions, snaps, replay)
    out["semantic_replay_mp4"] = replay
    out["semantic_replay_bytes"] = os.path.getsize(replay)
    record = os.path.join(round_dir, "record.mp4")
    rec = synth_record(round_dir, actions, frames, record)
    if rec:
        out["record_mp4"] = record
        out["record_bytes"] = os.path.getsize(record)
        out["record"] = rec
    out["frame_intervals"] = frame_interval_stats(frames)
    out["actions"] = len(actions)
    out["snapshots"] = len(snaps)
    return out


def selftest():
    # Synthetic frames/actions (no device sample): proves
    # the pipeline runs end to end on this host. 明说:
    # synthetic, not a device recording.
    tmp = tempfile.mkdtemp(prefix="hui-s5-selftest-")
    try:
        snap = {"treeVersion": 3, "sizeDp": [411, 914],
                "nodes": [
                    {"id": "settings.status",
                     "identifier": "settings.status",
                     "role": "text", "label": "就绪",
                     "boundsDp": [20, 80, 371, 24]},
                    {"id": "settings.dark",
                     "identifier": "settings.dark",
                     "role": "switch", "label": "深色模式",
                     "boundsDp": [20, 300, 371, 56]},
                    {"id": "settings.dialog#1",
                     "identifier": "settings.dialog#1",
                     "role": "button", "label": "确定",
                     "boundsDp": [220, 600, 120, 48]}]}
        json.dump(snap, open(os.path.join(
            tmp, "snapshot-0.json"), "w", encoding="utf-8"),
            ensure_ascii=False)
        actions = [
            {"seq": 0, "t_ms": 1000, "kind": "action",
             "target": "settings.dark", "action": "tap",
             "result": "PASS"},
            {"seq": 1, "t_ms": 1600, "kind": "assert",
             "target": "settings.status",
             "expect": "深色模式：开", "actual": "深色模式：开",
             "result": "PASS"},
            {"seq": 2, "t_ms": 2400, "kind": "assert",
             "target": "settings.dialog#1",
             "expect": "对话框：确认", "actual": "对话框：取消",
             "result": "FAIL"}]
        with open(os.path.join(tmp, "actions.jsonl"), "w",
                  encoding="utf-8") as f:
            for a in actions:
                f.write(json.dumps(a, ensure_ascii=False) + "\n")
        with open(os.path.join(tmp, "semantic.jsonl"), "w") as f:
            f.write(json.dumps(
                {"t_ms": 900, "revision": 3,
                 "snapshot_ref": "snapshot-0.json"}) + "\n")
        # synthetic h264 + packet index at uneven pts
        stream = os.path.join(tmp, "stream.h264")
        run_ffmpeg(["-f", "lavfi", "-i",
                    "testsrc2=size=540x1170:rate=30:duration=1",
                    "-c:v", "libx264", "-pix_fmt", "yuv420p",
                    "-f", "h264", stream])
        with open(os.path.join(tmp, "frames.jsonl"), "w") as f:
            pts = 0
            for i in range(30):
                if i in (1, 15, 29):
                    # device108 session-packet garbage pts
                    f.write(json.dumps(
                        {"t_ms": 1000 + pts // 1000,
                         "pts_us": (1 << 61) + 1080,
                         "size": 2400,
                         "config": False}) + "\n")
                f.write(json.dumps(
                    {"t_ms": 1000 + pts // 1000, "pts_us": pts,
                     "size": 1000, "config": False}) + "\n")
                pts += 16667 if i % 3 else 33333
        out = synth(tmp)
        for key in ("semantic_replay_mp4", "record_mp4"):
            assert os.path.getsize(out[key]) > 1000, out
            probe = subprocess.run(
                ["ffprobe", "-v", "error", "-show_entries",
                 "stream=codec_type,codec_name", "-of", "json",
                 out[key]], capture_output=True, text=True)
            streams = json.loads(probe.stdout)["streams"]
            kinds = sorted(s["codec_type"] for s in streams)
            assert kinds == ["subtitle", "video"], (key, streams)
        assert out["frame_intervals"]["frames"] == 30, out
        assert out["frame_intervals"][
            "dropped_garbage_pts"] == 3, out
        assert out["record"]["packets"] == 30, out
        assert out["record"][
            "dropped_garbage_pts"] == 3, out
        # retention: 7 pass + 1 fail, keep 5 pass
        root = os.path.join(tmp, "rounds")
        os.makedirs(root)
        for i in range(7):
            d = os.path.join(root, "r%d" % i)
            os.makedirs(d)
            json.dump({"result": "PASS", "started_at": i},
                      open(os.path.join(d, "meta.json"), "w"))
        d = os.path.join(root, "rfail")
        os.makedirs(d)
        json.dump({"result": "FAIL", "started_at": 0},
                  open(os.path.join(d, "meta.json"), "w"))
        removed = prune_rounds(root, keep=5)
        assert removed == ["r0", "r1"], removed
        assert os.path.isdir(os.path.join(root, "rfail"))
        print("S5 video pipeline selftest PASS "
              "(synthetic frames, no device sample) "
              "replay=%dB record=%dB intervals=%s "
              "pruned=%s" % (out["semantic_replay_bytes"],
                             out["record_bytes"],
                             out["frame_intervals"], removed))
        return 0
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("round_dir", nargs="?")
    ap.add_argument("--selftest", action="store_true")
    ap.add_argument("--prune", metavar="ROOT")
    ap.add_argument("--keep", type=int, default=5)
    a = ap.parse_args()
    if a.selftest:
        return selftest()
    if a.prune:
        print(json.dumps({"removed": prune_rounds(a.prune,
                                                   a.keep)}))
        return 0
    if not a.round_dir:
        ap.error("round_dir required")
    print(json.dumps(synth(a.round_dir), ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
