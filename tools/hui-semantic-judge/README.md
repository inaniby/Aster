# HUI 语义桥判定资产（S5）

设置页判定语义桥版 + 旧 uiautomator/像素版双跑对照、
首个技能样本、实录+语义回放视频管线。计划原文：
`~/workspace/aster-adapt-t/hui-semantic-bridge-20261222/PLAN.md`
§S5；控屏口径：`compiled-screen-control/SEMANTIC-BRIDGE-PLAN.md`
§6（实录+语义回放）/SB-11/SB-12/SB-13、`DESIGN.md` §8
（技能格式）。

## 文件

- `assertions.json` — 双跑共享断言集（18 项，同 id 同
  expect；通道实现不同）。
- `skills/hui-settings-full.skill.json` — 首个技能样本：
  设置页全交互序列，identifier 硬定位（含派生
  `父#索引`、选项浮层 `父.options#索引`、对话框
  `settings.dialog#0/#1`、提示条 `settings.snackbar#0`），
  参数槽/前置条件/成功判据/语义指纹（identifier 集合
  sha256）。回放前先 snapshot 核指纹，缺失判 stale 不跑。
- `vd-settings-104.py` — device104 判定脚本（设备侧经
  gadget/adb 跑）：设置调试包（`--debug-bridge`）双载体
  语义版（socket 传输、分组 program、每组耗时）→ 同包
  重启旧版（uiautomator dump 定位+坐标点按+滚动找目标）
  → 同断言对照（compare.jsonl：agree/semantic-only-pass
  =旧版漏报候选/legacy-only-pass=语义漏报候选，真误报
  须人工裁定）→ 设置正式包双载体零注入对照。全程
  scrcpy 虚拟屏实录：stream.h264 + frames.jsonl（真实
  pts）+ actions.jsonl + semantic.jsonl + snapshot-*.json
  落 `~/vd-hui-settings-104/`。
- `semantic_replay.py` — 主机侧合成（ffmpeg，SB-13 B1
  先行路，判定侧工具不进包）：语义回放 mp4（线框
  bounds+目标高亮+mov_text 字幕轨，失败步定格 2s）+
  实录 mp4（按 frames.jsonl pts 逐帧时长重编码，不压
  固定帧率；帧间隔分布数字另出）。原始帧合成后删；
  保留口径 SB-12：mp4+jsonl 随轮次留，失败轮全留，
  成功轮只留最近 N=5（`--prune ROOT --keep 5`）。
  `--selftest` 合成帧自测（无真机样本时明说合成）。

## 纪律

- 分载体：安卓窗口 Java/Canvas、安卓原生窗口原生表面；
  桥传输只在调试包扩 Java 面（原生载体不称零 Java），
  正式包零注入（套件字节针守）。
- 判定拿真机互斥锁整轮串行（涉安装/IME/主屏仲裁）；
  虚拟屏判定，不抢主屏；包名预检 sha+manifest。
- 流畅结论不由视频播放体感出：帧间隔分布数字 +
  实录逐帧证据；60fps/重影/TalkBack 未判定不冒充。
