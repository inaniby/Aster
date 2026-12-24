包名 结绳.HUI

// HUI 语义桥 S3 调试传输（PLAN D1a/D2/D4 定版）：
// 本地 abstract namespace socket，双载体同一实现。
// 门控：仅 --debug-bridge 编译旗标注入登记后启动；
// 默认/正式包本文件类未引用被裁剪，DEX/.so 无桥
// 传输字样（check-hui-p1 S3 字节断言）。无障碍帧
// 生成是产品功能双载体保留，不受门控影响。
//
// 发现：socket 名 hui-bridge-<包名>（abstract
// namespace，不占文件系统、无需 INTERNET 权限），
// 启动日志 Log.i HUI "hui bridge listening name=..."。
// 判定侧：adb forward tcp:<本地口>
// localabstract:hui-bridge-<包名> 后连 127.0.0.1。
// 并发语义：单连接串行服务——同一时刻只服务一个
// 连接，后到连接在 listen backlog 排队，前连接断开
// 后才 accept 下一个；请求逐行处理、逐行回响应。
// 协议：UTF-8 JSON Lines，一行一请求/一响应。
//   {"type":"hello"}
//     -> {"type":"hello","protocol":1,
//         "treeVersion":N,"ops":[...]}
//   {"type":"snapshot"}
//     -> {"type":"snapshot","treeVersion":N,
//         "snapshot":{语义帧快照}}
//   {"type":"program","programId":"p1",
//    "baseVersion":N,"deadlineMs":30000,
//    "steps":[{"op":"tap",
//              "selector":{"identifier":"sem.dark"}},
//             {"op":"setText","selector":{...},
//              "text":"李四"},
//             {"op":"waitNode","selector":{...},
//              "timeoutMs":2000},
//             {"op":"sleep","ms":100}]}
//     -> {"type":"result","programId":"p1",
//         "result":{S2 结果包}}
//   解析/类型错误
//     -> {"type":"error","error":"bad-request"|
//         "unknown-type"|"no-window","message":...}
// 选择器五形（S2）：{"id":身份} / {"identifier":标识}
// / {"label":标签,"role":"button"|编号} /
// {"labelContains":片段} / {"path":结构路径}，
// 可选 "index":n（多命中显式取第几个，不猜）。
// 指令集 v0：tap/longpress/setText/scroll/
// assertNode/assertText/waitNode/waitText/waitGone/
// snapshot/sleep/measureFrames/inspect。inspect 请求
// 一次回 rendering/layout/performance/snapshot，
// hello capabilities 自描述（INSPECT-DESIGN）。baseVersion>0 与当前帧不符整
// 程序拒绝（stale-version 回快照，S2 语义）。
// deadlineMs 默认 30000、上限 60000：步间检查，
// 超时中止回已执行步数（deadline-exceeded）。
// 请求行上限 64KiB、程序步数上限 64。
// 安全边界：只绑 abstract namespace 本地 socket，
// 无网络监听；仅调试包（--debug-bridge 隐含
// debuggable、防篡改关）生成。鉴权（2026-12-24）：
// 启动时 SecureRandom 生成 32 位十六进制 token，
// 经 logcat（hui bridge token=...，普通应用无权
// 读 logcat）给判定侧；全部请求（hello/snapshot/
// program）须带 "token" 字段，无/错 token 回
// unauthorized 且不回快照；token 未设置时一律
// 拒绝（fail-closed）。正式包零注入仍是硬门控，
// 调试包不得分发。执行帧驱动续行（2026-12-24）：
// program 不再 UI 线程一口气同步跑完，传输层逐帧
// 在 main looper 推进一帧（postDelayed 约 16ms
// 续投），wait/sleep 步帧间让出，动画/输入法/触
// 摸事件帧间插得进来；完成 logcat 记
// hui bridge program frames=N elapsedMs=M。
// hello/snapshot/错误等即时响应不走帧驱动。

// JSON 请求解析器（纯 .t，字节级递归下降；未知
// 字段跳过，深度/步数有界，错误具名不静默）。
类 HUI桥解析器
	变量 源 : 文本 = [[]]
	变量 位置 : 整数 = 0
	变量 长度 : 整数 = 0
	变量 错误 : 文本 = [[]]
	// 请求字段（解析请求 填充）。
	变量 类型 : 文本 = [[]]
	变量 令牌 : 文本 = [[]]
	变量 程序标识 : 文本 = [[]]
	变量 基版本 : 整数 = 0
	变量 截止毫秒 : 整数 = 30000
	变量 指令表 : HUI语义指令[64]
	变量 指令数 : 整数 = 0

	方法 字节() : 整数
		如果 位置 >= 长度 则
			返回 0
		结束 如果
		返回 文本取字节(源, 位置)
	结束 方法

	方法 跳空白()
		变量 继续 : 逻辑型 = 真
		循环(继续)
			变量 b : 整数 = 字节()
			如果 b == 32 或 b == 9 或 b == 10 或 b == 13 则
				位置 = 位置 + 1
			否则
				继续 = 假
			结束 如果
		结束 循环
	结束 方法

	方法 吃(目标 : 整数) : 逻辑型
		跳空白()
		如果 字节() == 目标 则
			位置 = 位置 + 1
			返回 真
		结束 如果
		返回 假
	结束 方法

	方法 期望(目标 : 整数, 名 : 文本) : 逻辑型
		如果 吃(目标) 则
			返回 真
		结束 如果
		错误 = [[期望 ]] + 名 + [[ 于字节 ]] + 位置.到文本()
		返回 假
	结束 方法

	方法 十六进制四位() : 整数
		变量 值 : 整数 = 0
		变量 i : 整数 = 0
		循环(i < 4)
			变量 b : 整数 = 字节()
			变量 数字 : 整数 = -1
			如果 b >= 48 且 b <= 57 则
				数字 = b - 48
			结束 如果
			如果 b >= 65 且 b <= 70 则
				数字 = b - 55
			结束 如果
			如果 b >= 97 且 b <= 102 则
				数字 = b - 87
			结束 如果
			如果 数字 < 0 则
				错误 = [[unicode 转义非法于字节 ]] + 位置.到文本()
				返回 0
			结束 如果
			值 = 值 * 16 + 数字
			位置 = 位置 + 1
			i = i + 1
		结束 循环
		返回 值
	结束 方法

	方法 解析字符串() : 文本
		跳空白()
		如果 字节() != 34 则
			错误 = [[期望字符串于字节 ]] + 位置.到文本()
			返回 [[]]
		结束 如果
		位置 = 位置 + 1
		变量 结果 : 文本 = [[]]
		变量 继续 : 逻辑型 = 真
		循环(继续)
			变量 b : 整数 = 字节()
			如果 b == 0 则
				错误 = [[字符串未闭合]]
				返回 结果
			结束 如果
			如果 b == 34 则
				位置 = 位置 + 1
				返回 结果
			结束 如果
			如果 b == 92 则
				位置 = 位置 + 1
				变量 e : 整数 = 字节()
				位置 = 位置 + 1
				变量 已处理 : 逻辑型 = 真
				如果 e == 34 则
					结果 = 结果 + [["]]
				否则 e == 92
					结果 = 结果 + [[\]]
				否则 e == 47
					结果 = 结果 + [[/]]
				否则 e == 98
					结果 = 结果 + HUI文本.码点文本(8)
				否则 e == 102
					结果 = 结果 + HUI文本.码点文本(12)
				否则 e == 110
					结果 = 结果 + HUI文本.码点文本(10)
				否则 e == 114
					结果 = 结果 + HUI文本.码点文本(13)
				否则 e == 116
					结果 = 结果 + HUI文本.码点文本(9)
				否则 e == 117
					结果 = 结果 + 解析unicode转义()
				否则
					已处理 = 假
				结束 如果
				如果 已处理 == 假 则
					错误 = [[非法转义于字节 ]] + 位置.到文本()
					返回 结果
				结束 如果
			否则
				变量 宽 : 整数 = HUI文本.码点字节宽(源, 位置)
				如果 宽 <= 0 则
					宽 = 1
				结束 如果
				结果 = 结果 + HUI文本.截取(源, 位置, 宽)
				位置 = 位置 + 宽
			结束 如果
		结束 循环
		返回 结果
	结束 方法

	方法 解析unicode转义() : 文本
		变量 码点 : 整数 = 十六进制四位()
		如果 码点 >= 55296 且 码点 <= 56319 则
			如果 字节() == 92 且 文本取字节(源, 位置 + 1) == 117 则
				位置 = 位置 + 2
				变量 低 : 整数 = 十六进制四位()
				如果 低 >= 56320 且 低 <= 57343 则
					码点 = 65536 + (码点 - 55296) * 1024 + (低 - 56320)
				结束 如果
			结束 如果
		结束 如果
		返回 HUI文本.码点文本(码点)
	结束 方法

	方法 解析整数() : 整数
		跳空白()
		变量 负 : 逻辑型 = 假
		如果 字节() == 45 则
			负 = 真
			位置 = 位置 + 1
		结束 如果
		变量 值 : 整数 = 0
		变量 有数字 : 逻辑型 = 假
		循环(字节() >= 48 且 字节() <= 57)
			值 = 值 * 10 + (字节() - 48)
			位置 = 位置 + 1
			有数字 = 真
		结束 循环
		如果 有数字 == 假 则
			错误 = [[期望数字于字节 ]] + 位置.到文本()
			返回 0
		结束 如果
		如果 字节() == 46 则
			位置 = 位置 + 1
			循环(字节() >= 48 且 字节() <= 57)
				位置 = 位置 + 1
			结束 循环
		结束 如果
		如果 字节() == 101 或 字节() == 69 则
			位置 = 位置 + 1
			如果 字节() == 43 或 字节() == 45 则
				位置 = 位置 + 1
			结束 如果
			循环(字节() >= 48 且 字节() <= 57)
				位置 = 位置 + 1
			结束 循环
		结束 如果
		如果 负 则
			返回 -值
		结束 如果
		返回 值
	结束 方法

	// 数字原文（scroll delta 小数形保真）。
	方法 解析数字文本() : 文本
		跳空白()
		变量 起 : 整数 = 位置
		如果 字节() == 45 则
			位置 = 位置 + 1
		结束 如果
		循环(字节() >= 48 且 字节() <= 57)
			位置 = 位置 + 1
		结束 循环
		如果 字节() == 46 则
			位置 = 位置 + 1
			循环(字节() >= 48 且 字节() <= 57)
				位置 = 位置 + 1
			结束 循环
		结束 如果
		如果 位置 == 起 则
			错误 = [[期望数字于字节 ]] + 位置.到文本()
			返回 [[]]
		结束 如果
		返回 HUI文本.截取(源, 起, 位置 - 起)
	结束 方法

	方法 跳过值(深度 : 整数) : 逻辑型
		如果 深度 > 16 则
			错误 = [[JSON 嵌套过深]]
			返回 假
		结束 如果
		跳空白()
		变量 b : 整数 = 字节()
		如果 b == 34 则
			解析字符串()
			返回 HUI文本.是否为空(错误)
		结束 如果
		如果 b == 123 则
			位置 = 位置 + 1
			如果 吃(125) 则
				返回 真
			结束 如果
			变量 继续 : 逻辑型 = 真
			循环(继续)
				解析字符串()
				如果 期望(58, [[冒号]]) == 假 则
					返回 假
				结束 如果
				如果 跳过值(深度 + 1) == 假 则
					返回 假
				结束 如果
				如果 吃(44) 则
					继续 = 真
				否则
					继续 = 假
				结束 如果
			结束 循环
			返回 期望(125, [[右花括号]])
		结束 如果
		如果 b == 91 则
			位置 = 位置 + 1
			如果 吃(93) 则
				返回 真
			结束 如果
			变量 继续 : 逻辑型 = 真
			循环(继续)
				如果 跳过值(深度 + 1) == 假 则
					返回 假
				结束 如果
				如果 吃(44) 则
					继续 = 真
				否则
					继续 = 假
				结束 如果
			结束 循环
			返回 期望(93, [[右方括号]])
		结束 如果
		变量 起 : 整数 = 位置
		变量 继续 : 逻辑型 = 真
		循环(继续)
			变量 c : 整数 = 字节()
			如果 c == 0 或 c == 44 或 c == 125 或 c == 93 或 c == 32 或 c == 9 或 c == 10 或 c == 13 则
				继续 = 假
			否则
				位置 = 位置 + 1
			结束 如果
		结束 循环
		如果 位置 == 起 则
			错误 = [[非法 JSON 值于字节 ]] + 位置.到文本()
			返回 假
		结束 如果
		返回 真
	结束 方法

	方法 角色编号(名 : 文本) : 整数
		变量 r : 整数 = 0
		循环(r <= 26)
			如果 HUI绘制工具.文本相同(HUI语义桥.角色名(r), 名) 则
				返回 r
			结束 如果
			r = r + 1
		结束 循环
		返回 -1
	结束 方法

	方法 解析角色值(选择器 : HUI语义选择器, 已定 : 逻辑型)
		跳空白()
		如果 字节() == 34 则
			变量 名 : 文本 = 解析字符串()
			选择器.角色 = 角色编号(名)
			如果 选择器.角色 < 0 则
				错误 = [[未知角色 ]] + 名
			结束 如果
		否则
			选择器.角色 = 解析整数()
		结束 如果
		如果 已定 == 假 则
			选择器.种类 = 3
		结束 如果
	结束 方法

	方法 解析选择器() : HUI语义选择器
		变量 选择器 : HUI语义选择器 = 创建 HUI语义选择器
		变量 已定 : 逻辑型 = 假
		如果 期望(123, [[选择器左花括号]]) == 假 则
			返回 选择器
		结束 如果
		如果 吃(125) 则
			错误 = [[选择器为空]]
			返回 选择器
		结束 如果
		变量 继续 : 逻辑型 = 真
		循环(继续)
			变量 键 : 文本 = 解析字符串()
			如果 期望(58, [[冒号]]) == 假 则
				返回 选择器
			结束 如果
			变量 已处理 : 逻辑型 = 真
			如果 HUI绘制工具.文本相同(键, [[identifier]]) 则
				选择器.种类 = 2
				选择器.标识 = 解析字符串()
				已定 = 真
			否则 HUI绘制工具.文本相同(键, [[id]]) 则
				选择器.种类 = 1
				选择器.身份 = 解析字符串()
				已定 = 真
			否则 HUI绘制工具.文本相同(键, [[label]]) 则
				选择器.种类 = 3
				选择器.标签 = 解析字符串()
				已定 = 真
			否则 HUI绘制工具.文本相同(键, [[labelContains]]) 则
				选择器.种类 = 4
				选择器.标签 = 解析字符串()
				已定 = 真
			否则 HUI绘制工具.文本相同(键, [[path]]) 则
				选择器.种类 = 5
				选择器.路径 = 解析字符串()
				已定 = 真
			否则 HUI绘制工具.文本相同(键, [[role]]) 则
				解析角色值(选择器, 已定)
			否则 HUI绘制工具.文本相同(键, [[index]]) 则
				选择器.索引 = 解析整数()
			否则
				已处理 = 假
			结束 如果
			如果 已处理 == 假 则
				如果 跳过值(0) == 假 则
					返回 选择器
				结束 如果
			结束 如果
			如果 吃(44) 则
				继续 = 真
			否则
				继续 = 假
			结束 如果
		结束 循环
		期望(125, [[选择器右花括号]])
		如果 已定 == 假 且 HUI文本.是否为空(错误) 则
			错误 = [[选择器缺 id/identifier/label/labelContains/path]]
		结束 如果
		返回 选择器
	结束 方法

	方法 解析参数值() : 文本
		跳空白()
		如果 字节() == 34 则
			返回 解析字符串()
		结束 如果
		返回 解析数字文本()
	结束 方法

	方法 解析指令() : HUI语义指令
		变量 指令 : HUI语义指令 = 创建 HUI语义指令
		如果 期望(123, [[指令左花括号]]) == 假 则
			返回 指令
		结束 如果
		如果 吃(125) 则
			错误 = [[指令为空]]
			返回 指令
		结束 如果
		变量 继续 : 逻辑型 = 真
		循环(继续)
			变量 键 : 文本 = 解析字符串()
			如果 期望(58, [[冒号]]) == 假 则
				返回 指令
			结束 如果
			变量 已处理 : 逻辑型 = 真
			如果 HUI绘制工具.文本相同(键, [[op]]) 则
				指令.操作 = 解析字符串()
			否则 HUI绘制工具.文本相同(键, [[selector]]) 则
				指令.选择器 = 解析选择器()
			否则 HUI绘制工具.文本相同(键, [[text]]) 则
				指令.参数 = 解析字符串()
			否则 HUI绘制工具.文本相同(键, [[param]]) 则
				指令.参数 = 解析参数值()
			否则 HUI绘制工具.文本相同(键, [[delta]]) 则
				指令.参数 = 解析参数值()
			否则 HUI绘制工具.文本相同(键, [[timeoutMs]]) 则
				指令.超时毫秒 = 解析整数()
			否则 HUI绘制工具.文本相同(键, [[ms]]) 则
				指令.参数 = 解析整数().到文本()
			否则
				已处理 = 假
			结束 如果
			如果 已处理 == 假 则
				如果 跳过值(0) == 假 则
					返回 指令
				结束 如果
			结束 如果
			如果 吃(44) 则
				继续 = 真
			否则
				继续 = 假
			结束 如果
		结束 循环
		期望(125, [[指令右花括号]])
		如果 HUI文本.是否为空(指令.操作) 且 HUI文本.是否为空(错误) 则
			错误 = [[指令缺 op]]
		结束 如果
		返回 指令
	结束 方法

	方法 解析步表() : 逻辑型
		如果 期望(91, [[steps 左方括号]]) == 假 则
			返回 假
		结束 如果
		如果 吃(93) 则
			返回 真
		结束 如果
		变量 步继续 : 逻辑型 = 真
		循环(步继续)
			如果 指令数 >= 64 则
				错误 = [[程序步数超上限 64]]
				返回 假
			结束 如果
			指令表[指令数] = 解析指令()
			指令数 = 指令数 + 1
			如果 HUI文本.是否为空(错误) == 假 则
				返回 假
			结束 如果
			如果 吃(44) 则
				步继续 = 真
			否则
				步继续 = 假
			结束 如果
		结束 循环
		返回 期望(93, [[steps 右方括号]])
	结束 方法

	方法 解析请求(请求行 : 文本) : 逻辑型
		源 = 请求行
		位置 = 0
		长度 = HUI文本.字节长度(请求行)
		错误 = [[]]
		类型 = [[]]
		令牌 = [[]]
		程序标识 = [[]]
		基版本 = 0
		截止毫秒 = 30000
		指令数 = 0
		如果 期望(123, [[请求左花括号]]) == 假 则
			返回 假
		结束 如果
		如果 吃(125) 则
			错误 = [[请求为空]]
			返回 假
		结束 如果
		变量 继续 : 逻辑型 = 真
		循环(继续)
			变量 键 : 文本 = 解析字符串()
			如果 期望(58, [[冒号]]) == 假 则
				返回 假
			结束 如果
			变量 已处理 : 逻辑型 = 真
			如果 HUI绘制工具.文本相同(键, [[type]]) 则
				类型 = 解析字符串()
			否则 HUI绘制工具.文本相同(键, [[token]]) 则
				令牌 = 解析字符串()
			否则 HUI绘制工具.文本相同(键, [[programId]]) 则
				程序标识 = 解析字符串()
			否则 HUI绘制工具.文本相同(键, [[baseVersion]]) 则
				基版本 = 解析整数()
			否则 HUI绘制工具.文本相同(键, [[deadlineMs]]) 则
				截止毫秒 = 解析整数()
			否则 HUI绘制工具.文本相同(键, [[steps]]) 则
				如果 解析步表() == 假 则
					返回 假
				结束 如果
			否则
				已处理 = 假
			结束 如果
			如果 已处理 == 假 则
				如果 跳过值(0) == 假 则
					返回 假
				结束 如果
			结束 如果
			如果 吃(44) 则
				继续 = 真
			否则
				继续 = 假
			结束 如果
		结束 循环
		如果 期望(125, [[请求右花括号]]) == 假 则
			返回 假
		结束 如果
		跳空白()
		如果 位置 < 长度 则
			错误 = [[请求尾部多余字节于 ]] + 位置.到文本()
			返回 假
		结束 如果
		如果 HUI文本.是否为空(错误) == 假 则
			返回 假
		结束 如果
		如果 HUI文本.是否为空(类型) 则
			错误 = [[请求缺 type]]
			返回 假
		结束 如果
		返回 真
	结束 方法
结束 类

// 协议请求状态（帧驱动续行）：开始处理请求返回，
// 即时响应（hello/snapshot/错误/unauthorized）
// 已完成=真带响应行；program 待续行时已完成=假，
// 推进请求一帧逐帧推进，返回响应行或空（未完成）。
类 HUI桥请求状态
	变量 执行器 : HUI语义执行器?
	变量 执行状态 : HUI语义执行状态?
	变量 程序标识 : 文本 = [[]]
	变量 截止 : 整数 = 0
	变量 响应行 : 文本 = [[]]
	变量 已完成 : 逻辑型 = 假
结束 类

// 协议分发（纯 .t）：请求行 -> 请求状态 -> 逐帧推
// 进 -> 响应行。执行器由调用方绑定窗口场景；无头
// 探针同路直测（处理请求 为同步口径保留）。
@全局类
类 HUI桥协议
	@静态
	方法 错误响应(错误码 : 文本, 信息 : 文本) : 文本
		返回 [[{"type":"error","error":]] + HUI语义桥.转义(错误码) + [[,"message":]] + HUI语义桥.转义(信息) + [[}]]
	结束 方法

	@静态
	方法 即时状态(响应行 : 文本) : HUI桥请求状态
		变量 状态 : HUI桥请求状态 = 创建 HUI桥请求状态
		状态.响应行 = 响应行
		状态.已完成 = 真
		返回 状态
	结束 方法

	// program 完成组装结果响应（清执行器截止时刻）。
	@静态
	方法 组装结果响应(状态 : HUI桥请求状态)
		变量 执行器 : HUI语义执行器 = 状态.执行器
		执行器.截止时刻毫秒 = 0
		变量 执行状态 : HUI语义执行状态 = 状态.执行状态
		变量 结果 : HUI语义结果 = 执行状态.结果
		状态.响应行 = [[{"type":"result","programId":]] + HUI语义桥.转义(状态.程序标识) + [[,"deadlineMs":]] + 状态.截止.到文本() + [[,"result":]] + 结果.结果JSON() + [[}]]
		状态.已完成 = 真
	结束 方法

	@静态
	方法 开始处理请求(执行器 : HUI语义执行器, 请求行 : 文本) : HUI桥请求状态
		如果 HUI文本.是否为空(请求行) 则
			返回 即时状态(错误响应([[bad-request]], [[空请求行]]))
		结束 如果
		如果 执行器.场景 == 空 则
			返回 即时状态(错误响应([[no-scene]], [[执行器未绑定场景]]))
		结束 如果
		变量 解析器 : HUI桥解析器 = 创建 HUI桥解析器
		如果 解析器.解析请求(请求行) == 假 则
			返回 即时状态(错误响应([[bad-request]], 解析器.错误))
		结束 如果
		如果 HUI调试桥.令牌匹配(解析器.令牌) == 假 则
			返回 即时状态(错误响应([[unauthorized]], [[token 缺失或不符]]))
		结束 如果
		如果 HUI绘制工具.文本相同(解析器.类型, [[hello]]) 或 HUI绘制工具.文本相同(解析器.类型, [[ping]]) 则
			变量 帧 : HUI语义帧 = 执行器.当前帧()
			返回 即时状态([[{"type":"hello","protocol":1,"treeVersion":]] + 帧.版本.到文本() + [[,"capabilities":["snapshot","program","inspect","measureFrames","layoutDiagnostics","frameStats"],"ops":["tap","longpress","setText","scroll","assertNode","assertText","waitNode","waitText","waitGone","snapshot","sleep","measureFrames","inspect"]}]])
		结束 如果
		如果 HUI绘制工具.文本相同(解析器.类型, [[snapshot]]) 则
			变量 帧 : HUI语义帧 = 执行器.当前帧()
			变量 场景引用 : HUI语义场景 = 执行器.场景
			返回 即时状态([[{"type":"snapshot","treeVersion":]] + 帧.版本.到文本() + [[,"rendering":{"carrier":]] + HUI语义桥.转义(场景引用.取载体名()) + [[,"density":]] + HUI文本.格式化小数(帧.密度) + [[,"frameStats":]] + HUI语义检查.帧统计JSON() + [[},"snapshot":]] + HUI语义桥.快照JSON(帧) + [[}]])
		结束 如果
		如果 HUI绘制工具.文本相同(解析器.类型, [[inspect]]) 则
			变量 帧 : HUI语义帧 = 执行器.当前帧()
			变量 场景引用 : HUI语义场景 = 执行器.场景
			返回 即时状态([[{"type":"inspect","treeVersion":]] + 帧.版本.到文本() + [[,"inspect":]] + HUI语义检查.检查JSON(场景引用, 帧, 真) + [[}]])
		结束 如果
		如果 HUI绘制工具.文本相同(解析器.类型, [[program]]) 则
			变量 截止 : 整数 = 解析器.截止毫秒
			如果 截止 < 0 则
				截止 = 0
			结束 如果
			如果 截止 > 60000 则
				截止 = 60000
			结束 如果
			变量 表 : HUI语义指令[解析器.指令数]
			变量 i : 整数 = 0
			循环(i < 解析器.指令数)
				表[i] = 解析器.指令表[i]
				i = i + 1
			结束 循环
			变量 场景 : HUI语义场景 = 执行器.场景
			如果 截止 > 0 则
				执行器.截止时刻毫秒 = 场景.现在毫秒() + 截止
			否则
				执行器.截止时刻毫秒 = 0
			结束 如果
			变量 状态 : HUI桥请求状态 = 创建 HUI桥请求状态
			状态.执行器 = 执行器
			状态.程序标识 = 解析器.程序标识
			状态.截止 = 截止
			状态.执行状态 = 执行器.开始执行(表, 解析器.基版本)
			变量 执行状态 : HUI语义执行状态 = 状态.执行状态
			如果 执行状态.完成 则
				组装结果响应(状态)
			结束 如果
			返回 状态
		结束 如果
		返回 即时状态(错误响应([[unknown-type]], [[未知请求类型 ]] + 解析器.类型))
	结束 方法

	// 推进一帧：完成返回响应行，未完成返回空文本。
	@静态
	方法 推进请求一帧(状态 : HUI桥请求状态) : 文本
		如果 状态.已完成 则
			返回 状态.响应行
		结束 如果
		变量 执行器 : HUI语义执行器 = 状态.执行器
		变量 执行状态 : HUI语义执行状态 = 状态.执行状态
		如果 执行器.推进一帧(执行状态) 则
			组装结果响应(状态)
			返回 状态.响应行
		结束 如果
		返回 [[]]
	结束 方法

	// 同步口径（无头探针/进程内）：开始 + 循环推进，
	// 推进间场景.等待(50) 虚拟步进，同执行器同步路。
	@静态
	方法 处理请求(执行器 : HUI语义执行器, 请求行 : 文本) : 文本
		变量 状态 : HUI桥请求状态 = 开始处理请求(执行器, 请求行)
		循环(状态.已完成 == 假)
			推进请求一帧(状态)
			如果 状态.已完成 == 假 则
				变量 场景 : HUI语义场景 = 执行器.场景
				场景.等待(50)
			结束 如果
		结束 循环
		返回 状态.响应行
	结束 方法
结束 类

// token 持有者：存实例字段（静态文本字段在 APK
// 降解类型不符，主机轮实证；静态对象字段口径同
// 窗口就绪钩子处理器）。独立类避免无头探针拉入
// 窗口/@code 传输面。
类 HUI桥令牌
	变量 值 : 文本 = [[]]
	@静态
	变量 实例引用 : HUI桥令牌?

	@静态
	方法 取实例() : HUI桥令牌
		如果 实例引用 == 空 则
			实例引用 = 创建 HUI桥令牌
		结束 如果
		变量 实例 : HUI桥令牌 = 实例引用
		返回 实例
	结束 方法

	@静态
	方法 设置(令牌 : 文本)
		取实例().值 = 令牌
	结束 方法

	@静态
	方法 取() : 文本
		返回 取实例().值
	结束 方法
结束 类

// 调试桥处理器：--debug-bridge 注入登记后，窗口
// 就绪时启动传输；请求在 UI 线程以当前窗口场景
// 执行（触摸回退/模态陷阱与真手指同口径）。
类 HUI调试桥 : HUI窗口就绪处理器
	@静态
	变量 窗口引用 : HUI窗口?
	@静态
	变量 已启动 : 逻辑型 = 假
	// 在飞请求状态（单连接串行，同一时刻至多一个；
	// 静态对象字段口径同窗口引用）。
	@静态
	变量 当前请求 : HUI桥请求状态?
	@静态
	方法 设置令牌(令牌 : 文本)
		HUI桥令牌.设置(令牌)
	结束 方法

	// 常量时间比较（长度差也计入，不提前返回）；
	// 期望令牌为空（未启动传输）一律拒绝。
	@静态
	方法 令牌匹配(候选 : 文本) : 逻辑型
		变量 期望 : 文本 = HUI桥令牌.取()
		变量 期望长 : 整数 = HUI文本.字节长度(期望)
		变量 候选长 : 整数 = HUI文本.字节长度(候选)
		如果 期望长 == 0 则
			返回 假
		结束 如果
		变量 差 : 整数 = 期望长 - 候选长
		如果 差 < 0 则
			差 = -差
		结束 如果
		变量 上限 : 整数 = 期望长
		如果 候选长 > 上限 则
			上限 = 候选长
		结束 如果
		变量 i : 整数 = 0
		循环(i < 上限)
			变量 a : 整数 = 0
			变量 b : 整数 = 0
			如果 i < 期望长 则
				a = 文本取字节(期望, i)
			结束 如果
			如果 i < 候选长 则
				b = 文本取字节(候选, i)
			结束 如果
			变量 异或 : 整数 = a - b
			如果 异或 < 0 则
				异或 = -异或
			结束 如果
			差 = 差 + 异或
			i = i + 1
		结束 循环
		返回 差 == 0
	结束 方法

	@静态
	方法 注册()
		HUI渲染统计.设置启用(真)
		如果 HUI窗口就绪钩子.处理器 == 空 则
			变量 处理器 : HUI调试桥 = 创建 HUI调试桥
			HUI窗口就绪钩子.登记(处理器)
		结束 如果
	结束 方法

	方法 窗口就绪(窗口 : HUI窗口)
		窗口引用 = 窗口
		如果 已启动 == 假 则
			已启动 = 真
			HUI桥传输.启动()
		结束 如果
	结束 方法

	// 帧驱动入口：开始处理，返回响应行或空（待续行，
	// 传输层逐帧调 静态推进请求一帧 直至非空）。
	@静态
	方法 静态开始处理请求行(请求行 : 文本) : 文本
		如果 窗口引用 == 空 则
			返回 HUI桥协议.错误响应([[no-window]], [[窗口未就绪]])
		结束 如果
		变量 窗口 : HUI窗口 = 窗口引用
		变量 根 : 组件基类 = 窗口.取根布局()
		变量 宽 : 小数 = 411.0
		变量 高 : 小数 = 914.0
		如果 根 != 空 则
			如果 根.实际宽度 > 0.0 则
				宽 = 根.实际宽度
			结束 如果
			如果 根.实际高度 > 0.0 则
				高 = 根.实际高度
			结束 如果
		结束 如果
		// 密度走窗口双载体口径: 表面密度只在原生光栅
		// 设置表面时登记, 安卓载体恒 0 (device107 快照
		// density=1、bounds px 错位, FRAME 触摸落空)。
		变量 密度 : 小数 = 窗口.取密度()
		如果 密度 <= 0.0 则
			密度 = 组件基类.表面密度
		结束 如果
		如果 密度 <= 0.0 则
			密度 = 1.0
		结束 如果
		变量 执行器 : HUI语义执行器 = 窗口.创建语义执行器(密度, 宽, 高)
		变量 状态 : HUI桥请求状态 = HUI桥协议.开始处理请求(执行器, 请求行)
		当前请求 = 状态
		如果 状态.已完成 则
			返回 状态.响应行
		结束 如果
		返回 [[]]
	结束 方法

	@静态
	方法 静态推进请求一帧() : 文本
		如果 当前请求 == 空 则
			返回 HUI桥协议.错误响应([[no-window]], [[无在飞请求]])
		结束 如果
		变量 状态 : HUI桥请求状态 = 当前请求
		返回 HUI桥协议.推进请求一帧(状态)
	结束 方法

结束 类

// 传输层（@code Java，与 .t 协议严格分方法）：
// abstract namespace LocalServerSocket，单连接
// 串行，读行后投递 UI 线程帧驱动执行：首帧开始
// 处理，未完成 postDelayed 约 16ms 逐帧续投推进
// 一帧（帧间 looper 处理动画/输入法/触摸），完成
// latch 放行回响应并 logcat 记 frames/elapsedMs。
// latch 超时 70s 口径不变（deadlineMs 上限 60s）。
// 双载体同路：安卓窗口本为 Java/Canvas；原生窗口
// 绘制/触摸仍原生表面，本传输只在调试包扩 Java
// 面（不称原生零 Java，正式包整段不生成）。
类 HUI桥传输
	@code
	public static volatile boolean huiBridgeStarted = false;
	public static String huiBridgeName = "";
	public static class HuiBridgeTask implements Runnable {
		public String line;
		public String result;
		public java.util.concurrent.CountDownLatch latch;
		public android.os.Handler handler;
		public boolean started = false;
		public int frames = 0;
		public long startNanos = 0;
		public void run() {
			try {
				if (!started) {
					started = true;
					startNanos = System.nanoTime();
					result = #mem<HUI调试桥.静态开始处理请求行>(line);
				} else {
					frames++;
					result = #mem<HUI调试桥.静态推进请求一帧>();
				}
			} catch (Throwable e) {
				result = "{\"type\":\"error\",\"error\":\"internal\",\"message\":\"bridge handler failed\"}";
			}
			if (result == null || result.length() == 0) {
				// program 待续行: 下一帧再推进, 本帧让出
				// looper 给动画/输入法/触摸事件。
				result = null;
				if (handler.postDelayed(this, 16)) {
					return;
				}
				result = "{\"type\":\"error\",\"error\":\"internal\",\"message\":\"main looper post failed\"}";
			}
			if (frames > 0) {
				long elapsedMs = (System.nanoTime()
					- startNanos) / 1000000;
				android.util.Log.i("HUI",
					"hui bridge program frames=" + frames
					+ " elapsedMs=" + elapsedMs);
			}
			latch.countDown();
		}
	}
	public static class HuiBridgeThread extends Thread {
		public void run() {
			huiBridgeServe();
		}
	}
	public static void huiBridgeStart() {
		if (huiBridgeStarted) return;
		huiBridgeStarted = true;
		HuiBridgeThread thread = new HuiBridgeThread();
		thread.setDaemon(true);
		thread.setName("hui-bridge");
		thread.start();
	}
	public static String huiBridgeDispatch(String line) {
		HuiBridgeTask task = new HuiBridgeTask();
		task.line = line;
		task.latch = new java.util.concurrent.CountDownLatch(1);
		android.os.Handler handler = new android.os.Handler(
			android.os.Looper.getMainLooper());
		task.handler = handler;
		if (!handler.post(task)) {
			return "{\"type\":\"error\",\"error\":\"internal\",\"message\":\"main looper post failed\"}";
		}
		try {
			if (!task.latch.await(70,
					java.util.concurrent.TimeUnit.SECONDS)) {
				return "{\"type\":\"error\",\"error\":\"timeout\",\"message\":\"bridge dispatch timeout\"}";
			}
		} catch (InterruptedException e) {
			return "{\"type\":\"error\",\"error\":\"internal\",\"message\":\"bridge dispatch interrupted\"}";
		}
		if (task.result == null) {
			return "{\"type\":\"error\",\"error\":\"internal\",\"message\":\"bridge handler returned null\"}";
		}
		return task.result;
	}
	public static void huiBridgeClient(
			android.net.LocalSocket client) throws Exception {
		java.io.BufferedReader reader = new java.io.BufferedReader(
			new java.io.InputStreamReader(
				client.getInputStream(), "UTF-8"));
		java.io.BufferedWriter writer = new java.io.BufferedWriter(
			new java.io.OutputStreamWriter(
				client.getOutputStream(), "UTF-8"));
		String line = reader.readLine();
		while (line != null) {
			String response;
			if (line.length() > 65536) {
				response = "{\"type\":\"error\",\"error\":\"bad-request\",\"message\":\"request line too long\"}";
			} else {
				response = huiBridgeDispatch(line);
			}
			writer.write(response);
			writer.write("\n");
			writer.flush();
			line = reader.readLine();
		}
	}
	public static void huiBridgeServe() {
		String pkg = "unknown";
		try {
			android.content.Context app =
				#mem<安卓应用.取安卓应用>();
			if (app != null) pkg = app.getPackageName();
		} catch (Throwable e) {
		}
		huiBridgeName = "hui-bridge-" + pkg;
		byte[] tokenBytes = new byte[16];
		new java.security.SecureRandom().nextBytes(tokenBytes);
		StringBuilder tokenHex = new StringBuilder();
		for (byte tb : tokenBytes) {
			tokenHex.append(String.format("%02x", tb & 0xff));
		}
		String bridgeToken = tokenHex.toString();
		#mem<HUI调试桥.设置令牌>(bridgeToken);
		android.util.Log.i("HUI",
			"hui bridge token=" + bridgeToken);
		android.net.LocalServerSocket server = null;
		try {
			server = new android.net.LocalServerSocket(
				huiBridgeName);
		} catch (Throwable e) {
			android.util.Log.e("HUI",
				"hui bridge listen failed name="
				+ huiBridgeName + " err=" + e);
			return;
		}
		android.util.Log.i("HUI",
			"hui bridge listening name=" + huiBridgeName);
		while (true) {
			android.net.LocalSocket client = null;
			try {
				client = server.accept();
				android.util.Log.i("HUI",
					"hui bridge client connected");
				huiBridgeClient(client);
				android.util.Log.i("HUI",
					"hui bridge client disconnected");
			} catch (Throwable e) {
				android.util.Log.i("HUI",
					"hui bridge client error err=" + e);
				try {
					Thread.sleep(200);
				} catch (InterruptedException ignored) {
				}
			} finally {
				if (client != null) {
					try {
						client.close();
					} catch (Throwable ignored) {
					}
				}
			}
		}
	}
	@end

	@静态
	方法 启动()
		@code
		huiBridgeStart();
		@end
	结束 方法
结束 类
