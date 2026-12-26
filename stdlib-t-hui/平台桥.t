包名 结绳.HUI

// HUI 平台桥：分载体后端（用户 2026-12-21 定：分载体做，
// 原生能不用 Java 就不用；能用 .t 自己实现的别用 Java/C/C++）。
// - 安卓窗口：HUI安卓宿主 用基本库 画板 作全屏表面，
//   HUI安卓画布 适配基本库 Canvas/Paint，触摸走基本库事件。
// - 安卓原生窗口：HUI窗口 标 @原生表面，入口窗口继承它时
//   编译器开启原生表面通道（carrier DEX 不再 takeSurface/
//   takeInputQueue(null)），表面/触摸/配置经运行时回调进
//   本类原生方法，绘制走纯 .t HUI光栅画布 + HUI字形，
//   帧缓冲经 原生表面提交 交 ANativeWindow。绘制与触摸
//   不进 Java View/Canvas 通道；DEX 载体类仍保留（生命
//   周期/权限派发）。
// 两条路的分支都写 如果 原生表面是否启用()，lowering 只
// 降被选分支：原生包不引用安卓宿主/适配器/Paint 测量，
// 安卓窗口包不引用原生表面原语/光栅/字形。
// inset：targetSdk 35 edge-to-edge 双载体均全屏
// (device92 状态栏令牌恒 0、用户主屏亲测原生内容
// 顶到状态栏下)。阶段 C 修复: 状态栏高读
// getInsets + getInsetsIgnoringVisibility + 系统
// dimen status_bar_height 三路取大 (虚拟屏无状态
// 栏 inset 时 dimen 仍给真实高), 内容顶偏移 =
// 状态栏高 - 宿主屏位顶 (系统已避让时不双扣),
// 双载体同口径: 安卓窗口绘制平移/触摸扣减/无障碍
// bounds 偏移, 原生有效内容上取 content rect 与
// 状态偏移大者 (触摸/光栅偏移/无障碍同源)。背景
// 仍填满整表面, 状态栏区由背景色填充。

// 安卓窗口文本测量（Paint）：与 HUI安卓画布 绘制同通道。
// 测量专用画笔与绘制画笔分开（旧坑：测量改共享画笔颜色
// 透明致文字无像素，2026-12-21 真机 device12）。
@全局类
类 HUI安卓测量
	@静态
	变量 测量画笔 : 画笔对象?

	@静态
	方法 配置测量画笔(字号 : 小数, 粗体 : 逻辑型) : 画笔对象
		如果 测量画笔 == 空 则
			测量画笔 = 画笔对象.创建画笔()
		结束 如果
		测量画笔.文字大小 = (字号 : 单精度小数)
		测量画笔.粗体文本 = 粗体
		返回 测量画笔
	结束 方法

	@静态
	方法 测量宽度(文本内容 : 文本, 字号 : 小数, 粗体 : 逻辑型) : 小数
		变量 画笔 : 画笔对象 = 配置测量画笔(字号, 粗体)
		返回 画笔.测量文字宽度(文本内容)
	结束 方法

	@静态
	方法 测量高度(字号 : 小数, 粗体 : 逻辑型) : 小数
		变量 画笔 : 画笔对象 = 配置测量画笔(字号, 粗体)
		返回 画笔.文字高度
	结束 方法

	@静态
	方法 测量上升(字号 : 小数, 粗体 : 逻辑型) : 小数
		变量 画笔 : 画笔对象 = 配置测量画笔(字号, 粗体)
		返回 画笔.文字上升
	结束 方法
结束 类

// 安卓玻璃 backdrop 缓存槽 (perf 2026-12-25): 降采样
// 小图已预混合面色, 键=矩形dp+半径+sigma+面色+累积
// 变换+内容/滚动/子滚动/布局代次+密度+状态顶。命中
// 只 drawBitmap 小图: 免整帧离屏软件光栅+整图贴回+
// 区域取像素+降采样+三遍模糊+置像素。宿主据上帧全
// 命中切硬件直绘 (见 HUI安卓宿主.绘制宿主)。
类 HUI安卓玻璃缓存槽
	变量 有效 : 逻辑型 = 假
	变量 左 : 小数 = 0.0
	变量 上 : 小数 = 0.0
	变量 宽 : 小数 = 0.0
	变量 高 : 小数 = 0.0
	变量 半径 : 小数 = 0.0
	变量 模糊 : 小数 = 0.0
	变量 面色 : 整数 = 0
	变量 累缩放 : 小数 = 1.0
	变量 累移横 : 小数 = 0.0
	变量 累移纵 : 小数 = 0.0
	变量 内容代次 : 整数 = -1
	变量 滚动代次 : 整数 = -1
	变量 子滚动代次 : 整数 = -1
	变量 布局代次 : 整数 = -1
	变量 密度 : 小数 = 0.0
	变量 状态顶 : 小数 = 0.0
	变量 小图 : 位图对象?
	变量 小图宽 : 整数 = 0
	变量 小图高 : 整数 = 0
	变量 内左 : 整数 = 0
	变量 内上 : 整数 = 0
	变量 内右 : 整数 = 0
	变量 内下 : 整数 = 0
	变量 目标左 : 小数 = 0.0
	变量 目标上 : 小数 = 0.0
	变量 最近使用 : 整数 = 0
	// 存入帧号 (drawer-blur 2026-12-26): 捕获遍存入的
	// 槽同帧呈现遍必命中, 代次在两遍间被绘制期标脏
	// 递增也不失效 (命中时刷新槽代次供后续硬件帧)。
	变量 存储帧号 : 整数 = -1
结束 类

// 安卓窗口画布适配器：HUI画笔 字段同步到基本库 Paint 后
// 调 Canvas 叶子。坐标 dp（宿主已按密度缩放画布）。
类 HUI安卓画布 : HUI画布
	// 宿主绘制事件须经本地变量调 设置目标：可空字段接收者
	// 适配器.设置目标(画布) 被 lowering 判未解析占位
	// （TD-F-301 静默），目标画布恒空、组件全不渲染只剩
	// 背景（2026-12-21 device19 安卓窗口回归）。
	变量 目标画布 : 画布对象?
	变量 目标画笔 : 画笔对象?
	// B6 图片位图单槽缓存：像素数组引用/尺寸变化才重建，
	// 原地改像素内容不检出（须换新数组/重新设置像素，
	// 登记偏差）；多图交替绘制逐次重建。
	变量 缓存位图 : 位图对象?
	变量 缓存像素 : 整数[]?
	变量 缓存像素宽 : 整数 = 0
	变量 缓存像素高 : 整数 = 0
	// 毛玻璃 backdrop (安卓窗口): 宿主整帧离屏位图即
	// backdrop 源 (硬件画布像素不可读, 离屏是真方案);
	// 密度/状态顶把 dp 矩形换算到位图像素。捕获自适应:
	// 无玻璃面帧走硬件画布, 玻璃面出现置 玻璃待捕获,
	// 宿主下一帧切离屏 (首帧只叠面色登记偏差), 捕获帧
	// 无玻璃绘制则切回硬件。呈现变换累积平移/均匀缩放
	// 跟踪供矩形映射, 旋转中回退面色。
	变量 玻璃捕获位图 : 位图对象?
	变量 玻璃密度 : 小数 = 1.0
	变量 玻璃状态顶 : 小数 = 0.0
	变量 玻璃本帧数 : 整数 = 0
	变量 玻璃待捕获 : 逻辑型 = 假
	变量 玻璃绘制次数 : 整数 = 0
	变量 变换深度 : 整数 = 0
	变量 累缩放 : 小数 = 1.0
	变量 累移横 : 小数 = 0.0
	变量 累移纵 : 小数 = 0.0
	变量 旋转深度 : 整数 = 0
	变量 变换栈 : 小数[]
	变量 变换栈已建 : 逻辑型 = 假
	变量 玻璃区域像素 : 整数[]?
	变量 玻璃缓冲甲 : 整数[]?
	变量 玻璃缓冲乙 : 整数[]?
	变量 玻璃小图组 : 位图对象[]?
	变量 玻璃小图宽组 : 整数[]?
	变量 玻璃小图高组 : 整数[]?
	变量 玻璃小图轮转 : 整数 = 0
	变量 玻璃缓存组 : HUI安卓玻璃缓存槽[4]
	变量 玻璃缓存时钟 : 整数 = 0
	变量 玻璃缓存命中数 : 整数 = 0
	变量 玻璃缓存未命中数 : 整数 = 0
	变量 玻璃本帧未命中数 : 整数 = 0
	// 宿主每帧 (绘制宿主) 递增, 捕获/呈现两遍同号。
	变量 玻璃帧号 : 整数 = 0
	// 呈现遍标记 (drawer-blur2 2026-12-26): 呈现遍带
	// 本帧捕获位图作采样源, 玻璃面未命中时自愈采样
	// 入槽贴模糊小图, 不再回退面色压锐 backdrop
	// (device130-135 抽屉 grad_in 19.3-23.0 面色口径,
	// 呈现遍未命中+陈旧槽同键未命中即面色帧)。透镜
	// 快照只在捕获遍刷新 (呈现遍离屏已含透镜泡)。
	变量 玻璃呈现遍 : 逻辑型 = 假
	// 液态透镜栏区快照 (2026-12-26): 捕获遍在透镜绘制
	// 时刻读离屏位图快照矩形 (栏体/图标已绘、透镜未
	// 绘) 降采样半分辨率+轻模糊存下; 硬件/呈现遍逐帧
	// 从快照算透镜小图贴回, 不逐帧逼捕获遍 (避呈现遍
	// 未命中回面色坑 device131/132)。快照矩形 dp 以
	// 根坐标存 (累积变换映射后), 密度/状态顶同玻璃。
	// 内容/滚动代次变化由栏玻璃未命中触发捕获遍刷新
	// 快照; 拖动动画不递增内容代次, 快照不失效。
	// 采样非空计数+首次日志为采样源实证针。
	变量 透镜快照像素 : 整数[]?
	变量 透镜快照乙 : 整数[]?
	变量 透镜快照宽 : 整数 = 0
	变量 透镜快照高 : 整数 = 0
	变量 透镜快照左 : 小数 = 0.0
	变量 透镜快照上 : 小数 = 0.0
	变量 透镜快照矩宽 : 小数 = 0.0
	变量 透镜快照矩高 : 小数 = 0.0
	变量 透镜快照密度 : 小数 = 0.0
	变量 透镜快照状态顶 : 小数 = 0.0
	变量 透镜快照有效 : 逻辑型 = 假
	变量 透镜快照非空数 : 整数 = 0
	变量 透镜快照内容代次 : 整数 = -1
	变量 透镜快照滚动代次 : 整数 = -1
	变量 透镜快照布局代次 : 整数 = -1
	变量 透镜目标像素 : 整数[]?
	变量 透镜小图 : 位图对象?
	变量 透镜小图宽 : 整数 = 0
	变量 透镜小图高 : 整数 = 0
	变量 透镜绘制次数 : 整数 = 0
	// 临时 Java 对象复用 (2026-12-25 JNI 全局引用泄漏):
	// 路径/矩形每帧新建是互不相同的新 Java 对象, 各占一个
	// 全局引用槽且无终结器回收; 改单槽缓存同步复用 (绘制
	// 单线程同步使用, 用完即弃, 不嵌套持有)。
	变量 缓存路径 : 绘图路径?
	// 同步画笔 diff 缓存 (perf): 每图元同步九属性=九次
	// JNI setter, 多数图元同色同字号。只写变化字段;
	// 抗锯齿/过滤/线帽/线连接恒定只首同步写一次。
	变量 笔缓存有效 : 逻辑型 = 假
	变量 笔缓存颜色 : 整数 = 0
	变量 笔缓存字号 : 小数 = 0.0
	变量 笔缓存粗体 : 逻辑型 = 假
	变量 笔缓存类型 : 整数 = -1
	变量 笔缓存宽度 : 小数 = 0.0
	变量 笔同步写次数 : 整数 = 0

	方法 取路径() : 绘图路径
		如果 缓存路径 == 空 则
			缓存路径 = 绘图路径.创建路径()
		结束 如果
		缓存路径.清空()
		返回 缓存路径
	结束 方法



	方法 设置目标(画布 : 画布对象)
		目标画布 = 画布
	结束 方法

	// 每遍开始由宿主设置: 位图空表示硬件直绘遍
	// (玻璃面未命中贴陈旧槽/面色并置待捕获); 非空
	// 为捕获遍 (目标离屏) 或呈现遍 (目标硬件, 位图
	// 为本帧捕获位图供未命中自愈采样)。
	方法 设置玻璃帧(位图 : 位图对象, 密度 : 小数, 状态顶 : 小数, 呈现遍 : 逻辑型)
		玻璃捕获位图 = 位图
		玻璃呈现遍 = 呈现遍
		玻璃密度 = 密度
		玻璃状态顶 = 状态顶
		玻璃本帧数 = 0
		玻璃本帧未命中数 = 0
		玻璃待捕获 = 假
		变换深度 = 0
		累缩放 = 1.0
		累移横 = 0.0
		累移纵 = 0.0
		旋转深度 = 0
	结束 方法

	方法 同步画笔(画笔 : HUI画笔) : 画笔对象
		如果 目标画笔 == 空 则
			目标画笔 = 画笔对象.创建画笔()
			笔缓存有效 = 假
		结束 如果
		如果 笔缓存有效 == 假 或 笔缓存颜色 != 画笔.颜色值 则
			目标画笔.颜色值 = 画笔.颜色值
			笔缓存颜色 = 画笔.颜色值
			笔同步写次数 = 笔同步写次数 + 1
		结束 如果
		如果 笔缓存有效 == 假 或 笔缓存字号 != 画笔.文字大小 则
			目标画笔.文字大小 = (画笔.文字大小 : 单精度小数)
			笔缓存字号 = 画笔.文字大小
			笔同步写次数 = 笔同步写次数 + 1
		结束 如果
		如果 笔缓存有效 == 假 或 笔缓存粗体 != 画笔.粗体文本 则
			目标画笔.粗体文本 = 画笔.粗体文本
			笔缓存粗体 = 画笔.粗体文本
			笔同步写次数 = 笔同步写次数 + 1
		结束 如果
		如果 笔缓存有效 == 假 或 笔缓存类型 != 画笔.类型 则
			如果 画笔.类型 == HUI画笔.类型_描边 则
				目标画笔.类型 = 画笔对象.画笔类型_描边
			否则
				目标画笔.类型 = 画笔对象.画笔类型_填充
			结束 如果
			笔缓存类型 = 画笔.类型
			笔同步写次数 = 笔同步写次数 + 1
		结束 如果
		如果 笔缓存有效 == 假 或 笔缓存宽度 != 画笔.宽度 则
			目标画笔.宽度 = (画笔.宽度 : 单精度小数)
			笔缓存宽度 = 画笔.宽度
			笔同步写次数 = 笔同步写次数 + 1
		结束 如果
		如果 笔缓存有效 == 假 则
			// 抗锯齿恒开 (2026-12-25 用户主屏锯齿: 旧同步
			// 从不设, 只有画图片/折线/多边形在共享画笔上设
			// 真靠残留, 矩形/圆角/圆/文字/线/弧默认无 AA 且
			// 顺序依赖)。过滤位图一并恒开 (缩放贴图双线性;
			// 1:1 离屏贴回处显式关)。线帽/线连接恒圆头圆角
			// 与原生盖圆同口径 (旧靠折线残留)。恒定四项
			// 只首同步写 (perf diff 缓存); 离屏贴回关过滤
			// 后须失效缓存 (宿主贴回处调 失效笔缓存)。
			目标画笔.抗锯齿 = 真
			目标画笔.过滤位图 = 真
			目标画笔.线帽 = 1
			目标画笔.线连接 = 1
			笔同步写次数 = 笔同步写次数 + 4
			笔缓存有效 = 真
		结束 如果
		返回 目标画笔
	结束 方法

	// 外部改过目标画笔 (离屏贴回关过滤位图) 后失效
	// diff 缓存, 下次同步全写恢复恒定项。
	方法 失效笔缓存()
		笔缓存有效 = 假
	结束 方法

	方法 填充(颜色 : 整数)
		目标画布.填充(颜色)
	结束 方法

	方法 画矩形(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数, 画笔 : HUI画笔)
		目标画布.画矩形((左 : 单精度小数), (上 : 单精度小数), (宽 : 单精度小数), (高 : 单精度小数), 同步画笔(画笔))
	结束 方法

	方法 画圆角矩形(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数, 横半径 : 小数, 纵半径 : 小数, 画笔 : HUI画笔)
		目标画布.画圆角矩形((左 : 单精度小数), (上 : 单精度小数), (宽 : 单精度小数), (高 : 单精度小数), (横半径 : 单精度小数), (纵半径 : 单精度小数), 同步画笔(画笔))
	结束 方法

	方法 画圆(中心横 : 小数, 中心纵 : 小数, 半径 : 小数, 画笔 : HUI画笔)
		目标画布.画圆((中心横 : 单精度小数), (中心纵 : 单精度小数), (半径 : 单精度小数), 同步画笔(画笔))
	结束 方法

	// 上 为行盒顶（与原生光栅同语义）：基线 = 上 - 上升。
	// 基本库 画文字 基线 = 上 + 文本高，字形下移一个
	// 下降量致输入框光标与文字错行，改走画文字基线。
	方法 画文字(左 : 小数, 上 : 小数, 文本内容 : 文本, 画笔 : HUI画笔)
		变量 上升 : 小数 = HUI绘制工具.测量文本上升(画笔.文字大小, 画笔.粗体文本)
		目标画布.画文字基线((左 : 单精度小数), ((上 - 上升) : 单精度小数), 文本内容, 同步画笔(画笔))
	结束 方法

	方法 画线(起横 : 小数, 起纵 : 小数, 终横 : 小数, 终纵 : 小数, 画笔 : HUI画笔)
		目标画布.画线((起横 : 单精度小数), (起纵 : 单精度小数), (终横 : 单精度小数), (终纵 : 单精度小数), 同步画笔(画笔))
	结束 方法

	方法 画弧(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数, 起始角度 : 小数, 扫描角度 : 小数, 画笔 : HUI画笔)
		目标画布.画圆弧((左 : 单精度小数), (上 : 单精度小数), (宽 : 单精度小数), (高 : 单精度小数), (起始角度 : 单精度小数), (扫描角度 : 单精度小数), 假, 同步画笔(画笔))
	结束 方法

	方法 保存状态()
		目标画布.保存()
	结束 方法

	方法 裁剪矩形(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数)
		目标画布.矩形裁剪((左 : 单精度小数), (上 : 单精度小数), ((左 + 宽) : 单精度小数), ((上 + 高) : 单精度小数))
	结束 方法

	方法 恢复状态()
		目标画布.恢复()
	结束 方法

	// B6 图片：像素到位图缓存（引用/尺寸变化才重建）+
	// 双线性过滤区域绘制；圆角走路径裁剪（基本库
	// 裁剪路径+添加圆角矩形），无圆角走矩形裁剪。
	方法 画图片(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数, 像素 : 整数[], 像素宽 : 整数, 像素高 : 整数, 源左 : 小数, 源上 : 小数, 源宽 : 小数, 源高 : 小数, 圆角半径 : 小数)
		如果 宽 <= 0.0 或 高 <= 0.0 或 像素宽 <= 0 或 像素高 <= 0 则
			返回()
		结束 如果
		如果 缓存位图 == 空 或 缓存像素 != 像素 或 缓存像素宽 != 像素宽 或 缓存像素高 != 像素高 则
			变量 颜色组 : 整数[] = 像素
			如果 取数组长度(像素) < 像素宽 * 像素高 则
				变量 补齐 : 整数[像素宽 * 像素高]
				变量 i : 整数 = 0
				循环(i < 取数组长度(像素))
					补齐[i] = 像素[i]
					i = i + 1
				结束 循环
				颜色组 = 补齐
			结束 如果
			缓存位图 = 位图对象.从颜色组创建位图(颜色组, 像素宽, 像素高, 位图配置.ARGB_8888)
			缓存像素 = 像素
			缓存像素宽 = 像素宽
			缓存像素高 = 像素高
		结束 如果
		变量 半径 : 小数 = 圆角半径
		如果 半径 > 宽 / 2.0 则
			半径 = 宽 / 2.0
		结束 如果
		如果 半径 > 高 / 2.0 则
			半径 = 高 / 2.0
		结束 如果
		如果 半径 < 0.0 则
			半径 = 0.0
		结束 如果
		变量 源区域左 : 整数 = (源左 : 整数)
		变量 源区域上 : 整数 = (源上 : 整数)
		变量 源区域右 : 整数 = ((源左 + 源宽 + 0.5) : 整数)
		变量 源区域下 : 整数 = ((源上 + 源高 + 0.5) : 整数)
		如果 源区域左 < 0 则
			源区域左 = 0
		结束 如果
		如果 源区域上 < 0 则
			源区域上 = 0
		结束 如果
		如果 源区域右 > 像素宽 则
			源区域右 = 像素宽
		结束 如果
		如果 源区域下 > 像素高 则
			源区域下 = 像素高
		结束 如果
		如果 源区域右 <= 源区域左 或 源区域下 <= 源区域上 则
			返回()
		结束 如果
		目标画布.保存()
		如果 半径 > 0.0 则
			变量 裁剪成功 : 逻辑型 = 圆角裁剪叶子(目标画布, (左 : 单精度小数), (上 : 单精度小数), ((左 + 宽) : 单精度小数), ((上 + 高) : 单精度小数), (半径 : 单精度小数))
		否则
			目标画布.矩形裁剪((左 : 单精度小数), (上 : 单精度小数), ((左 + 宽) : 单精度小数), ((上 + 高) : 单精度小数))
		结束 如果
		画区域位图叶子(目标画布, 缓存位图, 源区域左, 源区域上, 源区域右, 源区域下, (左 : 单精度小数), (上 : 单精度小数), ((左 + 宽) : 单精度小数), ((上 + 高) : 单精度小数))
		目标画布.恢复()
	结束 方法

	// B6 折线描边：基本库 Path 移动/直线/闭合 + 圆头圆角
	// 连接（与原生盖圆同口径）。
	方法 画折线(点横 : 小数[], 点纵 : 小数[], 点数 : 整数, 闭合 : 逻辑型, 画笔 : HUI画笔)
		如果 点数 < 2 则
			返回()
		结束 如果
		变量 路径 : 绘图路径 = 取路径()
		路径.移动到((点横[0] : 单精度小数), (点纵[0] : 单精度小数))
		变量 i : 整数 = 1
		循环(i < 点数)
			路径.直线到((点横[i] : 单精度小数), (点纵[i] : 单精度小数))
			i = i + 1
		结束 循环
		如果 闭合 则
			路径.闭合()
		结束 如果
		变量 目标笔 : 画笔对象 = 同步画笔(画笔)
		目标画布.画绘图路径(路径, 目标笔)
	结束 方法

	// B6 多边形填充：Path 闭合 + 填充画笔（抗锯齿）。
	方法 画多边形(点横 : 小数[], 点纵 : 小数[], 点数 : 整数, 画笔 : HUI画笔)
		如果 点数 < 3 则
			返回()
		结束 如果
		变量 路径 : 绘图路径 = 取路径()
		路径.移动到((点横[0] : 单精度小数), (点纵[0] : 单精度小数))
		变量 i : 整数 = 1
		循环(i < 点数)
			路径.直线到((点横[i] : 单精度小数), (点纵[i] : 单精度小数))
			i = i + 1
		结束 循环
		路径.闭合()
		变量 目标笔 : 画笔对象 = 同步画笔(画笔)
		目标画布.画绘图路径(路径, 目标笔)
	结束 方法

	// 呈现变换 (阶段 F, 安卓窗口): saveLayer 带不透明
	// 度 (画笔 alpha) + 平移/绕中心旋转/绕中心缩放,
	// 结束恢复。图层区域为组件矩形外扩 24dp (阴影/
	// 焦点环/涟漪裁剪外溢), 坐标 dp (宿主已缩放)。
	方法 开始呈现变换(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数, 偏移横 : 小数, 偏移纵 : 小数, 缩放 : 小数, 旋转 : 小数, 不透明度 : 小数)
		// 玻璃矩形映射跟踪: 压累积变换, 无旋转时按
		// 平移+绕中心缩放更新 (与下面画布操作同序)。
		如果 变换栈已建 == 假 则
			变量 新栈 : 小数[64]
			变换栈 = 新栈
			变换栈已建 = 真
		结束 如果
		如果 变换深度 < 16 则
			变量 栈表 : 小数[] = 变换栈
			栈表[变换深度 * 4] = 累缩放
			栈表[变换深度 * 4 + 1] = 累移横
			栈表[变换深度 * 4 + 2] = 累移纵
			如果 旋转 != 0.0 则
				栈表[变换深度 * 4 + 3] = 1.0
				旋转深度 = 旋转深度 + 1
			否则
				栈表[变换深度 * 4 + 3] = 0.0
				变量 中心横 : 小数 = 左 + 宽 * 0.5
				变量 中心纵 : 小数 = 上 + 高 * 0.5
				累移横 = 累移横 + 累缩放 * (中心横 + 缩放 * (偏移横 - 中心横))
				累移纵 = 累移纵 + 累缩放 * (中心纵 + 缩放 * (偏移纵 - 中心纵))
				累缩放 = 累缩放 * 缩放
			结束 如果
			变换深度 = 变换深度 + 1
		结束 如果
		变量 透明 : 整数 = ((不透明度 * 255.0 + 0.5) : 整数)
		如果 透明 < 0 则
			透明 = 0
		结束 如果
		如果 透明 > 255 则
			透明 = 255
		结束 如果
		保存图层叶子(目标画布, ((左 - 24.0) : 单精度小数), ((上 - 24.0) : 单精度小数), ((左 + 宽 + 24.0) : 单精度小数), ((上 + 高 + 24.0) : 单精度小数), 透明)
		变量 中心横 : 小数 = 左 + 宽 * 0.5
		变量 中心纵 : 小数 = 上 + 高 * 0.5
		目标画布.平移((偏移横 : 单精度小数), (偏移纵 : 单精度小数))
		如果 旋转 != 0.0 则
			目标画布.绕点旋转((旋转 : 单精度小数), (中心横 : 单精度小数), (中心纵 : 单精度小数))
		结束 如果
		如果 缩放 != 1.0 则
			目标画布.绕点缩放((缩放 : 单精度小数), (缩放 : 单精度小数), (中心横 : 单精度小数), (中心纵 : 单精度小数))
		结束 如果
	结束 方法

	方法 结束呈现变换()
		如果 变换深度 > 0 则
			变换深度 = 变换深度 - 1
			变量 栈表 : 小数[] = 变换栈
			如果 栈表[变换深度 * 4 + 3] > 0.0 则
				旋转深度 = 旋转深度 - 1
			结束 如果
			累缩放 = 栈表[变换深度 * 4]
			累移横 = 栈表[变换深度 * 4 + 1]
			累移纵 = 栈表[变换深度 * 4 + 2]
		结束 如果
		目标画布.恢复()
	结束 方法

	// 圆角裁剪/区域位图/保存图层叶子 (polish4): 安卓
	// 抽屉玻璃梯度 26.3 vs 原生 2.7、按钮渐变面采样
	// (200,218,246) 与阴影层预混色逐值吻合, 即面色/
	// 阴影都在、唯圆角裁剪内的模糊层/渐变条整片未
	// 落地 (面 alpha .72 x 锐梯度 92 = 25.8 与实测
	// 吻合); 三处同走基本库 取路径/添加圆角矩形
	// (RectF)/裁剪路径 叶子链, 图标折线路径叶子在
	// 安卓正常, 嫌疑收窄到 addRoundRect(RectF) 链。
	// 改纯 @code 叶子在 DEX 内直构 Path/RectF/Rect
	// (Java 局部对象 ART 回收, 不占 JNI 全局引用),
	// 绕开该叶子链; 裁剪结果打日志供真机判据。
	方法 圆角裁剪叶子(目标 : 画布对象, 左 : 单精度小数, 上 : 单精度小数, 右 : 单精度小数, 下 : 单精度小数, 半径 : 单精度小数) : 逻辑型
		@code
		android.graphics.Path path = new android.graphics.Path();
		path.addRoundRect(new android.graphics.RectF(#左, #上, #右, #下),
			#半径, #半径, android.graphics.Path.Direction.CW);
		boolean clipped = #目标.clipPath(path);
		if (!clipped) android.util.Log.i("HUI", "hui round clip=false");
		return clipped;
		@end
	结束 方法

	方法 画区域位图叶子(目标 : 画布对象, 位图 : 位图对象, 源左 : 整数, 源上 : 整数, 源右 : 整数, 源下 : 整数, 目标左 : 单精度小数, 目标上 : 单精度小数, 目标右 : 单精度小数, 目标下 : 单精度小数)
		@code
		android.graphics.Paint paint = new android.graphics.Paint();
		paint.setFilterBitmap(true);
		paint.setAntiAlias(true);
		#目标.drawBitmap(#位图,
			new android.graphics.Rect(#源左, #源上, #源右, #源下),
			new android.graphics.RectF(#目标左, #目标上, #目标右, #目标下),
			paint);
		@end
	结束 方法

	方法 保存图层叶子(目标 : 画布对象, 左 : 单精度小数, 上 : 单精度小数, 右 : 单精度小数, 下 : 单精度小数, 透明 : 整数)
		@code
		android.graphics.Paint paint = new android.graphics.Paint();
		paint.setAlpha(#透明);
		#目标.saveLayer(#左, #上, #右, #下, paint);
		@end
	结束 方法

	// 玻璃像素叶子: 离屏位图区域读入/降采样图写回。
	// 纯 @code 叶子 (基本库无 getPixels/setPixels 绑定)。
	方法 玻璃取像素(位图 : 位图对象, 像素 : 整数[], 宽 : 整数, 高 : 整数, 左 : 整数, 上 : 整数)
		@code
		#位图.getPixels(#像素, 0, #宽, #左, #上, #宽, #高);
		@end
	结束 方法

	方法 玻璃置像素(位图 : 位图对象, 像素 : 整数[], 宽 : 整数, 高 : 整数)
		@code
		#位图.setPixels(#像素, 0, #宽, 0, 0, #宽, #高);
		@end
	结束 方法

	方法 确保玻璃缓冲(区域像素数 : 整数, 降采样像素数 : 整数)
		如果 玻璃区域像素 == 空 或 取数组长度(玻璃区域像素) < 区域像素数 则
			变量 新区域 : 整数[区域像素数]
			玻璃区域像素 = 新区域
		结束 如果
		如果 玻璃缓冲甲 == 空 或 取数组长度(玻璃缓冲甲) < 降采样像素数 则
			变量 新甲 : 整数[降采样像素数]
			玻璃缓冲甲 = 新甲
			变量 新乙 : 整数[降采样像素数]
			玻璃缓冲乙 = 新乙
		结束 如果
		如果 玻璃小图组 == 空 则
			变量 新组 : 位图对象[4]
			玻璃小图组 = 新组
			变量 新宽组 : 整数[4]
			玻璃小图宽组 = 新宽组
			变量 新高组 : 整数[4]
			玻璃小图高组 = 新高组
		结束 如果
	结束 方法

	// 降采样小图四槽缓存 (栏/浮层尺寸交替不逐帧分配)。
	方法 取玻璃小图(宽 : 整数, 高 : 整数) : 位图对象
		变量 组 : 位图对象[] = 玻璃小图组
		变量 宽组 : 整数[] = 玻璃小图宽组
		变量 高组 : 整数[] = 玻璃小图高组
		变量 i : 整数 = 0
		循环(i < 4)
			如果 组[i] != 空 且 宽组[i] == 宽 且 高组[i] == 高 则
				返回 组[i]
			结束 如果
			i = i + 1
		结束 循环
		变量 槽 : 整数 = 玻璃小图轮转
		玻璃小图轮转 = (玻璃小图轮转 + 1) & 3
		组[槽] = 位图对象.创建空位图(宽, 高, 位图配置.ARGB_8888)
		宽组[槽] = 宽
		高组[槽] = 高
		返回 组[槽]
	结束 方法

	方法 画玻璃面色(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数, 半径 : 小数, 面色 : 整数)
		变量 笔 : HUI画笔 = HUI绘制工具.配置画笔(面色, 12.0, 假)
		如果 半径 > 0.0 则
			画圆角矩形(左, 上, 宽, 高, 半径, 半径, 笔)
		否则
			画矩形(左, 上, 宽, 高, 笔)
		结束 如果
	结束 方法

	// 渐变圆角矩形 (安卓窗口): 圆角路径裁剪后横条
	// 插值, 条不溢出弧外四角平滑 (旧按钮横条按中心
	// 内缩致阶梯缺口)。
	方法 画渐变圆角矩形(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数, 半径 : 小数, 顶色 : 整数, 底色 : 整数)
		如果 宽 <= 0.0 或 高 <= 0.0 则
			返回()
		结束 如果
		目标画布.保存()
		如果 半径 > 0.0 则
			变量 裁剪成功 : 逻辑型 = 圆角裁剪叶子(目标画布, (左 : 单精度小数), (上 : 单精度小数), ((左 + 宽) : 单精度小数), ((上 + 高) : 单精度小数), (半径 : 单精度小数))
		否则
			目标画布.矩形裁剪((左 : 单精度小数), (上 : 单精度小数), ((左 + 宽) : 单精度小数), ((上 + 高) : 单精度小数))
		结束 如果
		变量 条 : 整数 = 0
		循环(条 < 32)
			变量 比 : 小数 = ((条 : 小数) + 0.5) / 32.0
			变量 红 : 整数 = (((HUI颜色.取红色(顶色) : 小数) + ((HUI颜色.取红色(底色) : 小数) - (HUI颜色.取红色(顶色) : 小数)) * 比 + 0.5) : 整数)
			变量 绿 : 整数 = (((HUI颜色.取绿色(顶色) : 小数) + ((HUI颜色.取绿色(底色) : 小数) - (HUI颜色.取绿色(顶色) : 小数)) * 比 + 0.5) : 整数)
			变量 蓝 : 整数 = ((((顶色 & 255) : 小数) + (((底色 & 255) : 小数) - ((顶色 & 255) : 小数)) * 比 + 0.5) : 整数)
			变量 透 : 整数 = (((HUI颜色.取透明度(顶色) : 小数) + ((HUI颜色.取透明度(底色) : 小数) - (HUI颜色.取透明度(顶色) : 小数)) * 比 + 0.5) : 整数)
			变量 笔 : HUI画笔 = HUI绘制工具.配置画笔((透 * 16777216) | (红 * 65536) | (绿 * 256) | 蓝, 12.0, 假)
			变量 条上 : 小数 = 上 + 高 * (条 : 小数) / 32.0
			画矩形(左, 条上, 宽, 高 / 32.0 + 0.5, 笔)
			条 = 条 + 1
		结束 循环
		目标画布.恢复()
	结束 方法


	方法 玻璃缓存查找(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数, 半径 : 小数, 模糊 : 小数, 面色 : 整数, 容陈旧 : 逻辑型, 宽松矩形 : 逻辑型) : HUI安卓玻璃缓存槽
		玻璃缓存时钟 = 玻璃缓存时钟 + 1
		变量 i : 整数 = 0
		循环(i < 4)
			变量 槽 : HUI安卓玻璃缓存槽 = 玻璃缓存组[i]
			变量 命中 : 逻辑型 = 槽 != 空 且 槽.有效
			如果 命中 则
				命中 = 槽.左 == 左 且 槽.上 == 上 且 槽.宽 == 宽 且 槽.高 == 高
			结束 如果
			如果 命中 且 宽松矩形 == 假 则
				命中 = 槽.半径 == 半径 且 槽.模糊 == 模糊 且 槽.面色 == 面色 且 槽.密度 == 玻璃密度
			结束 如果
			如果 命中 且 宽松矩形 则
				// 宽松陈旧 (drawer-blur2): 只认矩形+半径,
				// 键其余分量漂移 (面色/变换/密度) 时贴
				// 陈旧模糊小图胜面色压锐 backdrop, 下帧
				// 捕获重算刷新 (待捕获已置位)。
				命中 = 槽.半径 == 半径
			结束 如果
			如果 命中 且 宽松矩形 == 假 则
				命中 = 槽.累缩放 == 累缩放 且 槽.累移横 == 累移横 且 槽.累移纵 == 累移纵 且 槽.状态顶 == 玻璃状态顶
			结束 如果
			如果 命中 且 宽松矩形 == 假 且 槽.存储帧号 == 玻璃帧号 且 玻璃帧号 > 0 则
				// 同帧捕获遍刚存入: backdrop 即本帧内容,
				// 代次差只来自绘制期标脏, 不得让呈现遍
				// 回退面色 (device130 抽屉锐梯度根因类);
				// 刷新槽代次供后续硬件帧命中。其余键
				// (矩形/半径/sigma/面色/变换/密度/状态顶)
				// 上面已全等才到此。
				槽.内容代次 = 组件基类.内容代次
				槽.滚动代次 = 组件基类.滚动代次
				槽.子滚动代次 = 组件基类.子滚动代次
				槽.布局代次 = 组件基类.布局代次
			结束 如果
			如果 命中 且 容陈旧 == 假 则
				命中 = 槽.内容代次 == 组件基类.内容代次 且 槽.滚动代次 == 组件基类.滚动代次
			结束 如果
			如果 命中 且 容陈旧 == 假 则
				命中 = 槽.子滚动代次 == 组件基类.子滚动代次 且 槽.布局代次 == 组件基类.布局代次
			结束 如果
			如果 命中 则
				槽.最近使用 = 玻璃缓存时钟
				// 捕获遍命中即本帧已验证 backdrop 代次,
				// 标记同帧放行呈现遍 (绘制期标脏使代次
				// 在两遍间漂移时呈现遍不得回退面色,
				// device131 抽屉梯度 19.3)。
				如果 玻璃捕获位图 != 空 且 容陈旧 == 假 且 玻璃呈现遍 == 假 则
					槽.存储帧号 = 玻璃帧号
				结束 如果
				返回 槽
			结束 如果
			i = i + 1
		结束 循环
		返回 空
	结束 方法

	方法 玻璃缓存取槽() : HUI安卓玻璃缓存槽
		变量 选 : HUI安卓玻璃缓存槽 = 空
		变量 i : 整数 = 0
		循环(i < 4 且 选 == 空)
			如果 玻璃缓存组[i] == 空 则
				变量 新槽 : HUI安卓玻璃缓存槽 = 创建 HUI安卓玻璃缓存槽
				玻璃缓存组[i] = 新槽
				选 = 新槽
			否则 玻璃缓存组[i].有效 == 假
				选 = 玻璃缓存组[i]
			结束 如果
			i = i + 1
		结束 循环
		如果 选 == 空 则
			选 = 玻璃缓存组[0]
			i = 1
			循环(i < 4)
				如果 玻璃缓存组[i].最近使用 < 选.最近使用 则
					选 = 玻璃缓存组[i]
				结束 如果
				i = i + 1
			结束 循环
		结束 如果
		选.有效 = 假
		选.最近使用 = 玻璃缓存时钟
		返回 选
	结束 方法

	// 命中绘制: 圆角裁剪+小图双线性放大 (面色已预混合
	// 进小图, 不再叠面色)。
	方法 玻璃缓存绘制(槽 : HUI安卓玻璃缓存槽, 左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数, 半径 : 小数)
		目标画布.保存()
		如果 半径 > 0.0 则
			变量 裁剪成功 : 逻辑型 = 圆角裁剪叶子(目标画布, (槽.目标左 : 单精度小数), (槽.目标上 : 单精度小数), ((左 + 宽) : 单精度小数), ((上 + 高) : 单精度小数), (半径 : 单精度小数))
		否则
			目标画布.矩形裁剪((左 : 单精度小数), (上 : 单精度小数), ((左 + 宽) : 单精度小数), ((上 + 高) : 单精度小数))
		结束 如果
		画区域位图叶子(目标画布, 槽.小图, 槽.内左, 槽.内上, 槽.内右, 槽.内下, (槽.目标左 : 单精度小数), (槽.目标上 : 单精度小数), ((左 + 宽) : 单精度小数), ((上 + 高) : 单精度小数))
		目标画布.恢复()
		玻璃本帧数 = 玻璃本帧数 + 1
		玻璃绘制次数 = 玻璃绘制次数 + 1
		HUI安卓宿主.记录玻璃()
	结束 方法

	// 毛玻璃真 backdrop (安卓窗口): 读宿主离屏整帧位图
	// 矩形外扩 2sigma 区域, 降采样+三遍 box blur 近似
	// 高斯, 圆角路径裁剪双线性画回本地矩形再叠面色。
	// 矩形经累积呈现变换 (平移/均匀缩放) 映射到根 dp,
	// 再按密度+状态栏顶偏移换算位图像素; 旋转中或捕获
	// 未就绪回退面色 (待捕获置位供宿主切离屏)。
	方法 画毛玻璃(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数, 半径 : 小数, 模糊 : 小数, 面色 : 整数)
		如果 宽 <= 0.0 或 高 <= 0.0 则
			返回()
		结束 如果
		如果 模糊 <= 0.0 或 旋转深度 > 0 则
			// 回退面色也计玻璃面数 (drawer-blur2): 否则
			// 捕获/呈现两遍计数皆 0 宿主退出捕获, 与
			// 硬件待捕获交替恒面色帧。
			玻璃本帧数 = 玻璃本帧数 + 1
			玻璃本帧未命中数 = 玻璃本帧未命中数 + 1
			画玻璃面色(左, 上, 宽, 高, 半径, 面色)
			返回()
		结束 如果
		// 缓存命中 (perf): 硬件直绘帧与离屏捕获帧同路,
		// 命中不读 backdrop。未命中且无捕获位图回面色+
		// 待捕获, 宿主下一帧切离屏重算入槽。
		变量 命中槽 : HUI安卓玻璃缓存槽 = 玻璃缓存查找(左, 上, 宽, 高, 半径, 模糊, 面色, 假, 假)
		如果 命中槽 != 空 则
			玻璃缓存命中数 = 玻璃缓存命中数 + 1
			HUI安卓宿主.记录玻璃缓存()
			玻璃缓存绘制(命中槽, 左, 上, 宽, 高, 半径)
			返回()
		结束 如果
		玻璃缓存未命中数 = 玻璃缓存未命中数 + 1
		玻璃本帧未命中数 = 玻璃本帧未命中数 + 1
		如果 玻璃捕获位图 == 空 则
			玻璃待捕获 = 真
			// 硬件/呈现遍未命中 (代次漂移) 有同矩形
			// 陈旧槽先贴陈旧模糊小图, 不回退面色压锐
			// backdrop (device128-131 抽屉梯度 19.3-26.3
			// 即面色帧); 下帧捕获遍重算入槽刷新。
			变量 陈旧槽 : HUI安卓玻璃缓存槽 = 玻璃缓存查找(左, 上, 宽, 高, 半径, 模糊, 面色, 真, 假)
			如果 陈旧槽 == 空 则
				陈旧槽 = 玻璃缓存查找(左, 上, 宽, 高, 半径, 模糊, 面色, 真, 真)
			结束 如果
			如果 陈旧槽 != 空 则
				玻璃缓存绘制(陈旧槽, 左, 上, 宽, 高, 半径)
			否则
				HUI安卓宿主.记录玻璃面色回退()
				画玻璃面色(左, 上, 宽, 高, 半径, 面色)
			结束 如果
			返回()
		结束 如果
		如果 玻璃呈现遍 则
			// 呈现遍未命中自愈采样 (drawer-blur2): 采样
			// 源为本帧捕获位图 (捕获遍整树), 模糊入槽
			// 后贴回硬件画布; 采样区含捕获遍已绘玻璃/
			// 子内容, 模糊后子内容重绘其上, 残差为轻
			// 微光晕, 胜面色压锐 backdrop。
			HUI安卓宿主.记录玻璃呈现采样()
		结束 如果
		变量 位图 : 位图对象 = 玻璃捕获位图
		变量 根左 : 小数 = 累缩放 * 左 + 累移横
		变量 根上 : 小数 = 累缩放 * 上 + 累移纵
		变量 根宽 : 小数 = 累缩放 * 宽
		变量 根高 : 小数 = 累缩放 * 高
		变量 左px : 整数 = ((根左 * 玻璃密度) : 整数)
		如果 根左 * 玻璃密度 < 左px 则
			左px = 左px - 1
		结束 如果
		变量 上px : 整数 = (((根上 + 玻璃状态顶) * 玻璃密度) : 整数)
		如果 (根上 + 玻璃状态顶) * 玻璃密度 < 上px 则
			上px = 上px - 1
		结束 如果
		变量 右px : 整数 = (((根左 + 根宽) * 玻璃密度 + 0.999) : 整数)
		变量 下px : 整数 = (((根上 + 根高 + 玻璃状态顶) * 玻璃密度 + 0.999) : 整数)
		变量 模糊像素 : 小数 = 模糊 * 玻璃密度 * 累缩放
		变量 倍率 : 整数 = HUI画布.玻璃降采样倍率(模糊像素)
		变量 外扩 : 整数 = ((模糊像素 * 2.0 + 0.999) : 整数)
		变量 源左 : 整数 = 左px - 外扩
		变量 源上 : 整数 = 上px - 外扩
		变量 源右 : 整数 = 右px + 外扩
		变量 源下 : 整数 = 下px + 外扩
		如果 源左 < 0 则
			源左 = 0
		结束 如果
		如果 源上 < 0 则
			源上 = 0
		结束 如果
		如果 源右 > 位图.宽度 则
			源右 = 位图.宽度
		结束 如果
		如果 源下 > 位图.高度 则
			源下 = 位图.高度
		结束 如果
		变量 源宽 : 整数 = 源右 - 源左
		变量 源高 : 整数 = 源下 - 源上
		如果 源宽 <= 0 或 源高 <= 0 则
			玻璃本帧数 = 玻璃本帧数 + 1
			HUI安卓宿主.记录玻璃面色回退()
			画玻璃面色(左, 上, 宽, 高, 半径, 面色)
			返回()
		结束 如果
		变量 目标宽 : 整数 = (源宽 + 倍率 - 1) / 倍率
		变量 目标高 : 整数 = (源高 + 倍率 - 1) / 倍率
		确保玻璃缓冲(源宽 * 源高, 目标宽 * 目标高)
		变量 区域 : 整数[] = 玻璃区域像素
		变量 甲 : 整数[] = 玻璃缓冲甲
		变量 乙 : 整数[] = 玻璃缓冲乙
		玻璃取像素(位图, 区域, 源宽, 源高, 源左, 源上)
		HUI画布.玻璃降采样(区域, 源宽, 0, 0, 源宽, 源高, 倍率, 甲, 目标宽, 目标高)
		变量 模糊半径 : 整数 = ((模糊像素 / 倍率 + 0.5) : 整数)
		如果 模糊半径 < 1 则
			模糊半径 = 1
		结束 如果
		HUI画布.玻璃模糊三遍(甲, 乙, 目标宽, 目标高, 模糊半径)
		// 面色预混合进降采样小图 (perf): backdrop 离屏
		// 底不透明, 混合结果不透明; 命中帧只贴小图,
		// 不再叠面色圆角矩形。ARGB 通道序。
		变量 面透明 : 整数 = HUI颜色.取透明度(面色)
		变量 面余 : 整数 = 255 - 面透明
		变量 面红 : 整数 = HUI颜色.取红色(面色) * 面透明
		变量 面绿 : 整数 = HUI颜色.取绿色(面色) * 面透明
		变量 面蓝 : 整数 = (面色 & 255) * 面透明
		变量 像素序 : 整数 = 0
		循环(像素序 < 目标宽 * 目标高)
			变量 原色 : 整数 = 甲[像素序]
			甲[像素序] = (-16777216) | (((面红 + HUI颜色.取红色(原色) * 面余) / 255) * 65536) | (((面绿 + HUI颜色.取绿色(原色) * 面余) / 255) * 256) | ((面蓝 + (原色 & 255) * 面余) / 255)
			像素序 = 像素序 + 1
		结束 循环
		变量 存槽 : HUI安卓玻璃缓存槽 = 玻璃缓存取槽()
		如果 存槽.小图 == 空 或 存槽.小图宽 != 目标宽 或 存槽.小图高 != 目标高 则
			存槽.小图 = 位图对象.创建空位图(目标宽, 目标高, 位图配置.ARGB_8888)
			存槽.小图宽 = 目标宽
			存槽.小图高 = 目标高
		结束 如果
		变量 小图 : 位图对象 = 存槽.小图
		玻璃置像素(小图, 甲, 目标宽, 目标高)
		变量 内左 : 整数 = (左px - 源左) / 倍率
		变量 内上 : 整数 = (上px - 源上) / 倍率
		变量 内右 : 整数 = (右px - 源左 + 倍率 - 1) / 倍率
		变量 内下 : 整数 = (下px - 源上 + 倍率 - 1) / 倍率
		如果 内右 > 目标宽 则
			内右 = 目标宽
		结束 如果
		如果 内下 > 目标高 则
			内下 = 目标高
		结束 如果
		如果 内右 <= 内左 则
			内右 = 内左 + 1
		结束 如果
		如果 内下 <= 内上 则
			内下 = 内上 + 1
		结束 如果
		// 玻璃矩形可伸出屏外 (抽屉扩展矩形贴边侧扩
		// 20dp): 源左钳 0 后内左为负, 源矩形负坐标
		// drawBitmap 映射错位; 钳内左/内上并等量平移
		// 目标矩形左/上边保持像素映射。
		变量 目标左 : 小数 = 左
		变量 目标上 : 小数 = 上
		如果 内左 < 0 则
			目标左 = 左 + (-内左 * 倍率) / (玻璃密度 * 累缩放)
			内左 = 0
		结束 如果
		如果 内上 < 0 则
			目标上 = 上 + (-内上 * 倍率) / (玻璃密度 * 累缩放)
			内上 = 0
		结束 如果
		如果 内右 <= 内左 则
			内右 = 内左 + 1
		结束 如果
		如果 内下 <= 内上 则
			内下 = 内上 + 1
		结束 如果
		目标画布.保存()
		如果 半径 > 0.0 则
			变量 裁剪成功 : 逻辑型 = 圆角裁剪叶子(目标画布, (目标左 : 单精度小数), (目标上 : 单精度小数), ((左 + 宽) : 单精度小数), ((上 + 高) : 单精度小数), (半径 : 单精度小数))
		否则
			目标画布.矩形裁剪((左 : 单精度小数), (上 : 单精度小数), ((左 + 宽) : 单精度小数), ((上 + 高) : 单精度小数))
		结束 如果
		画区域位图叶子(目标画布, 小图, 内左, 内上, 内右, 内下, (目标左 : 单精度小数), (目标上 : 单精度小数), ((左 + 宽) : 单精度小数), ((上 + 高) : 单精度小数))
		目标画布.恢复()
		存槽.左 = 左
		存槽.上 = 上
		存槽.宽 = 宽
		存槽.高 = 高
		存槽.半径 = 半径
		存槽.模糊 = 模糊
		存槽.面色 = 面色
		存槽.累缩放 = 累缩放
		存槽.累移横 = 累移横
		存槽.累移纵 = 累移纵
		存槽.内容代次 = 组件基类.内容代次
		存槽.滚动代次 = 组件基类.滚动代次
		存槽.子滚动代次 = 组件基类.子滚动代次
		存槽.布局代次 = 组件基类.布局代次
		存槽.密度 = 玻璃密度
		存槽.状态顶 = 玻璃状态顶
		存槽.内左 = 内左
		存槽.内上 = 内上
		存槽.内右 = 内右
		存槽.内下 = 内下
		存槽.目标左 = 目标左
		存槽.目标上 = 目标上
		存槽.存储帧号 = 玻璃帧号
		存槽.有效 = 真
		玻璃本帧数 = 玻璃本帧数 + 1
		玻璃绘制次数 = 玻璃绘制次数 + 1
		HUI安卓宿主.记录玻璃()
	结束 方法
	// 液态透镜真折射 (安卓窗口): 捕获遍取栏区快照
	// (离屏位图快照矩形区域, 此时栏体/图标已绘、透镜
	// 未绘) 降采样半分辨率+轻模糊; 任意遍 (捕获/呈现/
	// 硬件) 逐帧从快照算透镜小图 (折射/色散/rim) 贴
	// 回目标画布。拖动帧走硬件直绘+快照, 不逼捕获遍,
	// 无呈现遍未命中回面色路径。快照未就绪 (首帧硬件
	// 直绘) 回退面色+rim 并置待捕获, 下帧捕获取快照
	// (登记偏差一帧)。旋转中回退面色+rim。矩形经累积
	// 呈现变换映射根 dp (同画毛玻璃)。
	方法 画液态透镜(左 : 小数, 上 : 小数, 宽 : 小数, 高 : 小数, 强度 : 小数, 面色 : 整数, 快照左 : 小数, 快照上 : 小数, 快照宽 : 小数, 快照高 : 小数)
		如果 宽 <= 0.0 或 高 <= 0.0 则
			返回()
		结束 如果
		如果 旋转深度 > 0 则
			画玻璃面色(左, 上, 宽, 高, 高 / 2.0, 面色)
			画透镜边缘(左, 上, 宽, 高, 强度)
			返回()
		结束 如果
		变量 根左 : 小数 = 累缩放 * 左 + 累移横
		变量 根上 : 小数 = 累缩放 * 上 + 累移纵
		变量 根宽 : 小数 = 累缩放 * 宽
		变量 根高 : 小数 = 累缩放 * 高
		变量 根快左 : 小数 = 累缩放 * 快照左 + 累移横
		变量 根快上 : 小数 = 累缩放 * 快照上 + 累移纵
		变量 根快宽 : 小数 = 累缩放 * 快照宽
		变量 根快高 : 小数 = 累缩放 * 快照高
		如果 玻璃捕获位图 != 空 且 玻璃呈现遍 == 假 且 (透镜快照有效 == 假 或 透镜快照内容代次 != 组件基类.内容代次 或 透镜快照滚动代次 != 组件基类.滚动代次 或 透镜快照布局代次 != 组件基类.布局代次 或 透镜快照密度 != 玻璃密度 或 透镜快照状态顶 != 玻璃状态顶 或 HUI数学.绝对值(根快左 - 透镜快照左) > 1.0 或 HUI数学.绝对值(根快上 - 透镜快照上) > 1.0 或 HUI数学.绝对值(根快宽 - 透镜快照矩宽) > 1.0 或 HUI数学.绝对值(根快高 - 透镜快照矩高) > 1.0) 则
			// 捕获遍: 刷新栏区快照 (采样源实证非空计数);
			// 代次未变跳过重取 (捕获遍为其他玻璃面而跑时
			// 不重复 getPixels 栏区)。
			变量 位图 : 位图对象 = 玻璃捕获位图
			变量 快左px : 整数 = ((根快左 * 玻璃密度) : 整数)
			如果 根快左 * 玻璃密度 < 快左px 则
				快左px = 快左px - 1
			结束 如果
			变量 快上px : 整数 = (((根快上 + 玻璃状态顶) * 玻璃密度) : 整数)
			如果 (根快上 + 玻璃状态顶) * 玻璃密度 < 快上px 则
				快上px = 快上px - 1
			结束 如果
			变量 快右px : 整数 = (((根快左 + 根快宽) * 玻璃密度 + 0.999) : 整数)
			变量 快下px : 整数 = (((根快上 + 根快高 + 玻璃状态顶) * 玻璃密度 + 0.999) : 整数)
			变量 钳左 : 整数 = 快左px
			变量 钳上 : 整数 = 快上px
			如果 钳左 < 0 则
				钳左 = 0
			结束 如果
			如果 钳上 < 0 则
				钳上 = 0
			结束 如果
			如果 快右px > 位图.宽度 则
				快右px = 位图.宽度
			结束 如果
			如果 快下px > 位图.高度 则
				快下px = 位图.高度
			结束 如果
			变量 区宽 : 整数 = 快右px - 钳左
			变量 区高 : 整数 = 快下px - 钳上
			如果 区宽 > 2 且 区高 > 2 则
				变量 降宽 : 整数 = (区宽 + 1) / 2
				变量 降高 : 整数 = (区高 + 1) / 2
				确保玻璃缓冲(区宽 * 区高, 降宽 * 降高)
				变量 区域 : 整数[] = 玻璃区域像素
				玻璃取像素(位图, 区域, 区宽, 区高, 钳左, 钳上)
				如果 透镜快照像素 == 空 或 取数组长度(透镜快照像素) < 降宽 * 降高 则
					变量 新快 : 整数[降宽 * 降高]
					透镜快照像素 = 新快
					变量 新快乙 : 整数[降宽 * 降高]
					透镜快照乙 = 新快乙
				结束 如果
				变量 快照 : 整数[] = 透镜快照像素
				变量 快照乙 : 整数[] = 透镜快照乙
				HUI画布.玻璃降采样(区域, 区宽, 0, 0, 区宽, 区高, 2, 快照, 降宽, 降高)
				HUI画布.玻璃模糊三遍(快照, 快照乙, 降宽, 降高, 1)
				变量 非空 : 整数 = 0
				变量 序 : 整数 = 0
				循环(序 < 降宽 * 降高)
					如果 (快照[序] & 16777215) != 0 则
						非空 = 非空 + 1
					结束 如果
					序 = 序 + 8
				结束 循环
				透镜快照非空数 = 非空 * 8
				透镜快照宽 = 降宽
				透镜快照高 = 降高
				// 快照矩形以钳后像素反算根 dp, 钳位移不
				// 引入采样错位 (透镜伸出屏外时同口径)。
				透镜快照左 = 钳左 / 玻璃密度
				透镜快照上 = 钳上 / 玻璃密度 - 玻璃状态顶
				透镜快照矩宽 = 区宽 / 玻璃密度
				透镜快照矩高 = 区高 / 玻璃密度
				透镜快照密度 = 玻璃密度
				透镜快照状态顶 = 玻璃状态顶
				透镜快照内容代次 = 组件基类.内容代次
				透镜快照滚动代次 = 组件基类.滚动代次
				透镜快照布局代次 = 组件基类.布局代次
				透镜快照有效 = 真
				HUI安卓宿主.记录透镜快照(非空, 降宽, 降高)
			结束 如果
		结束 如果
		如果 透镜快照有效 == 假 或 透镜快照密度 != 玻璃密度 或 透镜快照状态顶 != 玻璃状态顶 或 HUI数学.绝对值(根快左 - 透镜快照左) > 1.0 或 HUI数学.绝对值(根快上 - 透镜快照上) > 1.0 则
			// 快照未就绪/栏已移位 (键盘避让等): 一帧面色
			// +rim 回退并置待捕获, 下帧捕获遍重取快照。
			玻璃待捕获 = 真
			画玻璃面色(左, 上, 宽, 高, 高 / 2.0, 面色)
			画透镜边缘(左, 上, 宽, 高, 强度)
			返回()
		结束 如果
		// 从快照逐帧算透镜小图: 镜矩形换算快照半分辨
		// 率像素坐标 (快照 dp 矩形 -> 降采样像素)。
		变量 目标宽 : 整数 = ((根宽 * 玻璃密度 / 2.0 + 0.5) : 整数)
		变量 目标高 : 整数 = ((根高 * 玻璃密度 / 2.0 + 0.5) : 整数)
		如果 目标宽 < 4 则
			目标宽 = 4
		结束 如果
		如果 目标高 < 4 则
			目标高 = 4
		结束 如果
		如果 透镜目标像素 == 空 或 取数组长度(透镜目标像素) < 目标宽 * 目标高 则
			变量 新目标 : 整数[目标宽 * 目标高]
			透镜目标像素 = 新目标
		结束 如果
		变量 目标 : 整数[] = 透镜目标像素
		变量 快照源 : 整数[] = 透镜快照像素
		变量 镜左 : 小数 = (根左 - 透镜快照左) / 透镜快照矩宽 * 透镜快照宽
		变量 镜上 : 小数 = (根上 - 透镜快照上) / 透镜快照矩高 * 透镜快照高
		变量 镜宽 : 小数 = 根宽 / 透镜快照矩宽 * 透镜快照宽
		变量 镜高 : 小数 = 根高 / 透镜快照矩高 * 透镜快照高
		HUI画布.透镜合成(快照源, 透镜快照宽, 透镜快照宽, 透镜快照高, 镜左, 镜上, 镜宽, 镜高, 目标, 目标宽, 目标高, 强度, 面色, 65536)
		如果 透镜小图 == 空 或 透镜小图宽 != 目标宽 或 透镜小图高 != 目标高 则
			透镜小图 = 位图对象.创建空位图(目标宽, 目标高, 位图配置.ARGB_8888)
			透镜小图宽 = 目标宽
			透镜小图高 = 目标高
		结束 如果
		变量 小图 : 位图对象 = 透镜小图
		玻璃置像素(小图, 目标, 目标宽, 目标高)
		// 小图 alpha 已是胶囊覆盖, 不再圆角裁剪 (裁剪叶
		// 子链嫌疑 device131, 透镜不依赖它)。
		画区域位图叶子(目标画布, 小图, 0, 0, 目标宽, 目标高, (左 : 单精度小数), (上 : 单精度小数), ((左 + 宽) : 单精度小数), ((上 + 高) : 单精度小数))
		透镜绘制次数 = 透镜绘制次数 + 1
		玻璃本帧数 = 玻璃本帧数 + 1
		HUI安卓宿主.记录透镜()
	结束 方法

结束 类


// 无障碍共享表 (B8/S4): 双载体同一节点表+角色映射+
// 虚拟节点 provider。安卓窗口宿主 View 与原生全屏
// 透明无障碍宿主 View (HUIA11yView) 都只是宿主壳,
// 节点数据吃 HUI窗口.同步无障碍
// 写入的同一语义帧过滤视图 (唯一真相源), 动作经
// HUI窗口.静态无障碍动作 直发组件。原生载体绘制/触摸/
// 布局仍全走原生表面, Java 面只扩虚拟节点 (照
// HUIImeView 先例, 不称原生零 Java)。
类 HUI无障碍表
	@code
	public static String[] huiSemLabels = new String[512];
	public static String[] huiSemValues = new String[512];
	public static int[] huiSemRoles = new int[512];
	public static int[] huiSemStates = new int[512];
	public static int[] huiSemActions = new int[512];
	public static int[] huiSemBounds = new int[2048];
	public static int[] huiSemVisibleBounds = new int[2048];
	public static String[] huiSemHints = new String[512];
	public static int[] huiSemSelection = new int[1024];
	public static int huiSemCount = 0;
	public static int huiSemFocused = -1;
	// 角色->Android className 映射双载体共用一份
	// (S4): 编号口径见 HUI语义, Java 侧只读编号。
	public static String huiRoleClassName(int role) {
		return role == 3 ? "android.widget.EditText"
			: role == 4 ? "android.widget.CheckBox"
			: role == 5 ? "android.widget.RadioButton"
			: role == 6 ? "android.widget.Switch"
			: role == 7 ? "android.widget.SeekBar"
			: role == 8 ? "android.widget.ProgressBar"
			: role == 9 ? "android.widget.ImageView"
			: role == 10 ? "android.widget.ListView"
			: role == 14 ? "android.widget.ScrollView"
			: role == 15 ? "android.widget.Spinner"
			: role == 2 || role == 11 || role == 17
				|| role == 18 || role == 20 || role == 24
				? "android.widget.TextView"
			: role == 22 || role == 23 || role == 16
				|| role == 26 || role == 13 || role == 25
				? "android.view.ViewGroup"
			: "android.widget.Button";
	}
	public static android.view.accessibility.AccessibilityNodeProvider
			huiProvider(final android.view.View host) {
		return new android.view.accessibility.AccessibilityNodeProvider() {
			@Override public android.view.accessibility.AccessibilityNodeInfo createAccessibilityNodeInfo(int virtualViewId) {
				if (virtualViewId == HOST_VIEW_ID) {
					android.view.accessibility.AccessibilityNodeInfo info =
						android.view.accessibility.AccessibilityNodeInfo.obtain(host);
					host.onInitializeAccessibilityNodeInfo(info);
					for (int i = 0; i < huiSemCount; i++)
						info.addChild(host, i);
					return info;
				}
				if (virtualViewId < 0 || virtualViewId >= huiSemCount)
					return null;
				android.view.accessibility.AccessibilityNodeInfo info =
					android.view.accessibility.AccessibilityNodeInfo.obtain();
				// 虚拟节点身份 (device69): obtain() 空节点
				// 无 source, 属性 dump 全 0; 补 setSource+
				// setParent+包名+important 与 addChild 对账。
				info.setSource(host, virtualViewId);
				info.setParent(host, HOST_VIEW_ID);
				info.setPackageName(host.getContext().getPackageName());
				info.setImportantForAccessibility(true);
				info.setContentDescription(huiSemLabels[virtualViewId]);
				if (huiSemValues[virtualViewId] != null
						&& huiSemValues[virtualViewId].length() > 0)
					info.setText(huiSemValues[virtualViewId]);
				int role = huiSemRoles[virtualViewId];
				int state = huiSemStates[virtualViewId];
				int actions = huiSemActions[virtualViewId];
				info.setClassName(huiRoleClassName(role));
				info.setEnabled((state & 2) != 0);
				info.setFocusable((actions & 512) != 0);
				info.setFocused((state & 4) != 0);
				// 无障碍焦点与输入焦点同步 (B8): 焦点组件
				// 节点报 accessibilityFocused, 变化时发布
				// TYPE_VIEW_ACCESSIBILITY_FOCUSED 事件。
				info.setAccessibilityFocused(
					virtualViewId == huiSemFocused);
				info.setCheckable(role == 4 || role == 5 || role == 6);
				info.setChecked((state & 8) != 0);
				info.setSelected((state & 8) != 0);
				info.setScrollable((state & 32) != 0);
				info.setPassword((state & 64) != 0);
				boolean editable = (state & 128) != 0;
				info.setEditable(editable);
				if (editable && huiSemHints[virtualViewId] != null
						&& huiSemHints[virtualViewId].length() > 0)
					info.setHintText(huiSemHints[virtualViewId]);
				if (editable && huiSemSelection[virtualViewId * 2] >= 0)
					info.setTextSelection(
						huiSemSelection[virtualViewId * 2],
						huiSemSelection[virtualViewId * 2 + 1]);
				boolean clickable = (actions & 1) != 0
					|| (actions & 256) != 0 || editable;
				info.setClickable(clickable);
				info.setLongClickable((actions & 2) != 0);
				// 动作面与组件目录对齐 (B8): 激活/长按/
				// 设文本/增减/滚动/展开/收起/选定/焦点
				// 全映射标准 AccessibilityAction。
				if (clickable)
					info.addAction(android.view.accessibility.AccessibilityNodeInfo.ACTION_CLICK);
				if ((actions & 2) != 0)
					info.addAction(android.view.accessibility.AccessibilityNodeInfo.ACTION_LONG_CLICK);
				if ((actions & 32) != 0 || (actions & 8) != 0)
					info.addAction(android.view.accessibility.AccessibilityNodeInfo.ACTION_SCROLL_FORWARD);
				if ((actions & 32) != 0 || (actions & 16) != 0)
					info.addAction(android.view.accessibility.AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD);
				if ((actions & 4) != 0)
					info.addAction(android.view.accessibility.AccessibilityNodeInfo.ACTION_SET_TEXT);
				if ((actions & 64) != 0)
					info.addAction(android.view.accessibility.AccessibilityNodeInfo.ACTION_EXPAND);
				if ((actions & 128) != 0)
					info.addAction(android.view.accessibility.AccessibilityNodeInfo.ACTION_COLLAPSE);
				if ((actions & 256) != 0)
					info.addAction(android.view.accessibility.AccessibilityNodeInfo.ACTION_SELECT);
				if ((actions & 512) != 0) {
					info.addAction(android.view.accessibility.AccessibilityNodeInfo.ACTION_ACCESSIBILITY_FOCUS);
					info.addAction(android.view.accessibility.AccessibilityNodeInfo.ACTION_CLEAR_ACCESSIBILITY_FOCUS);
				}
				// boundsInParent=宿主内全矩形; boundsInScreen=
				// 可见矩形+宿主屏位 (原生宿主为全屏 View
				// 屏位 0,0, 同步写入时已加内容区偏移),
				// visibleToUser 按可见交集 (device70)。
				int o = virtualViewId * 4;
				info.setBoundsInParent(new android.graphics.Rect(
					huiSemBounds[o], huiSemBounds[o + 1],
					huiSemBounds[o + 2], huiSemBounds[o + 3]));
				int[] loc = new int[2];
				host.getLocationOnScreen(loc);
				boolean visible = huiSemVisibleBounds[o + 2] > huiSemVisibleBounds[o]
					&& huiSemVisibleBounds[o + 3] > huiSemVisibleBounds[o + 1];
				info.setBoundsInScreen(new android.graphics.Rect(
					loc[0] + huiSemVisibleBounds[o],
					loc[1] + huiSemVisibleBounds[o + 1],
					loc[0] + huiSemVisibleBounds[o + 2],
					loc[1] + huiSemVisibleBounds[o + 3]));
				info.setVisibleToUser(visible);
				return info;
			}
			@Override public boolean performAction(int virtualViewId, int action, android.os.Bundle arguments) {
				if (virtualViewId < 0 || virtualViewId >= huiSemCount)
					return false;
				int actions = huiSemActions[virtualViewId];
				if (action == android.view.accessibility.AccessibilityNodeInfo.ACTION_CLICK) {
					#mem<HUI窗口.静态无障碍动作>(virtualViewId, 1, "");
					return true;
				}
				if (action == android.view.accessibility.AccessibilityNodeInfo.ACTION_LONG_CLICK) {
					#mem<HUI窗口.静态无障碍动作>(virtualViewId, 2, "");
					return true;
				}
				if (action == android.view.accessibility.AccessibilityNodeInfo.ACTION_SCROLL_FORWARD) {
					if ((actions & 8) != 0 && (actions & 32) == 0)
						#mem<HUI窗口.静态无障碍动作>(virtualViewId, 8, "");
					else
						#mem<HUI窗口.静态无障碍动作>(virtualViewId, 32, "");
					return true;
				}
				if (action == android.view.accessibility.AccessibilityNodeInfo.ACTION_SCROLL_BACKWARD) {
					if ((actions & 16) != 0 && (actions & 32) == 0)
						#mem<HUI窗口.静态无障碍动作>(virtualViewId, 16, "");
					else
						#mem<HUI窗口.静态无障碍动作>(virtualViewId, 32, "-100000");
					return true;
				}
				if (action == android.view.accessibility.AccessibilityNodeInfo.ACTION_SET_TEXT) {
					CharSequence text = arguments == null ? null
						: arguments.getCharSequence(
							android.view.accessibility.AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE);
					#mem<HUI窗口.静态无障碍动作>(virtualViewId, 4,
						text == null ? "" : text.toString());
					return true;
				}
				if (action == android.view.accessibility.AccessibilityNodeInfo.ACTION_EXPAND) {
					#mem<HUI窗口.静态无障碍动作>(virtualViewId, 64, "");
					return true;
				}
				if (action == android.view.accessibility.AccessibilityNodeInfo.ACTION_COLLAPSE) {
					#mem<HUI窗口.静态无障碍动作>(virtualViewId, 128, "");
					return true;
				}
				if (action == android.view.accessibility.AccessibilityNodeInfo.ACTION_SELECT) {
					#mem<HUI窗口.静态无障碍动作>(virtualViewId, 256, "");
					return true;
				}
				if (action == android.view.accessibility.AccessibilityNodeInfo.ACTION_ACCESSIBILITY_FOCUS) {
					#mem<HUI窗口.静态无障碍动作>(virtualViewId, 512, "");
					return true;
				}
				if (action == android.view.accessibility.AccessibilityNodeInfo.ACTION_CLEAR_ACCESSIBILITY_FOCUS) {
					#mem<HUI窗口.静态无障碍动作>(virtualViewId, 512, "clear");
					return true;
				}
				return false;
			}
		};
	}
	@end

	@静态
	方法 设置节点(索引 : 整数, 标签 : 文本, 值 : 文本, 角色 : 整数, 状态 : 整数, 动作掩码 : 整数, 左 : 整数, 上 : 整数, 右 : 整数, 下 : 整数, 提示 : 文本, 选区起 : 整数, 选区止 : 整数, 可见左 : 整数, 可见上 : 整数, 可见右 : 整数, 可见下 : 整数)
		@code
		if (#索引 >= 0 && #索引 < 512) {
			huiSemLabels[#索引] = #标签;
			huiSemValues[#索引] = #值;
			huiSemRoles[#索引] = #角色;
			huiSemStates[#索引] = #状态;
			huiSemActions[#索引] = #动作掩码;
			int o = #索引 * 4;
			huiSemBounds[o] = #左;
			huiSemBounds[o + 1] = #上;
			huiSemBounds[o + 2] = #右;
			huiSemBounds[o + 3] = #下;
			huiSemVisibleBounds[o] = #可见左;
			huiSemVisibleBounds[o + 1] = #可见上;
			huiSemVisibleBounds[o + 2] = #可见右;
			huiSemVisibleBounds[o + 3] = #可见下;
			huiSemHints[#索引] = #提示;
			huiSemSelection[#索引 * 2] = #选区起;
			huiSemSelection[#索引 * 2 + 1] = #选区止;
		}
		@end
	结束 方法

	// 发布节点表: 数量/焦点索引写入后发内容变化事件;
	// 焦点索引变化另发无障碍焦点事件 (模态打开初始
	// 焦点/Tab 移动/TalkBack 同步, B8)。宿主 View 按
	// 载体取 (安卓宿主全屏 View / 原生全屏透明无障碍
	// 宿主 View, device93: 1x1 alpha0 的 IME View 不进
	// 无障碍树, provider 挂其上够不着), 两者只在各自
	// 载体包内, 分支经 .t 调用方区分, 此处以载体编号
	// 选宿主避免跨载体引用拉入对方类。
	@静态
	方法 发布(载体 : 整数, 数量 : 整数, 焦点索引 : 整数)
		@code
		huiSemCount = #数量;
		android.view.View host = #载体 == 1
			? (HUI原生输入法宿主.huiNativeA11yView != null
				? HUI原生输入法宿主.huiNativeA11yView
				: HUI原生输入法宿主.huiNativeImeView)
			: HUI安卓宿主.huiHostView;
		android.util.Log.i("HUI", "hui a11y sync count=" + #数量
			+ " focused=" + #焦点索引
			+ " carrier=" + (#载体 == 1 ? "native" : "activity"));
		if (host == null) { huiSemFocused = #焦点索引; return; }
		host.sendAccessibilityEvent(
			android.view.accessibility.AccessibilityEvent.TYPE_WINDOW_CONTENT_CHANGED);
		if (#焦点索引 != huiSemFocused && #焦点索引 >= 0) {
			android.view.accessibility.AccessibilityEvent event =
				android.view.accessibility.AccessibilityEvent.obtain(
					android.view.accessibility.AccessibilityEvent.TYPE_VIEW_ACCESSIBILITY_FOCUSED);
			event.setSource(host, #焦点索引);
			event.setPackageName(host.getContext().getPackageName());
			host.getParent().requestSendAccessibilityEvent(host, event);
		}
		huiSemFocused = #焦点索引;
		@end
	结束 方法

	@静态
	方法 记录语义同步(版本 : 整数, 数量 : 整数, 高dp : 小数)
		@code
		android.util.Log.i("HUI", "hui sem sync version=" + #版本
			+ " count=" + #数量 + " h=" + #高dp);
		@end
	结束 方法
结束 类

// 安卓窗口宿主（P1）：自有全屏 View（静态内部类，平台桥
// 唯一 Java 面）接绘制/触摸/按键/输入法连接/无障碍虚拟
// 节点，全部转发 .t 分发；组件本身纯 .t 自写，不借基本库
// 输入框控件（HX-7）。只被安卓窗口分支实例化。
类 HUI安卓宿主
	@code
	public static android.view.View huiHostView;
	public static long[] huiTimingSlots;
	public static String huiEditorText = "";
	public static int huiEditorCursor = 0;
	public static int huiImeGeneration = 0;
	// polish4: 启动自动弹键盘门控。宿主 View 常驻焦点
	// + onCheckIsTextEditor 恒真时系统对聚焦编辑器自动
	// 显 IME (device126 复现); 改由 显示输入法 显式
	// 置位, 未点输入组件前不自称文本编辑器。
	public static boolean huiImeWanted = false;
	public static boolean huiDensityLogged = false;
	public static boolean huiGlassLogged = false;
	public static boolean huiGlassCacheLogged = false;
	public static boolean huiGlassPresentSampleLogged = false;
	public static boolean huiGlassFaceFallbackLogged = false;
	public static boolean huiGlassThrottleLogged = false;
	public static int huiGlassPassDiagCount = 0;
	public static boolean huiLensLogged = false;
	public static boolean huiLensSnapLogged = false;
	// IME inset (device81): targetSdk 35 edge-to-edge 下
	// adjustResize 不再收缩窗口, 键盘高须经 WindowInsets
	// 喂给内容高。已应用值/待应用值/去抖代次。
	public static int huiImeInsetPx = 0;
	public static int huiImePendingPx = 0;
	public static int huiImeInsetGeneration = 0;
	// B7 inset tokens: last published status/nav/cutout
	// px quads, log only on change (listener fires per
	// IME animation frame). Kinds match HUI平台 边距_*.
	public static int[] huiInsetLast = new int[12];
	public static int huiStatusOffsetPx = 0;
	public static float huiDensity(android.view.View v) {
		android.view.Display display = v.getDisplay();
		if (display != null) {
			android.util.DisplayMetrics metrics =
				new android.util.DisplayMetrics();
			display.getRealMetrics(metrics);
			if (metrics.density > 0.0f) return metrics.density;
		}
		return v.getResources().getDisplayMetrics().density;
	}
	public static void huiPublishInsets(android.view.View v,
			android.view.WindowInsets insets, String carrier) {
		int[] quad = new int[12];
		if (android.os.Build.VERSION.SDK_INT >= 30) {
			android.graphics.Insets s = insets.getInsets(
				android.view.WindowInsets.Type.statusBars());
			android.graphics.Insets n = insets.getInsets(
				android.view.WindowInsets.Type.navigationBars());
			android.graphics.Insets c = insets.getInsets(
				android.view.WindowInsets.Type.displayCutout());
			quad[0] = s.left; quad[1] = s.top;
			quad[2] = s.right; quad[3] = s.bottom;
			quad[4] = n.left; quad[5] = n.top;
			quad[6] = n.right; quad[7] = n.bottom;
			quad[8] = c.left; quad[9] = c.top;
			quad[10] = c.right; quad[11] = c.bottom;
		} else {
			// API<30 no Type.* split: system window insets
			// approximate status (top) / navigation
			// (bottom), cutout token stays 0.
			quad[1] = insets.getSystemWindowInsetTop();
			quad[7] = insets.getSystemWindowInsetBottom();
		}
		// Status bar height fallback (stage C): edge-to-
		// edge / virtual display may report 0 inset.
		if (android.os.Build.VERSION.SDK_INT >= 30) {
			int ignoring = insets.getInsetsIgnoringVisibility(
				android.view.WindowInsets.Type.statusBars()).top;
			if (ignoring > quad[1]) quad[1] = ignoring;
		}
		if (quad[1] <= 0) {
			int resId = v.getResources().getIdentifier(
				"status_bar_height", "dimen", "android");
			if (resId > 0) quad[1] = v.getResources()
				.getDimensionPixelSize(resId);
		}
		int[] loc = new int[2];
		v.getLocationOnScreen(loc);
		int offset = quad[1] - loc[1];
		if (offset < 0) offset = 0;
		if (offset > quad[1]) offset = quad[1];
		boolean changed = offset != huiStatusOffsetPx;
		huiStatusOffsetPx = offset;
		for (int i = 0; i < 12; i++)
			if (quad[i] != huiInsetLast[i]) changed = true;
		if (!changed) return;
		huiInsetLast = quad;
		float density = huiDensity(v);
		for (int kind = 1; kind <= 3; kind++) {
			int o = (kind - 1) * 4;
			#mem<HUI平台.设置边距px>(kind, quad[o], quad[o + 1],
				quad[o + 2], quad[o + 3], density);
		}
		android.util.Log.i("HUI", "hui insets statusTop="
			+ quad[1] + " statusOffset=" + huiStatusOffsetPx
			+ " navBottom=" + quad[7]
			+ " cutoutTop=" + quad[9] + " carrier=" + carrier);
	}
	public static class HUIHostView extends android.view.View {
		public HUIHostView(android.content.Context c) {
			super(c);
			setFocusable(true);
			setFocusableInTouchMode(true);
			setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_YES);
		}
		@Override protected void onDraw(android.graphics.Canvas canvas) {
			super.onDraw(canvas);
			#mem<HUI安卓宿主.静态绘制>(canvas);
		}
		// B7: configChanges union keeps uiMode, activity
		// not recreated; host view receives the change
		// and .t resyncs dark/fontScale + full refresh.
		@Override public void onConfigurationChanged(
				android.content.res.Configuration newConfig) {
			super.onConfigurationChanged(newConfig);
			huiDensityLogged = false;
			requestApplyInsets();
			#mem<HUI安卓宿主.静态配置变化>();
		}
		@Override public boolean onTouchEvent(android.view.MotionEvent e) {
			int a = e.getActionMasked();
			int act = -1;
			if (a == android.view.MotionEvent.ACTION_DOWN) act = 0;
			else if (a == android.view.MotionEvent.ACTION_MOVE) act = 1;
			else if (a == android.view.MotionEvent.ACTION_UP) act = 2;
			else if (a == android.view.MotionEvent.ACTION_CANCEL) act = 3;
			if (act >= 0) #mem<HUI安卓宿主.静态触摸>(act, e.getX(), e.getY());
			return true;
		}
		@Override public boolean onKeyDown(int keyCode, android.view.KeyEvent e) {
			if (#mem<HUI安卓宿主.静态按键>(keyCode, e.getUnicodeChar())) return true;
			return super.onKeyDown(keyCode, e);
		}
		@Override public boolean onKeyMultiple(int keyCode, int repeatCount, android.view.KeyEvent e) {
			String chars = e.getCharacters();
			if (chars != null && chars.length() > 0) {
				#mem<HUI安卓宿主.静态上屏>(chars, false);
				return true;
			}
			return super.onKeyMultiple(keyCode, repeatCount, e);
		}
		@Override public boolean onCheckIsTextEditor() { return huiImeWanted; }
		@Override public android.view.inputmethod.InputConnection onCreateInputConnection(android.view.inputmethod.EditorInfo outAttrs) {
			outAttrs.inputType = android.text.InputType.TYPE_CLASS_TEXT;
			outAttrs.imeOptions = android.view.inputmethod.EditorInfo.IME_ACTION_DONE
				| android.view.inputmethod.EditorInfo.IME_FLAG_NO_EXTRACT_UI;
			outAttrs.initialSelStart = Math.max(0, Math.min(huiEditorCursor, huiEditorText.length()));
			outAttrs.initialSelEnd = outAttrs.initialSelStart;
			// Full editor (not dummy): IME queries surrounding
			// text/selection/extracted text to decide composing
			// vs direct commit; dummy connection made Baidu IME
			// commit letters directly with no candidates
			// (device34-37). Editable mirrors .t text, synced
			// on focus change; super.* keeps it updated.
			android.view.inputmethod.BaseInputConnection conn =
				new android.view.inputmethod.BaseInputConnection(this, true) {
				@Override public boolean commitText(CharSequence text, int newCursorPosition) {
					super.commitText(text, newCursorPosition);
					#mem<HUI安卓宿主.静态上屏>(text.toString(), false);
					return true;
				}
				@Override public boolean setComposingText(CharSequence text, int newCursorPosition) {
					super.setComposingText(text, newCursorPosition);
					#mem<HUI安卓宿主.静态上屏>(text.toString(), true);
					return true;
				}
				@Override public boolean finishComposingText() {
					super.finishComposingText();
					#mem<HUI安卓宿主.静态结束组字>();
					return true;
				}
				@Override public boolean deleteSurroundingText(int beforeLength, int afterLength) {
					super.deleteSurroundingText(beforeLength, afterLength);
					for (int i = 0; i < beforeLength; i++)
						#mem<HUI安卓宿主.静态按键>(67, 0);
					for (int i = 0; i < afterLength; i++)
						#mem<HUI安卓宿主.静态按键>(112, 0);
					return true;
				}
				@Override public boolean performEditorAction(int actionCode) {
					if (actionCode != android.view.inputmethod.EditorInfo.IME_ACTION_NONE)
						#mem<HUI安卓宿主.静态按键>(66, 0);
					return true;
				}
				@Override public boolean sendKeyEvent(android.view.KeyEvent e) {
					if (e.getAction() == android.view.KeyEvent.ACTION_DOWN)
						return #mem<HUI安卓宿主.静态按键>(e.getKeyCode(), e.getUnicodeChar());
					return true;
				}
			};
			android.text.Editable editable = conn.getEditable();
			if (editable != null) {
				editable.replace(0, editable.length(), huiEditorText);
				int cursor = Math.max(0, Math.min(huiEditorCursor, editable.length()));
				android.text.Selection.setSelection(editable, cursor);
			}
			return conn;
		}
		@Override public android.view.accessibility.AccessibilityNodeProvider getAccessibilityNodeProvider() {
			return HUI无障碍表.huiProvider(this);
		}
	}
	@end

	@静态
	变量 当前宿主 : HUI安卓宿主?

	变量 所属窗口 : HUI窗口?
	变量 适配器 : HUI安卓画布?
	// 毛玻璃离屏捕获 (安卓窗口): 整帧位图+画布缓存
	// (尺寸变化才重建), 玻璃捕获中 为下一帧是否离屏
	// 的自适应状态 (适配器 玻璃待捕获/本帧数 驱动)。
	// 双缓冲轮转保留。device129 实证捕获帧整图贴回
	// 软件层呈现近全白 (迟滞恒捕获暴露; 旧隔帧退出
	// 把捕获层丢弃、硬件帧上屏掩盖), 且软件层翻转
	// 重建整屏 drawing cache 致 OOM。现捕获遍只算
	// 玻璃缓存, 同帧硬件二遍呈现, 永不切软件层、
	// 永不整图贴回 (见 绘制宿主 两遍)。
	变量 离屏位图 : 位图对象?
	变量 离屏画布 : 画布对象?
	变量 离屏位图乙 : 位图对象?
	变量 离屏画布乙 : 画布对象?
	变量 离屏用乙 : 逻辑型 = 假
	变量 玻璃捕获中 : 逻辑型 = 假
	// 玻璃硬件直绘 (perf): 上帧玻璃面全缓存命中且内容/
	// 滚动/子滚动/布局代次未变时, 本帧不离屏捕获不软件
	// 层, 硬件画布直绘+贴缓存小图。代次变化或本帧出现
	// 未命中 (新玻璃面) 回捕获帧重算入槽。
	变量 玻璃硬件可绘 : 逻辑型 = 假
	变量 玻璃硬件内容代次 : 整数 = -1
	变量 玻璃硬件滚动代次 : 整数 = -1
	变量 玻璃硬件子滚动代次 : 整数 = -1
	变量 玻璃硬件布局代次 : 整数 = -1
	// 滚动中捕获节流 (帧时 2026-12-26): 仅滚动代次
	// 变化且距上次捕获 <100ms、滚动仍在动 (<50ms
	// 内变过) 时本帧不捕获, 硬件单遍+陈旧槽贴回
	// (backdrop 模糊低频, 陈旧 ≤100ms); 停滚后
	// 节流帧已排刷新, 滚动稳定 ≥50ms 的帧补捕获
	// 刷新 backdrop 不冻结。内容/子滚动/布局代次
	// 变化不节流 (新内容/抽屉/浮层立即捕获)。
	变量 上次捕获毫秒 : 整数 = 0
	变量 滚动变化毫秒 : 整数 = 0
	变量 上见滚动代次 : 整数 = -1
	变量 玻璃节流中 : 逻辑型 = 假
	变量 上帧毫秒 : 整数 = 0
	变量 已安装 : 逻辑型 = 假
	@静态
	方法 刷新当前()
		HUI安卓宿主.静态刷新()
	结束 方法

	@静态
	方法 静态刷新()
		@code
		if (huiHostView != null) huiHostView.postInvalidate();
		@end
	结束 方法

	方法 安装(窗口 : HUI窗口)
		所属窗口 = 窗口
		如果 已安装 则
			返回()
		结束 如果
		适配器 = 创建 HUI安卓画布
		当前宿主 = 本对象
		已安装 = 真
		变量 探针画板 : 画板 = 创建 画板
		HUI安卓宿主.安装宿主视图(探针画板)
		HUI安卓宿主.同步系统深色()
	结束 方法

	// 把自有宿主 View 装到载体 Activity：经画板 peer 的
	// view.getContext() 回真载体（P0 实证路径），再换成
	// 自有宿主 View 作 content view。必须静态。
	@静态
	方法 安装宿主视图(组件 : 可视化组件)
		@code
		android.view.View v = #组件.getView();
		android.app.Activity act = (android.app.Activity) v.getContext();
		// 键盘避让（B2/device81）：adjustResize 在
		// targetSdk 35 edge-to-edge 下不再收缩窗口，
		// 保留作旧系统兜底；键盘高经宿主 IME inset
		// 监听扣内容高，焦点滚入由窗口排布后处理。
		act.getWindow().setSoftInputMode(
			android.view.WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE
			| android.view.WindowManager.LayoutParams.SOFT_INPUT_STATE_HIDDEN);
		huiHostView = new HUIHostView(act);
		act.setContentView(huiHostView);
		// 内容高 = 画布高 - IME inset。inset 动画逐帧
		// 变化, 只在稳定值 (80ms 无新值) 应用一次,
		// 免逐帧全量重排; 收起回 0 立即恢复。监听形
		// 照 TieDirect insets 先例 (具名变量+setter);
		// 构造器匿名类与重写 onApplyWindowInsets 两形
		// 均被前端静默丢弃/占位 (dex 无串实证)。返回
		// insets 不消费。API<30 无 Type.ime, 旧
		// adjustResize 收缩宿主本身, inset 恒 0 不双扣。
		android.view.View.OnApplyWindowInsetsListener insetsListener =
			new android.view.View.OnApplyWindowInsetsListener() {
			public android.view.WindowInsets onApplyWindowInsets(
					android.view.View v,
					android.view.WindowInsets insets) {
				int bottom = 0;
				if (android.os.Build.VERSION.SDK_INT >= 30)
					bottom = insets.getInsets(
						android.view.WindowInsets.Type.ime()).bottom;
				// B7: status/nav/cutout tokens (keyboard
				// token only on debounced applied value).
				huiPublishInsets(v, insets, "activity");
				huiImePendingPx = bottom;
				huiImeInsetGeneration = huiImeInsetGeneration + 1;
				if (bottom == 0) {
					if (huiImeInsetPx != 0) {
						huiImeInsetPx = 0;
						android.util.Log.i("HUI",
							"hui ime inset px=0 carrier=activity");
						#mem<HUI平台.设置边距px>(4, 0, 0, 0, 0,
							huiDensity(v));
						v.invalidate();
					}
				} else {
					#mem<HUI安卓宿主.延迟应用键盘高>(
						huiImeInsetGeneration);
				}
				return insets;
			}
		};
		huiHostView.setOnApplyWindowInsetsListener(insetsListener);
		huiHostView.requestApplyInsets();
		huiHostView.requestFocus();
		@end
	结束 方法

	// 显示输入法：宿主 View 全屏常驻焦点，点输入组件是
	// 内部焦点变化、安卓焦点不变，系统看不见「用户点了
	// 编辑器」，单 SHOW_IMPLICIT 被抑制（2026-12-21
	// device29：mServedView/连接都在、mBoundToMethod=
	// false、键盘不出）。先 restartInput 逼输入法绑定
	// 新编辑状态再隐式显示；350ms 后无条件 SHOW_FORCED
	// （用户点输入框即明确意图）。不得以 ime inset 可见
	// 跳过强制显示：旧进程/旧窗口键盘 inset 可残留可见，
	// 随后被系统收掉，组合框编辑区两轮一出一不出
	// （device52/53）。每次显隐递增代次，延迟任务只认
	// 最新代次，点下拉按钮隐藏后旧任务不得复活键盘。
	// 焦点切换时把 .t 文本/光标同步给 Java 编辑器镜像，
	// restartInput 后 onCreateInputConnection 据此初始化
	// Editable 与 initialSel。IME 发起的变更不回同步
	// （会清组字区），镜像靠 super.* 跟随。
	@静态
	方法 同步编辑器(文本内容 : 文本, 光标 : 整数)
		@code
		huiEditorText = #文本内容 == null ? "" : #文本内容;
		huiEditorCursor = #光标;
		@end
	结束 方法

	// 剪贴板（B2）：系统 ClipboardManager 纯文本。
	@静态
	方法 写剪贴板(文本内容 : 文本)
		@code
		if (huiHostView == null) return;
		android.content.ClipboardManager cm =
			(android.content.ClipboardManager) huiHostView.getContext()
				.getSystemService(android.content.Context.CLIPBOARD_SERVICE);
		if (cm == null) return;
		cm.setPrimaryClip(android.content.ClipData.newPlainText(
			"hui", #文本内容 == null ? "" : #文本内容));
		@end
	结束 方法

	@静态
	方法 读剪贴板() : 文本
		@code
		if (huiHostView == null) return "";
		android.content.ClipboardManager cm =
			(android.content.ClipboardManager) huiHostView.getContext()
				.getSystemService(android.content.Context.CLIPBOARD_SERVICE);
		if (cm == null || !cm.hasPrimaryClip()) return "";
		android.content.ClipData clip = cm.getPrimaryClip();
		if (clip == null || clip.getItemCount() == 0) return "";
		CharSequence text = clip.getItemAt(0).coerceToText(huiHostView.getContext());
		return text == null ? "" : text.toString();
		@end
	结束 方法

	// 光标闪烁节拍（B2）：延迟回调窗口翻转相位，
	// 不逐帧重绘。代次防旧任务复活（同输入法显隐）。
	// 手势时间 (B5): 与原生触摸事件时间同为 uptime
	// 毫秒口径, 连点间隔判定用。
	@静态
	方法 取当前毫秒() : 整数
		@code
		return (int) android.os.SystemClock.uptimeMillis();
		@end
	结束 方法

	// 帧统计耗时槽（inspect）：nanoTime 标记/差值微秒，
	// 槽 0 布局 1 绘制 2 提交 3 同步。纯 @code 叶子。
	@静态
	方法 标记时刻(槽 : 整数)
		@code
		if (huiTimingSlots == null) huiTimingSlots = new long[8];
		if (#槽 >= 0 && #槽 < 8)
			huiTimingSlots[#槽] = System.nanoTime();
		@end
	结束 方法

	@静态
	方法 取耗时微秒(槽 : 整数) : 整数
		@code
		if (huiTimingSlots == null || #槽 < 0 || #槽 >= 8)
			return 0;
		long us = (System.nanoTime() - huiTimingSlots[#槽]) / 1000;
		if (us < 0) us = 0;
		if (us > 2000000000L) us = 2000000000L;
		return (int) us;
		@end
	结束 方法

	@静态
	方法 延迟闪烁(代次 : 整数, 毫秒 : 整数)
		@code
		if (huiHostView == null) return;
		final int generation = #代次;
		huiHostView.postDelayed(new Runnable() {
			@Override public void run() {
				#mem<HUI窗口.静态闪烁到时>(generation);
			}
		}, #毫秒);
		@end
	结束 方法

	// 长按选词节拍（B2）：按下后 500ms 回调输入框
	// 静态检查（仍按下且未移动才选词）。
	@静态
	方法 延迟长按(代次 : 整数)
		@code
		if (huiHostView == null) return;
		final int generation = #代次;
		huiHostView.postDelayed(new Runnable() {
			@Override public void run() {
				#mem<HUI窗口.静态长按到时>(generation);
			}
		}, 500);
		@end
	结束 方法

	// 呈现计时 (B4): 提示框 (种类 1) / 提示条 (种类 2)
	// 自动消失延迟回调, 纯 @code 一层匿名形照闪烁先例,
	// 经 HUI窗口 静态转发防 @code 回指呈现类成环。排计时
	// 打日志直证 (判定据此证计时已排, 旧包 dex 无此串)。
	@静态
	方法 延迟呈现(种类 : 整数, 代次 : 整数, 毫秒 : 整数)
		@code
		if (huiHostView == null) return;
		final int kind = #种类;
		final int generation = #代次;
		android.util.Log.i("HUI", (kind == 1
			? "hui toast timer ms=" : kind == 2
			? "hui snackbar timer ms=" : "hui gesture timer ms=")
			+ #毫秒);
		huiHostView.postDelayed(new Runnable() {
			@Override public void run() {
				#mem<HUI窗口.静态呈现到时>(kind, generation);
			}
		}, #毫秒);
		@end
	结束 方法

	@静态
	方法 显示输入法(显示 : 逻辑型)
		@code
		if (huiHostView == null) return;
		final android.view.inputmethod.InputMethodManager imm =
			(android.view.inputmethod.InputMethodManager) huiHostView.getContext()
				.getSystemService(android.content.Context.INPUT_METHOD_SERVICE);
		if (imm == null) return;
		final int generation = ++huiImeGeneration;
		android.util.Log.i("HUI", "hui ime wanted=" + #显示 + " carrier=activity");
		if (#显示) {
			// 先置位再 requestFocus/restartInput: 系统据
			// onCheckIsTextEditor 决定是否给真连接/显 IME,
			// 点输入框仍能弹 (device29/52/53 路径不变)。
			huiImeWanted = true;
			huiHostView.requestFocus();
			imm.restartInput(huiHostView);
			imm.showSoftInput(huiHostView, android.view.inputmethod.InputMethodManager.SHOW_IMPLICIT);
			huiHostView.postDelayed(new Runnable() {
				@Override public void run() {
					if (huiHostView == null || generation != huiImeGeneration || !huiImeWanted) return;
					imm.showSoftInput(huiHostView, android.view.inputmethod.InputMethodManager.SHOW_FORCED);
				}
			}, 350);
		} else {
			huiImeWanted = false;
			imm.hideSoftInputFromWindow(huiHostView.getWindowToken(), 0);
		}
		@end
	结束 方法

	// 读系统 uiMode 同步深色标记。必须静态（实例叶子
	// peer 接收者伪 jobject 坑，2026-12-21）。
	@静态
	方法 同步系统深色()
		@code
		int 模式 = #mem<安卓应用.取安卓应用>().getResources().getConfiguration().uiMode & android.content.res.Configuration.UI_MODE_NIGHT_MASK;
		#mem<主题.设置系统深色>(模式 == android.content.res.Configuration.UI_MODE_NIGHT_YES);
		float 字体缩放 = #mem<安卓应用.取安卓应用>().getResources().getConfiguration().fontScale;
		android.util.Log.i("HUI", "hui fontScale=" + 字体缩放 + " source=app");
		#mem<主题.设置字体缩放千分>((int) (字体缩放 * 1000.0f));
		@end
	结束 方法

	// 配置变化跟随 (B7): 宿主 View onConfigurationChanged
	// 转交; 同步深色/字体缩放后整树失效刷全部窗口
	// (强制家族时令牌不变, 状态文本仍须跟随系统值)。
	@静态
	方法 静态配置变化()
		HUI安卓宿主.同步系统深色()
		HUI安卓宿主.记录配置变化(主题.系统深色)
		组件基类.标记主题变化()
	结束 方法

	@静态
	方法 记录配置变化(深色 : 逻辑型)
		@code
		android.util.Log.i("HUI", "hui config changed dark="
			+ #深色 + " carrier=activity");
		@end
	结束 方法

	// 密度取宿主视图所在 Display 的真实 metrics, 不取
	// Resources/Application 口径: device71/72 虚拟屏
	// 420dpi 上 Resources 与 Display.getMetrics 仍报
	// 320dpi (density=2.0, 行距 108px=54dp) -- getMetrics
	// 是应用兼容口径, getRealMetrics 才是屏物理密度
	// (2.625); 排布 dp/绘制缩放/触摸换算/bounds px 须
	// 同源。兼容缩放本身的根因在清单: component.property
	// 片段曾覆盖 carrier configChanges 丢 density 位
	// (manifest 合并已改并集), supports-screens
	// anyDensity 另声明 (见 HUI窗口)。宿主未装时回退
	// Application 口径。首次取密度打一行来源日志
	// (hui density ...) 供判定实证各口径数值。
	方法 取密度() : 小数
		变量 宿主密度 : 小数 = HUI安卓宿主.取宿主密度()
		如果 宿主密度 > 0.0 则
			返回 宿主密度
		结束 如果
		返回 像素操作.DP到PX(100) / 100.0
	结束 方法

	@静态
	方法 取宿主密度() : 小数
		@code
		if (huiHostView == null) return 0.0;
		android.view.Display display = huiHostView.getDisplay();
		float realDensity = 0.0f;
		if (display != null) {
			android.util.DisplayMetrics metrics =
				new android.util.DisplayMetrics();
			display.getRealMetrics(metrics);
			realDensity = metrics.density;
		}
		if (!huiDensityLogged && display != null) {
			huiDensityLogged = true;
			android.util.DisplayMetrics compat =
				new android.util.DisplayMetrics();
			display.getMetrics(compat);
			android.util.DisplayMetrics res =
				huiHostView.getResources().getDisplayMetrics();
			int configDpi = huiHostView.getResources()
				.getConfiguration().densityDpi;
			android.util.Log.i("HUI", "hui density real="
				+ realDensity + " compat=" + compat.density
				+ " resources=" + res.density
				+ " configDpi=" + configDpi
				+ " host=" + huiHostView.getWidth() + "x"
				+ huiHostView.getHeight()
				+ " display=" + display.getDisplayId());
		}
		if (realDensity > 0.0f) return realDensity;
		return huiHostView.getResources().getDisplayMetrics().density;
		@end
	结束 方法

	// 已应用的键盘高 (px, device81 IME inset 稳定值)。
	@静态
	方法 取键盘高px() : 整数
		@code
		return huiImeInsetPx;
		@end
	结束 方法

	// 状态栏内容顶偏移 px (阶段 C, 系统已避让为 0)。
	@静态
	方法 取状态栏偏移px() : 整数
		@code
		return huiStatusOffsetPx;
		@end
	结束 方法

	// IME inset 稳定值应用 (device81): 监听只记录待
	// 应用值并转交此处延迟 80ms; 期间有新值代次不符
	// 作废, 动画逐帧不重排, 稳定后一次收缩+滚入。
	// 两层匿名类引用外层静态字段会被前端静默丢弃
	// (dex 无串实证), 延迟 Runnable 须在此一层形。
	@静态
	方法 延迟应用键盘高(代次 : 整数)
		@code
		if (huiHostView == null) return;
		final int generation = #代次;
		huiHostView.postDelayed(new Runnable() {
			@Override public void run() {
				if (generation != huiImeInsetGeneration) return;
				if (huiImePendingPx == huiImeInsetPx) return;
				huiImeInsetPx = huiImePendingPx;
				android.util.Log.i("HUI", "hui ime inset px="
					+ huiImeInsetPx + " carrier=activity");
				if (huiHostView != null) {
					#mem<HUI平台.设置边距px>(4, 0, 0, 0,
						huiImeInsetPx, huiDensity(huiHostView));
					huiHostView.invalidate();
				}
			}
		}, 80);
		@end
	结束 方法

	// 毛玻璃真 backdrop 首次生效日志 (判定针, 双载体
	// 各一串; 旧包 dex 无此串)。
	@静态
	方法 记录玻璃()
		@code
		if (!huiGlassLogged) {
			huiGlassLogged = true;
			android.util.Log.i("HUI", "hui glass backdrop activity");
		}
		@end
	结束 方法

	// 玻璃缓存命中首次日志 (perf 判定针): 硬件直绘帧
	// 命中贴小图时打, 旧包无此串即旧 FAIL。
	@静态
	方法 记录玻璃缓存()
		@code
		if (!huiGlassCacheLogged) {
			huiGlassCacheLogged = true;
			android.util.Log.i("HUI", "hui glass cache hit activity");
		}
		@end
	结束 方法

	// 呈现遍自愈采样首次日志 (drawer-blur2 判定针):
	// 呈现遍玻璃面未命中改采样入槽时打, 旧包无此串。
	@静态
	方法 记录玻璃呈现采样()
		@code
		if (!huiGlassPresentSampleLogged) {
			huiGlassPresentSampleLogged = true;
			android.util.Log.i("HUI", "hui glass present sample activity");
		}
		@end
	结束 方法

	// 玻璃面色回退首次日志 (drawer-blur2 判定针):
	// 硬件遍无陈旧槽只叠面色时打, 与呈现采样行
	// 分辨面色帧来源 (旧包无此串)。
	@静态
	方法 记录玻璃面色回退()
		@code
		if (!huiGlassFaceFallbackLogged) {
			huiGlassFaceFallbackLogged = true;
			android.util.Log.i("HUI", "hui glass face fallback activity");
		}
		@end
	结束 方法

	// 滚动捕获节流首次日志 (帧时判定针, 旧包无此串):
	// 节流帧硬件单遍+陈旧槽贴回时打。
	@静态
	方法 记录玻璃节流()
		@code
		if (!huiGlassThrottleLogged) {
			huiGlassThrottleLogged = true;
			android.util.Log.i("HUI", "hui glass capture throttle activity");
		}
		@end
	结束 方法

	// 液态透镜首次生效日志 (判定针, 旧包 dex 无此串):
	// 安卓透镜小图贴回首帧打; 快照日志带采样非空计数
	// 实证采样源非空 (device131/132 诊断日志为空教训)。
	@静态
	方法 记录透镜()
		@code
		if (!huiLensLogged) {
			huiLensLogged = true;
			android.util.Log.i("HUI", "hui liquid lens activity");
		}
		@end
	结束 方法

	@静态
	方法 记录透镜快照(非空数 : 整数, 宽 : 整数, 高 : 整数)
		@code
		if (!huiLensSnapLogged) {
			huiLensSnapLogged = true;
			android.util.Log.i("HUI", "hui lens snapshot nonzero="
				+ #非空数 + " size=" + #宽 + "x" + #高);
		}
		@end
	结束 方法

	@静态
	方法 记录玻璃原生()
		@code
		if (!huiGlassLogged) {
			huiGlassLogged = true;
			android.util.Log.i("HUI", "hui glass backdrop native");
		}
		@end
	结束 方法

	@静态
	方法 记录透镜原生(非空数 : 整数)
		@code
		if (!huiLensLogged) {
			huiLensLogged = true;
			android.util.Log.i("HUI", "hui liquid lens native nonzero="
				+ #非空数);
		}
		@end
	结束 方法

	// 两遍呈现诊断 (device129 白帧): 捕获遍玻璃计数/
	// 未命中 + 呈现遍未命中 + 离屏中心像素, 限 16 次。
	// presentmiss>0 即呈现遍有玻璃面回退面色 (device130
	// 抽屉锐梯度判据), 须为 0。
	@静态
	方法 记录玻璃遍(计数 : 整数, 未命中 : 整数, 呈现未命中 : 整数, 位图 : 位图对象)
		@code
		if ((huiGlassPassDiagCount < 16 || #呈现未命中 > 0) && #位图 != null) {
			huiGlassPassDiagCount++;
			int px = #位图.getPixel(#位图.getWidth() / 2, #位图.getHeight() / 2);
			android.util.Log.i("HUI", "hui glass pass count=" + #计数
				+ " miss=" + #未命中 + " presentmiss=" + #呈现未命中
				+ " px=" + Integer.toHexString(px));
		}
		@end
	结束 方法

	@静态
	方法 静态绘制(画布 : 画布对象)
		变量 宿主 : HUI安卓宿主 = 当前宿主
		如果 宿主 != 空 则
			宿主.绘制宿主(画布)
		结束 如果
	结束 方法

	// 单遍绘制: 目标为离屏画布时位图非空 (backdrop
	// 采样), 目标为硬件画布时位图空 (玻璃贴缓存小图
	// 或面色回退+待捕获)。帧前 saveCount 守卫防组件
	// save/restore 失衡污染跨帧复用画布。
	方法 绘制一遍(目标 : 画布对象, 位图 : 位图对象, 密度 : 小数, 状态顶dp : 小数, 宽 : 小数, 高 : 小数, 呈现遍 : 逻辑型)
		目标.填充(主题.背景色)
		变量 帧前状态 : 整数 = 目标.当前状态()
		目标.保存()
		目标.缩放((密度 : 单精度小数), (密度 : 单精度小数))
		目标.平移((0.0 : 单精度小数), (状态顶dp : 单精度小数))
		变量 当前适配器 : HUI安卓画布 = 适配器
		当前适配器.设置目标(目标)
		当前适配器.设置玻璃帧(位图, 密度, 状态顶dp, 呈现遍)
		所属窗口.绘制根布局(适配器, 宽, 高)
		目标.恢复到指定状态(帧前状态)
	结束 方法

	方法 绘制宿主(画布 : 画布对象)
		变量 密度 : 小数 = 取密度()
		如果 所属窗口 == 空 则
			画布.填充(主题.背景色)
			返回()
		结束 如果
		// 毛玻璃离屏捕获: 玻璃面在场帧整帧绘入离屏位图
		// (backdrop 可读), 绘毕整图贴回硬件画布; 无玻璃
		// 面保持硬件直绘。捕获状态由适配器本帧玻璃计数
		// 自适应 (见 HUI安卓画布.设置玻璃帧)。
		如果 玻璃捕获中 且 主题.玻璃启用 == 假 则
			玻璃捕获中 = 假
			玻璃硬件可绘 = 假
		结束 如果
		变量 本帧捕获 : 逻辑型 = 玻璃捕获中 且 主题.玻璃启用 且 画布.宽度() > 0 且 画布.高度() > 0
		如果 本帧捕获 且 玻璃硬件可绘 且 玻璃硬件内容代次 == 组件基类.内容代次 且 玻璃硬件滚动代次 == 组件基类.滚动代次 且 玻璃硬件子滚动代次 == 组件基类.子滚动代次 且 玻璃硬件布局代次 == 组件基类.布局代次 则
			本帧捕获 = 假
		结束 如果
		// 滚动中捕获节流: 见字段注。滚动代次变化时刻
		// 每帧跟踪 (惯性步进在排布期改代次, 本帧排布
		// 在绘制一遍内, 故变化时刻滞后一帧口径)。
		变量 节流现在 : 整数 = 取当前毫秒()
		如果 组件基类.滚动代次 != 上见滚动代次 则
			上见滚动代次 = 组件基类.滚动代次
			滚动变化毫秒 = 节流现在
		结束 如果
		玻璃节流中 = 假
		如果 本帧捕获 且 玻璃硬件可绘 且 上次捕获毫秒 > 0 且 节流现在 - 上次捕获毫秒 < 100 且 节流现在 - 滚动变化毫秒 < 50 且 玻璃硬件内容代次 == 组件基类.内容代次 且 玻璃硬件子滚动代次 == 组件基类.子滚动代次 且 玻璃硬件布局代次 == 组件基类.布局代次 且 玻璃硬件滚动代次 != 组件基类.滚动代次 则
			本帧捕获 = 假
			玻璃节流中 = 真
			HUI安卓宿主.记录玻璃节流()
		结束 如果
		如果 本帧捕获 则
			上次捕获毫秒 = 节流现在
		结束 如果
		变量 目标 : 画布对象 = 画布
		变量 本帧位图 : 位图对象 = 离屏位图
		如果 本帧捕获 则
			离屏用乙 = 离屏用乙 == 假
			如果 离屏用乙 则
				如果 离屏位图乙 == 空 或 离屏位图乙.宽度 != 画布.宽度() 或 离屏位图乙.高度 != 画布.高度() 则
					如果 离屏位图乙 != 空 则
						离屏位图乙.回收()
					结束 如果
					离屏位图乙 = 位图对象.创建空位图(画布.宽度(), 画布.高度(), 位图配置.ARGB_8888)
					离屏画布乙 = 画布对象.创建画布(离屏位图乙)
				结束 如果
				本帧位图 = 离屏位图乙
				目标 = 离屏画布乙
			否则
				如果 离屏位图 == 空 或 离屏位图.宽度 != 画布.宽度() 或 离屏位图.高度 != 画布.高度() 则
					如果 离屏位图 != 空 则
						离屏位图.回收()
					结束 如果
					离屏位图 = 位图对象.创建空位图(画布.宽度(), 画布.高度(), 位图配置.ARGB_8888)
					离屏画布 = 画布对象.创建画布(离屏位图)
				结束 如果
				本帧位图 = 离屏位图
				目标 = 离屏画布
			结束 如果
		结束 如果
		变量 宽 : 小数 = 画布.宽度() / 密度
		// 键盘避让 (device81): 内容高扣 IME inset,
		// 收缩触发排布根主体滚入焦点; 背景仍填满画布,
		// 键盘区由键盘盖住。收起 inset 回 0 高恢复。
		变量 状态顶dp : 小数 = HUI安卓宿主.取状态栏偏移px() / 密度
		变量 高 : 小数 = 画布.高度() / 密度 - 状态顶dp - HUI安卓宿主.取键盘高px() / 密度
		如果 高 < 0.0 则
			高 = 0.0
		结束 如果
		变量 当前适配器 : HUI安卓画布 = 适配器
		当前适配器.玻璃帧号 = 当前适配器.玻璃帧号 + 1
		// 动画时钟帧喂入 (阶段 F): 真实帧间隔推进补间,
		// 两遍共用一次推进, 不得二遍重复落值。
		变量 现在毫秒 : 整数 = 取当前毫秒()
		变量 帧间隔 : 小数 = 16.667
		如果 上帧毫秒 > 0 且 现在毫秒 > 上帧毫秒 则
			帧间隔 = 现在毫秒 - 上帧毫秒
		结束 如果
		上帧毫秒 = 现在毫秒
		组件基类.帧间隔毫秒 = 帧间隔
		HUI动画时钟.帧推进(帧间隔)
		所属窗口.本帧布局微秒 = 0
		所属窗口.本帧绘制微秒 = 0
		如果 本帧捕获 则
			// 捕获遍: 整树绘入离屏只为 backdrop 采样+
			// 玻璃缓存入槽, 不呈现 (device129 整图贴回
			// 软件层近全白, 且层翻转重建 cache 致 OOM)。
			绘制一遍(目标, 本帧位图, 密度, 状态顶dp, 宽, 高, 假)
			变量 捕获计数 : 整数 = 当前适配器.玻璃本帧数
			变量 捕获未命中 : 整数 = 当前适配器.玻璃本帧未命中数
			// 呈现遍: 同帧硬件画布重绘整树, 玻璃面贴
			// 捕获遍刚入槽的缓存小图 (全命中口径, 同帧
			// 存储帧号放行代次差); 未命中带本帧捕获
			// 位图自愈采样入槽, 不回退面色 (drawer-
			// blur2, device130-135 抽屉面色帧)。
			绘制一遍(画布, 本帧位图, 密度, 状态顶dp, 宽, 高, 真)
			HUI安卓宿主.记录玻璃遍(捕获计数, 捕获未命中, 当前适配器.玻璃本帧未命中数, 本帧位图)
			如果 捕获计数 == 0 且 当前适配器.玻璃本帧数 == 0 则
				玻璃捕获中 = 假
				玻璃硬件可绘 = 假
			否则 当前适配器.玻璃本帧未命中数 == 0
				玻璃硬件可绘 = 真
				玻璃硬件内容代次 = 组件基类.内容代次
				玻璃硬件滚动代次 = 组件基类.滚动代次
				玻璃硬件子滚动代次 = 组件基类.子滚动代次
				玻璃硬件布局代次 = 组件基类.布局代次
			否则
				// 呈现遍仍有未命中 (代次在两遍间变化):
				// 下帧再捕获, 本帧已硬件呈现不白帧。
				玻璃硬件可绘 = 假
				刷新当前()
			结束 如果
		否则
			// 硬件单遍 (无捕获位图, 呈现遍=假): 节流帧
			// 与硬件直绘帧共用此路, 玻璃面贴陈旧槽
			// (含 drawer-blur2 宽松矩形档), 无槽面色回退
			// 计未命中; 节流帧不自愈采样 (无本帧位图)。
			绘制一遍(画布, 空, 密度, 状态顶dp, 宽, 高, 假)
			如果 当前适配器.玻璃待捕获 == 真 且 玻璃节流中 则
				// 节流帧: 保硬件代次供下帧节流判定,
				// 排刷新使停滚后补捕获帧必到 (滚动
				// 稳定 ≥50ms 或捕获龄 ≥100ms 即捕获)。
				玻璃捕获中 = 真
				刷新当前()
			否则 当前适配器.玻璃待捕获 == 真
				玻璃捕获中 = 真
				玻璃硬件可绘 = 假
				HUI安卓宿主.记录玻璃()
				刷新当前()
			否则 玻璃捕获中 且 当前适配器.玻璃本帧数 > 0 且 当前适配器.玻璃本帧未命中数 == 0
				玻璃硬件可绘 = 真
				玻璃硬件内容代次 = 组件基类.内容代次
				玻璃硬件滚动代次 = 组件基类.滚动代次
				玻璃硬件子滚动代次 = 组件基类.子滚动代次
				玻璃硬件布局代次 = 组件基类.布局代次
			结束 如果
		结束 如果
		如果 HUI动画时钟.需要帧() 则
			刷新当前()
		结束 如果
		HUI安卓宿主.标记时刻(3)
		所属窗口.同步无障碍(密度, 宽, 高, 0, HUI安卓宿主.取状态栏偏移px())
		// inspect 帧样本：提交交 HWUI 合成进程内不可测 -1。
		HUI渲染统计.记录帧(现在毫秒, 所属窗口.本帧布局微秒, 所属窗口.本帧绘制微秒, -1, HUI安卓宿主.取耗时微秒(3), 0)
	结束 方法

	@静态
	方法 静态触摸(动作 : 整数, 横px : 小数, 纵px : 小数)
		变量 宿主 : HUI安卓宿主 = 当前宿主
		如果 宿主 != 空 且 宿主.所属窗口 != 空 则
			变量 密度 : 小数 = 宿主.取密度()
			宿主.所属窗口.处理触摸坐标(动作, 横px / 密度, 纵px / 密度 - HUI安卓宿主.取状态栏偏移px() / 密度)
		结束 如果
	结束 方法

	@静态
	方法 静态按键(键码 : 整数, 码点 : 整数) : 逻辑型
		变量 宿主 : HUI安卓宿主 = 当前宿主
		如果 宿主 == 空 或 宿主.所属窗口 == 空 则
			返回 假
		结束 如果
		返回 宿主.所属窗口.处理按键坐标(键码, 码点)
	结束 方法

	@静态
	方法 静态上屏(文本内容 : 文本, 是否组字 : 逻辑型)
		变量 宿主 : HUI安卓宿主 = 当前宿主
		如果 宿主 != 空 且 宿主.所属窗口 != 空 则
			宿主.所属窗口.处理输入文本(文本内容, 是否组字)
		结束 如果
	结束 方法

	@静态
	方法 静态结束组字()
		变量 宿主 : HUI安卓宿主 = 当前宿主
		如果 宿主 != 空 且 宿主.所属窗口 != 空 则
			宿主.所属窗口.处理结束组字()
		结束 如果
	结束 方法
结束 类

// 焦点代理：组件基类.请求焦点 经此转交窗口（免核心
// 跨文件引用 HUI窗口.设置焦点 未解析占位）。
@设计器元数据(分组=[[内部]], 说明=[[焦点代理内部组件]], 内部=真)
类 HUI焦点代理 : 组件基类
	变量 所属窗口 : HUI窗口?
	方法 转交设置焦点(组件 : 组件基类)
		如果 所属窗口 != 空 则
			所属窗口.设置焦点(组件)
		结束 如果
	结束 方法
结束 类

// supports-screens: HUI 自绘按 dp 排布、任意密度自适应,
// 声明 anyDensity 关系统兼容缩放 (device71: 无此声明时
// 420dpi 虚拟屏上 Resources 报 320dpi、窗口被兼容缩放,
// 无障碍 bounds px 与屏触摸 px 不一致)。
@附加清单([[<supports-screens android:anyDensity="true" android:smallScreens="true" android:normalScreens="true" android:largeScreens="true" android:xlargeScreens="true"/>]], 节点="manifest")
@原生表面
类 HUI窗口 : 窗口
	变量 根组件 : 组件基类?
	变量 触摸捕获 : 组件基类?
	变量 焦点组件 : 组件基类?
	// 本次获焦来自触摸点选：抑制焦点环（focus-visible
	// 语义，键盘获焦才画环）。
	变量 触摸获焦待定 : 逻辑型 = 假
	// 手势与滚动仲裁 (B5): 识别器喂全部触摸; 按下
	// 捕获为手势目标, 拖动超阈值转移捕获到可滚动
	// 祖先后手势目标作废。抑制激活: 停惯性点按/长按
	// 后抬起以取消代抬起, 不触发点击/选定。
	变量 手势识别 : HUI手势识别器?
	变量 按下捕获 : 组件基类?
	// 按下时焦点快照: 点非输入区收键盘守卫用 (抬起
	// 时焦点已转移则不收, 见核心点非输入区收键盘)。
	变量 按下焦点组件 : 组件基类?
	变量 按下横 : 小数 = 0.0
	变量 按下纵 : 小数 = 0.0
	变量 上次横 : 小数 = 0.0
	变量 上次纵 : 小数 = 0.0
	变量 抑制激活 : 逻辑型 = 假
	变量 已转移滚动 : 逻辑型 = 假
	变量 长按代次 : 整数 = 0
	变量 上次点按组件 : 组件基类?
	// 工具提示 (阶段 E): 长按仲裁显示于组件上方,
	// 计时种类 4 到时自动隐藏 (2000ms)。
	变量 工具提示文本 : 文本 = [[]]
	变量 工具提示横 : 小数 = 0.0
	变量 工具提示纵 : 小数 = 0.0
	变量 工具提示代次 : 整数 = 0
	// 浮层栈 (B4): 上限 8, 显示浮层压栈、关闭浮层弹顶、
	// 关闭指定浮层按身份移除、取浮层返回栈顶。绘制/触摸/
	// 按键/语义只认栈顶, 下层浮层不命中不绘制 (关闭上层
	// 后重绘露出)。焦点恢复栈与浮层栈平行: 模态浮层压栈
	// 时保存当时焦点, 弹出后恢复 (仍可用才恢复)。
	变量 浮层栈 : 组件基类[8]
	变量 浮层栈数 : 整数 = 0
	变量 焦点恢复栈 : 组件基类[8]
	// Tab 焦点遍历 scratch (递归收集可聚焦组件)。
	// B7 动态扩容 (旧定长 64, >64 可聚焦组件 Tab
	// 循环漏项)。
	变量 焦点收集表 : 组件基类[]
	变量 焦点收集数 : 整数 = 0
	// 刷新请求计数 (B7 多窗口路由探针/判定证据)。
	变量 刷新请求数 : 整数 = 0
	// inspect 帧分账（本帧布局/绘制微秒累计）。
	变量 本帧布局微秒 : 整数 = 0
	变量 本帧绘制微秒 : 整数 = 0
	// 窗口注册链表下一指针 (组件基类.登记窗口 维护)。
	变量 下一登记窗口 : HUI窗口?
	// 浮层底帧快照代次（原生载体）：快照与当前全绘/
	// 滚动/子滚动代次全等时，浮层打开/内脏/关闭只
	// 恢复快照+绘浮层（或直接呈现），免整帧重绘。
	变量 底图全绘代次 : 整数 = -1
	变量 底图滚动代次 : 整数 = -1
	变量 底图子滚动代次 : 整数 = -1
	变量 上帧滚动代次 : 整数 = -1
	变量 上帧全绘代次 : 整数 = -1
	变量 上帧子滚动代次 : 整数 = -1
	变量 浮层帧已绘 : 逻辑型 = 假
	变量 内容宽dp缓存 : 小数 = 0.0
	变量 内容高dp缓存 : 小数 = 0.0
	变量 宿主已安装 : 逻辑型 = 假
	变量 光栅 : HUI光栅画布?
	变量 表面宽 : 整数 = 0
	变量 表面高 : 整数 = 0
	变量 内容左 : 整数 = 0
	变量 内容上 : 整数 = 0
	变量 内容右 : 整数 = 0
	变量 内容下 : 整数 = 0
	变量 表面有效 : 逻辑型 = 假
	变量 原生密度 : 小数 = 1.0
	// 光标闪烁（B2）：相位全局一份（同时只有一个
	// 焦点输入框），延迟回调翻转+重绘，不逐帧。
	@静态
	变量 光标闪烁可见 : 逻辑型 = 真
	变量 闪烁代次 : 整数 = 0
	// 键盘避让（B2）：焦点切到输入框或内容高收缩
	// （键盘弹出）后排布完把焦点滚入视口；其余排布
	// 不干预用户滚动。
	变量 焦点待滚入 : 逻辑型 = 假
	变量 上次内容高 : 小数 = 0.0
	// 原生帧内容高 (含键盘扣减): 变化时全绘代次
	// 递增, 保留帧/底图/滚动帧路由不得跨高度复用
	// 旧像素 (底栏移位残影)。
	变量 上帧内容高dp : 小数 = -1.0
	// 无障碍同步 (B8): 语义帧过滤视图的组件/节点表
	// (索引与 Java 共享表对齐), 版本不变整段跳过
	// (device82: 每帧发内容变化事件致 dump 等不到
	// idle 读旧 XML)。静态窗口供 provider 动作分发。
	变量 无障碍组件表 : 组件基类[]
	变量 无障碍节点表 : HUI语义节点[]
	变量 无障碍数量 : 整数 = 0
	变量 上次无障碍版本 : 整数 = -1
	变量 上次无障碍高dp : 小数 = -1.0
	// 无障碍门控键快照 (perf, 见 HUI无障碍门控)。
	变量 无障碍键内容 : 整数 = -1
	变量 无障碍键滚动 : 整数 = -1
	变量 无障碍键子滚动 : 整数 = -1
	变量 无障碍键浮层 : 整数 = -1
	变量 无障碍键布局 : 整数 = -1
	变量 无障碍键宽 : 小数 = -1.0
	变量 无障碍键高 : 小数 = -1.0
	变量 无障碍键密度 : 小数 = -1.0
	变量 无障碍键偏移左 : 整数 = -1
	变量 无障碍键偏移上 : 整数 = -1
	变量 无障碍键焦点 : 组件基类?
	变量 无障碍键提示数 : 整数 = -1
	变量 无障碍键动画中 : 逻辑型 = 假
	变量 上次无障碍同步毫秒 : 整数 = 0
	变量 无障碍计时已排 : 逻辑型 = 假
	变量 无障碍跳过数 : 整数 = 0
	变量 无障碍延后数 : 整数 = 0
	@静态
	变量 无障碍窗口 : HUI窗口?

	// 设置根布局：编译器展开 @组件配置 根布局=真 的 HUI 字段
	// 时调用（在用户 创建完毕 之前），也可手动调用换根。
	// 首次调用分载体安装后端并登记静态刷新钩子。
	方法 设置根布局(根 : 组件基类)
		主题.确保令牌()
		浮层栈数 = 0
		组件基类.浮层根组件 = 空
		根组件 = 根
		组件基类.根组件登记 = 根
		底图全绘代次 = -1
		浮层帧已绘 = 假
		组件基类.全绘代次 = 组件基类.全绘代次 + 1
		组件基类.登记窗口(本对象)
		变量 代理 : HUI焦点代理 = 创建 HUI焦点代理
		代理.所属窗口 = 本对象
		组件基类.焦点代理 = 代理
		如果 宿主已安装 == 假 则
			如果 原生表面是否启用() 则
				光栅 = 创建 HUI光栅画布
				宿主已安装 = 真
				原生表面登记()
				HUI原生输入法宿主.预安装()
				主题.设置系统深色(原生表面深色())
				主题.设置字体缩放千分(HUI原生输入法宿主.取字体缩放千分())
			否则
				变量 宿主 : HUI安卓宿主 = 创建 HUI安卓宿主
				宿主已安装 = 真
				宿主.安装(本对象)
			结束 如果
		结束 如果
		请求刷新显示()
		HUI窗口就绪钩子.通知(本对象)
	结束 方法

	方法 取根布局() : 组件基类
		返回 根组件
	结束 方法

	// 多窗口次窗登记 (B7): 只登记根+注册表, 不装宿主
	// 后端 (单 Activity 载体宿主仍归主窗), 次窗刷新
	// 请求经主窗宿主呈现。调用方自行请求刷新。
	方法 登记根布局(根 : 组件基类)
		根组件 = 根
		组件基类.登记窗口(本对象)
	结束 方法

	方法 设置焦点(组件 : 组件基类)
		变量 触摸获焦 : 逻辑型 = 触摸获焦待定
		触摸获焦待定 = 假
		如果 焦点组件 == 组件 则
			如果 组件 != 空 则
				组件.设置焦点环可见(触摸获焦 == 假)
			结束 如果
			// 同组件再点：键盘被收起/首显失败后须能重弹，
			// 旧实现直接返回、再点无反应（device29 kb2）。
			闪烁代次 = 闪烁代次 + 1
			HUI窗口.光标闪烁可见 = 真
			焦点待滚入 = 组件 != 空 且 组件.需要输入法()
			如果 焦点待滚入 则
				排闪烁()
			结束 如果
			如果 组件 != 空 则
				如果 组件.需要输入法() 则
					如果 原生表面是否启用() 则
						HUI原生输入法宿主.同步编辑器(组件.取编辑文本(), 组件.取编辑光标())
					否则
						HUI安卓宿主.同步编辑器(组件.取编辑文本(), 组件.取编辑光标())
					结束 如果
				结束 如果
				如果 原生表面是否启用() 则
					HUI原生输入法宿主.显示输入法(组件.需要输入法())
				否则
					HUI安卓宿主.显示输入法(组件.需要输入法())
				结束 如果
			结束 如果
			返回()
		结束 如果
		如果 焦点组件 != 空 则
			焦点组件.结束组字()
			焦点组件.失去焦点()
		结束 如果
		焦点组件 = 组件
		如果 焦点组件 != 空 则
			焦点组件.获得焦点()
			焦点组件.设置焦点环可见(触摸获焦 == 假)
		结束 如果
		变量 需要输入 : 逻辑型 = 焦点组件 != 空 且 焦点组件.需要输入法()
		如果 需要输入 则
			如果 原生表面是否启用() 则
				HUI原生输入法宿主.同步编辑器(焦点组件.取编辑文本(), 焦点组件.取编辑光标())
			否则
				HUI安卓宿主.同步编辑器(焦点组件.取编辑文本(), 焦点组件.取编辑光标())
			结束 如果
		结束 如果
		如果 原生表面是否启用() 则
			HUI原生输入法宿主.显示输入法(需要输入)
		否则
			HUI安卓宿主.显示输入法(需要输入)
		结束 如果
		// 光标闪烁链：焦点为输入组件才排节拍，
		// 切走递增代次停链。焦点待滚入供键盘避让。
		闪烁代次 = 闪烁代次 + 1
		HUI窗口.光标闪烁可见 = 真
		焦点待滚入 = 需要输入
		如果 需要输入 则
			排闪烁()
		结束 如果
		请求刷新显示()
	结束 方法

	方法 排闪烁()
		如果 原生表面是否启用() 则
			HUI原生输入法宿主.延迟闪烁(闪烁代次, 530)
		否则
			HUI安卓宿主.延迟闪烁(闪烁代次, 530)
		结束 如果
	结束 方法

	@静态
	方法 静态闪烁到时(代次 : 整数)
		变量 窗口 : HUI窗口 = 组件基类.当前窗口
		如果 窗口 == 空 或 代次 != 窗口.闪烁代次 则
			返回()
		结束 如果
		变量 焦点 : 组件基类? = 窗口.焦点组件
		如果 焦点 == 空 或 焦点.需要输入法() == 假 则
			返回()
		结束 如果
		HUI窗口.光标闪烁可见 = HUI窗口.光标闪烁可见 == 假
		窗口.排闪烁()
		窗口.请求刷新显示()
	结束 方法

	// 长按选词转发（B2）：@code 回调只认窗口，
	// 直接 #mem 回指输入框与宿主成环、编译器内部
	// 错误（vptr），经窗口 .t 层转发。
	@静态
	方法 静态长按到时(代次 : 整数)
		输入框.静态长按到时(代次)
	结束 方法

	// 计时排程 (B4/B5): 种类 1 提示框 / 2 提示条 /
	// 3 手势长按 / 4 工具提示隐藏 (阶段 E) /
	// 5 滚动条淡出唤醒,
	// 双宿主 postDelayed 照闪烁先例; 代次由呈现层全局
	// 计数分配, 旧计时到时核对代次不误关新条。
	方法 排呈现计时(种类 : 整数, 代次 : 整数, 毫秒 : 整数)
		如果 毫秒 <= 0 则
			返回()
		结束 如果
		如果 原生表面是否启用() 则
			HUI原生输入法宿主.预安装()
			HUI原生输入法宿主.延迟呈现(种类, 代次, 毫秒)
		否则
			HUI安卓宿主.延迟呈现(种类, 代次, 毫秒)
		结束 如果
	结束 方法

	@静态
	方法 静态呈现到时(种类 : 整数, 代次 : 整数)
		如果 种类 == 1 则
			HUI提示.到时(代次)
		否则 种类 == 2
			提示条.静态到时(代次)
		否则 种类 == 5
			// 滚动条淡出唤醒: 到时刷一帧起淡出,
			// 旧代次多刷一帧无害 (绘制按时钟重算)。
			组件基类.请求刷新()
		否则 种类 == 6
			// 无障碍延后同步尾随帧 (perf 门控)。
			变量 同步窗口 : HUI窗口 = 组件基类.当前窗口
			如果 同步窗口 != 空 则
				同步窗口.无障碍计时已排 = 假
			结束 如果
			组件基类.请求刷新()
		否则 种类 == 4
			变量 提示窗口 : HUI窗口 = 组件基类.当前窗口
			如果 提示窗口 != 空 则
				提示窗口.工具提示到时(代次)
			结束 如果
		否则
			变量 窗口 : HUI窗口 = 组件基类.当前窗口
			如果 窗口 != 空 则
				窗口.手势长按到时(代次)
			结束 如果
		结束 如果
	结束 方法

	// 工具提示显示/隐藏 (阶段 E): 锚点为组件上边中心,
	// 绘制在浮层层 (绘制浮层), 2000ms 自动隐藏。
	方法 显示工具提示(文本内容 : 文本, 横 : 小数, 纵 : 小数)
		工具提示文本 = 文本内容
		工具提示横 = 横
		工具提示纵 = 纵
		工具提示代次 = 工具提示代次 + 1
		排呈现计时(4, 工具提示代次, 2000)
		请求刷新显示()
	结束 方法
	方法 工具提示到时(代次 : 整数)
		如果 代次 != 工具提示代次 则
			返回()
		结束 如果
		工具提示文本 = [[]]
		请求刷新显示()
	结束 方法
	方法 绘制工具提示(画布 : HUI画布, 宽 : 小数, 高 : 小数)
		如果 HUI文本.是否为空(工具提示文本) 则
			返回()
		结束 如果
		变量 字号 : 小数 = 主题.标签字号
		变量 文本宽 : 小数 = HUI绘制工具.测量文本宽度(工具提示文本, 字号, 假)
		变量 框宽 : 小数 = 文本宽 + 24.0
		变量 框高 : 小数 = 36.0
		变量 框左 : 小数 = 工具提示横 - 框宽 / 2.0
		如果 框左 < 8.0 则
			框左 = 8.0
		结束 如果
		如果 框左 + 框宽 > 宽 - 8.0 则
			框左 = 宽 - 8.0 - 框宽
		结束 如果
		变量 框上 : 小数 = 工具提示纵 - 框高 - 8.0
		如果 框上 < 8.0 则
			框上 = 工具提示纵 + 48.0
		结束 如果
		// 工具提示玻璃面 (上游 blur_chrome+浮层底):
		// HUI 家族毛玻璃, MD 反色不透明。
		主题.绘制玻璃面(画布, 框左, 框上, 框宽, 框高, 主题.圆角小, 主题.玻璃模糊栏, 主题.浮层背景色, 主题.反色表面色, 主题.强分隔线色)
		变量 文字色 : 整数 = 主题.反色上文字
		如果 主题.生效家族 >= 2 则
			文字色 = 主题.表面上文字
		结束 如果
		变量 笔 : HUI画笔 = HUI绘制工具.配置画笔(文字色, 字号, 假)
		画布.画文字(框左 + 12.0, 框上 + (框高 - HUI绘制工具.测量文本高度(字号, 假)) / 2.0, 工具提示文本, 笔)
	结束 方法

	// IME inset 稳定值应用后刷新 (device81): 原生
	// IME View 监听经此触发 vsync 帧, 帧内读键盘高
	// 扣内容高。安卓窗口侧直接 invalidate 宿主。
	@静态
	方法 静态键盘避让刷新()
		组件基类.刷新全部窗口()
	结束 方法

	方法 取焦点组件() : 组件基类
		返回 焦点组件
	结束 方法

	// 显示/关闭不递增全绘代次：根像素未变，原生载体
	// 走底帧快照只绘浮层/恢复呈现（对话框打开整帧
	// 重绘+全屏遮罩混合是显示卡顿主因）。根真变化由
	// 根树标脏递增全绘代次，帧路由自动回全量帧。浮层
	// 代次每次压栈/弹出递增照旧 (底帧快照代次逻辑不
	// 回归: 快照只存根像素, 栈顶变化只重绘栈顶)。
	方法 显示浮层(浮层 : 组件基类)
		如果 浮层 == 空 则
			返回()
		结束 如果
		// 已在栈内再显示: 移到栈顶 (不重复压栈)。
		变量 已有 : 整数 = 浮层索引(浮层)
		如果 已有 >= 0 则
			移除浮层槽(已有)
		结束 如果
		如果 浮层栈数 >= 8 则
			返回()
		结束 如果
		变量 模态 : 逻辑型 = 浮层.是否模态浮层()
		如果 模态 则
			浮层.可聚焦 = 真
			焦点恢复栈[浮层栈数] = 焦点组件
		否则
			焦点恢复栈[浮层栈数] = 空
		结束 如果
		浮层栈[浮层栈数] = 浮层
		浮层栈数 = 浮层栈数 + 1
		组件基类.浮层根组件 = 浮层
		组件基类.浮层代次 = 组件基类.浮层代次 + 1
		如果 模态 则
			// 初始焦点: 浮层内首个可聚焦组件 (自定义
			// 内容输入框等), 无则浮层本身不外泄。
			变量 初始 : 组件基类 = 首个可聚焦(浮层)
			如果 初始 == 空 则
				初始 = 浮层
			结束 如果
			设置焦点(初始)
		结束 如果
		浮层.分发开始进入动画()
		请求刷新显示()
	结束 方法

	// 关闭浮层弹栈顶 (旧调用口径); 关闭自身一律走
	// 关闭指定浮层, 不误关压在自己上面的浮层。
	方法 关闭浮层()
		如果 浮层栈数 > 0 则
			关闭指定浮层(浮层栈[浮层栈数 - 1])
		结束 如果
	结束 方法

	// 关闭指定浮层 (阶段 F): 先问退出动画, 进行中
	// 暂缓移除 (浮层仍在栈顶绘制/模态陷阱不回归),
	// 完成经 完成关闭浮层 真正移除+焦点恢复。退出
	// 中重复关闭忽略; 减少动效即时移除。
	方法 关闭指定浮层(浮层 : 组件基类)
		如果 浮层 == 空 或 浮层索引(浮层) < 0 则
			返回()
		结束 如果
		如果 浮层.浮层退出中 则
			返回()
		结束 如果
		如果 浮层.分发开始退出动画() 则
			请求刷新显示()
			返回()
		结束 如果
		完成关闭浮层(浮层)
	结束 方法

	方法 完成关闭浮层(浮层 : 组件基类)
		变量 索引 : 整数 = 浮层索引(浮层)
		如果 索引 < 0 则
			返回()
		结束 如果
		变量 是栈顶 : 逻辑型 = 索引 == 浮层栈数 - 1
		变量 模态 : 逻辑型 = 浮层.是否模态浮层()
		变量 保存焦点 : 组件基类 = 焦点恢复栈[索引]
		移除浮层槽(索引)
		组件基类.浮层根组件 = 取浮层()
		组件基类.浮层代次 = 组件基类.浮层代次 + 1
		如果 是栈顶 且 模态 则
			变量 新顶 : 组件基类 = 取浮层()
			如果 新顶 != 空 且 新顶.是否模态浮层() 则
				变量 初始 : 组件基类 = 首个可聚焦(新顶)
				如果 初始 == 空 则
					初始 = 新顶
				结束 如果
				设置焦点(初始)
			否则 焦点可用(保存焦点) 且 是否在浮层内(保存焦点, 浮层) == 假
				设置焦点(保存焦点)
			否则 焦点组件 != 空 且 是否在浮层内(焦点组件, 浮层)
				设置焦点(空)
			结束 如果
		否则 焦点组件 != 空 且 是否在浮层内(焦点组件, 浮层)
			设置焦点(空)
		结束 如果
		请求刷新显示()
		// 业务回调最后: 事件里可再显示新浮层, 焦点恢复
		// 已完成, 新模态保存的是恢复后的焦点。
		浮层.浮层已关闭()
	结束 方法

	方法 取浮层() : 组件基类
		如果 浮层栈数 <= 0 则
			返回 空
		结束 如果
		返回 浮层栈[浮层栈数 - 1]
	结束 方法

	方法 取浮层数量() : 整数
		返回 浮层栈数
	结束 方法

	// 无障碍同步 (B8/S4): 吃语义帧 (唯一真相源) 写
	// 共享表, 双载体同路——安卓窗口绘制后与原生帧
	// 提交后各调用一次, 偏移为原生内容区左上 px
	// (安卓宿主全屏 View 偏移 0)。过滤: 容器/分割线/
	// 无角色无标签纯结构节点不进树; 模态浮层在栈顶
	// 时根树节点不进树 (无障碍焦点陷阱与 Tab 陷阱
	// 同口径, TalkBack 不得滑到遮罩后根组件), 浮层
	// 与提示框节点保留。节点序按 焦点排序 稳定排序
	// (默认全 0 即树序不变)。
	方法 同步无障碍(密度 : 小数, 宽dp : 小数, 高dp : 小数, 偏移左px : 整数, 偏移上px : 整数)
		如果 根组件 == 空 则
			返回()
		结束 如果
		HUI窗口.无障碍窗口 = 本对象
		// 门控 (perf): 键未变不生成帧; 滚动/动画连续
		// 变化 66ms 内延后并排尾随计时 (种类 6) 补帧
		// 同步, 静止后 bounds 必新鲜。
		变量 动画中 : 逻辑型 = HUI动画时钟.需要帧()
		变量 滚动变化 : 逻辑型 = 无障碍键滚动 != 组件基类.滚动代次 或 无障碍键子滚动 != 组件基类.子滚动代次
		变量 已变化 : 逻辑型 = 无障碍键内容 != 组件基类.内容代次 或 滚动变化
		已变化 = 已变化 或 无障碍键浮层 != 组件基类.浮层代次 或 无障碍键布局 != 组件基类.布局代次
		已变化 = 已变化 或 无障碍键宽 != 宽dp 或 无障碍键高 != 高dp 或 无障碍键密度 != 密度
		已变化 = 已变化 或 无障碍键偏移左 != 偏移左px 或 无障碍键偏移上 != 偏移上px
		已变化 = 已变化 或 无障碍键焦点 != 焦点组件 或 无障碍键提示数 != HUI提示.取数量()
		已变化 = 已变化 或 无障碍键动画中 != 动画中
		变量 现在毫秒 : 整数 = 取当前毫秒()
		变量 判定 : 整数 = HUI无障碍门控.判定(已变化, 滚动变化 或 动画中, 上次无障碍同步毫秒, 现在毫秒)
		如果 判定 == 0 则
			无障碍跳过数 = 无障碍跳过数 + 1
			返回()
		结束 如果
		如果 判定 == 2 则
			无障碍延后数 = 无障碍延后数 + 1
			如果 无障碍计时已排 == 假 则
				无障碍计时已排 = 真
				排呈现计时(6, 1, 70)
			结束 如果
			返回()
		结束 如果
		无障碍键内容 = 组件基类.内容代次
		无障碍键滚动 = 组件基类.滚动代次
		无障碍键子滚动 = 组件基类.子滚动代次
		无障碍键浮层 = 组件基类.浮层代次
		无障碍键布局 = 组件基类.布局代次
		无障碍键宽 = 宽dp
		无障碍键高 = 高dp
		无障碍键密度 = 密度
		无障碍键偏移左 = 偏移左px
		无障碍键偏移上 = 偏移上px
		无障碍键焦点 = 焦点组件
		无障碍键提示数 = HUI提示.取数量()
		无障碍键动画中 = 动画中
		上次无障碍同步毫秒 = 现在毫秒
		变量 帧 : HUI语义帧 = HUI语义桥.生成帧(根组件, 取浮层(), 密度, 宽dp, 高dp, 0, 偏移左px, 偏移上px)
		如果 帧.版本 == 上次无障碍版本 则
			返回()
		结束 如果
		上次无障碍版本 = 帧.版本
		变量 顶 : 组件基类 = 取浮层()
		变量 模态 : 逻辑型 = 顶 != 空 且 顶.是否模态浮层()
		无障碍数量 = 0
		如果 取数组长度(无障碍组件表) < 512 则
			变量 新表 : 组件基类[512]
			无障碍组件表 = 新表
			变量 新节点表 : HUI语义节点[512]
			无障碍节点表 = 新节点表
		结束 如果
		变量 表 : 组件基类[] = 无障碍组件表
		变量 节点表 : HUI语义节点[] = 无障碍节点表
		变量 i : 整数 = 0
		循环(i < 帧.数量 且 无障碍数量 < 512)
			变量 节点 : HUI语义节点 = 帧.取节点(i)
			变量 进树 : 逻辑型 = 真
			如果 节点.角色 == HUI语义.容器 或 节点.角色 == HUI语义.分割线 则
				进树 = HUI文本.是否为空(节点.标签) == 假
			结束 如果
			如果 节点.角色 == HUI语义.无 且 HUI文本.是否为空(节点.标签) 则
				进树 = 假
			结束 如果
			如果 模态 且 HUI绘制工具.文本相同(HUI文本.截取(节点.结构路径, 0, 1), [[0]]) 则
				进树 = 假
			结束 如果
			如果 进树 则
				表[无障碍数量] = 节点.组件
				节点表[无障碍数量] = 节点
				无障碍数量 = 无障碍数量 + 1
			结束 如果
			i = i + 1
		结束 循环
		// 焦点排序稳定插入排序 (合成子项同组件同键,
		// 保持条目序)。
		变量 a : 整数 = 1
		循环(a < 无障碍数量)
			变量 b : 整数 = a
			循环(b > 0 且 表[b].焦点排序 < 表[b - 1].焦点排序)
				变量 临时组件 : 组件基类 = 表[b]
				表[b] = 表[b - 1]
				表[b - 1] = 临时组件
				变量 临时节点 : HUI语义节点 = 节点表[b]
				节点表[b] = 节点表[b - 1]
				节点表[b - 1] = 临时节点
				b = b - 1
			结束 循环
			a = a + 1
		结束 循环
		变量 焦点索引 : 整数 = -1
		变量 j : 整数 = 0
		循环(j < 无障碍数量)
			变量 节点 : HUI语义节点 = 节点表[j]
			HUI无障碍表.设置节点(j, 节点.标签, 节点.值, 节点.角色, 节点.状态, 节点.动作掩码, 偏移左px + ((节点.左 * 密度) : 整数), 偏移上px + ((节点.上 * 密度) : 整数), 偏移左px + (((节点.左 + 节点.宽) * 密度) : 整数), 偏移上px + (((节点.上 + 节点.高) * 密度) : 整数), 节点.提示, 节点.选区起, 节点.选区止, 偏移左px + ((节点.可见左 * 密度) : 整数), 偏移上px + ((节点.可见上 * 密度) : 整数), 偏移左px + ((节点.可见右 * 密度) : 整数), 偏移上px + ((节点.可见下 * 密度) : 整数))
			如果 焦点索引 < 0 且 节点.子项索引 < 0 且 表[j] == 焦点组件 则
				焦点索引 = j
			结束 如果
			j = j + 1
		结束 循环
		如果 原生表面是否启用() 则
			HUI无障碍表.发布(1, 无障碍数量, 焦点索引)
		否则
			HUI无障碍表.发布(0, 无障碍数量, 焦点索引)
		结束 如果
		如果 高dp != 上次无障碍高dp 则
			上次无障碍高dp = 高dp
			HUI无障碍表.记录语义同步(帧.版本, 无障碍数量, 高dp)
		结束 如果
	结束 方法

	方法 取无障碍节点数() : 整数
		返回 无障碍数量
	结束 方法

	@静态
	方法 静态无障碍动作(索引 : 整数, 动作 : 整数, 参数 : 文本)
		变量 窗口 : HUI窗口 = HUI窗口.无障碍窗口
		如果 窗口 == 空 则
			窗口 = 组件基类.当前窗口
		结束 如果
		如果 窗口 != 空 则
			窗口.无障碍动作(索引, 动作, 参数)
		结束 如果
	结束 方法

	// 无障碍动作直发组件 (合成子项带条目索引参数);
	// 清除无障碍焦点只清同组件输入焦点; 组件未处理
	// 且为激活时回退 bounds 中心合成触摸。
	方法 无障碍动作(索引 : 整数, 动作 : 整数, 参数 : 文本)
		如果 索引 < 0 或 索引 >= 无障碍数量 则
			返回()
		结束 如果
		变量 表 : 组件基类[] = 无障碍组件表
		变量 节点表 : HUI语义节点[] = 无障碍节点表
		变量 组件 : 组件基类 = 表[索引]
		变量 节点 : HUI语义节点 = 节点表[索引]
		如果 动作 == HUI语义动作.焦点 且 HUI绘制工具.文本相同(参数, [[clear]]) 则
			如果 焦点组件 == 组件 则
				设置焦点(空)
			结束 如果
			返回()
		结束 如果
		变量 实际参数 : 文本 = 参数
		如果 节点.子项索引 >= 0 则
			实际参数 = 节点.动作参数
		结束 如果
		如果 组件.处理语义动作(动作, 实际参数) 则
			请求刷新显示()
			返回()
		结束 如果
		// 长按基类回退 (S2): 子类覆写多只认自身动作,
		// 启用长按直发处理长按, 工具提示同基类语义。
		如果 动作 == HUI语义动作.长按 且 组件.启用长按 则
			组件.处理长按()
			请求刷新显示()
			返回()
		结束 如果
		如果 动作 == HUI语义动作.长按 且 HUI文本.是否为空(组件.工具提示) == 假 则
			显示工具提示(组件.工具提示, 节点.左 + 节点.宽 / 2.0, 节点.上)
			返回()
		结束 如果
		如果 动作 == HUI语义动作.激活 则
			变量 中横 : 小数 = 节点.左 + 节点.宽 / 2.0
			变量 中纵 : 小数 = 节点.上 + 节点.高 / 2.0
			处理触摸坐标(HUI触摸.按下, 中横, 中纵)
			处理触摸坐标(HUI触摸.抬起, 中横, 中纵)
		结束 如果
	结束 方法

	// 可聚焦顺序标签 (B8 探针/判定证据): Tab 遍历序
	// (同父 焦点排序 稳定序, 模态时只浮层内) 的
	// 语义标签竖线拼接。
	方法 取可聚焦顺序标签() : 文本
		变量 顶 : 组件基类 = 取浮层()
		焦点收集数 = 0
		如果 顶 != 空 且 顶.是否模态浮层() 则
			收集可聚焦(顶)
		否则 根组件 != 空
			收集可聚焦(根组件)
		结束 如果
		变量 结果 : 文本 = [[]]
		变量 表 : 组件基类[] = 焦点收集表
		变量 i : 整数 = 0
		循环(i < 焦点收集数)
			如果 i > 0 则
				结果 = 结果 + [[|]]
			结束 如果
			结果 = 结果 + 表[i].取语义标签()
			i = i + 1
		结束 循环
		返回 结果
	结束 方法

	方法 浮层索引(浮层 : 组件基类) : 整数
		变量 i : 整数 = 0
		循环(i < 浮层栈数)
			如果 浮层栈[i] == 浮层 则
				返回 i
			结束 如果
			i = i + 1
		结束 循环
		返回 -1
	结束 方法

	方法 移除浮层槽(索引 : 整数)
		变量 i : 整数 = 索引
		循环(i < 浮层栈数 - 1)
			浮层栈[i] = 浮层栈[i + 1]
			焦点恢复栈[i] = 焦点恢复栈[i + 1]
			i = i + 1
		结束 循环
		浮层栈数 = 浮层栈数 - 1
		浮层栈[浮层栈数] = 空
		焦点恢复栈[浮层栈数] = 空
	结束 方法

	// 组件是否在浮层子树内 (含浮层本身, 沿父链)。
	方法 是否在浮层内(组件 : 组件基类, 浮层 : 组件基类) : 逻辑型
		变量 当前 : 组件基类 = 组件
		循环(当前 != 空)
			如果 当前 == 浮层 则
				返回 真
			结束 如果
			当前 = 当前.父组件
		结束 循环
		返回 假
	结束 方法

	// 焦点恢复目标仍可用: 可聚焦/可用且自身与祖先可见。
	方法 焦点可用(组件 : 组件基类) : 逻辑型
		如果 组件 == 空 或 组件.可聚焦 == 假 或 组件.可用 == 假 则
			返回 假
		结束 如果
		变量 当前 : 组件基类 = 组件
		循环(当前 != 空)
			如果 当前.可见 == 假 则
				返回 假
			结束 如果
			当前 = 当前.父组件
		结束 循环
		返回 真
	结束 方法

	// 递归收集子树内可聚焦组件 (先序, 可见/可用门控,
	// 不含根自身; 模态陷阱与初始焦点共用)。
	方法 收集可聚焦(组件 : 组件基类)
		// 同父兄弟按 焦点排序 稳定序遍历 (B8, 默认
		// 全 0 即树序); 递归仍先序, 子树跟随父项。
		变量 子数 : 整数 = 组件.取子组件数量()
		变量 序 : 整数[子数]
		变量 k : 整数 = 0
		循环(k < 子数)
			序[k] = k
			k = k + 1
		结束 循环
		变量 a : 整数 = 1
		循环(a < 子数)
			变量 b : 整数 = a
			循环(b > 0 且 组件.取子组件(序[b]) != 空 且 组件.取子组件(序[b - 1]) != 空 且 组件.取子组件(序[b]).焦点排序 < 组件.取子组件(序[b - 1]).焦点排序)
				变量 临时 : 整数 = 序[b]
				序[b] = 序[b - 1]
				序[b - 1] = 临时
				b = b - 1
			结束 循环
			a = a + 1
		结束 循环
		变量 i : 整数 = 0
		循环(i < 子数)
			变量 子 : 组件基类 = 组件.取子组件(序[i])
			如果 子 != 空 且 子.可见 且 子.可用 则
				// device87: 浮层自定义内容未测量/绘制过,
				// 可聚焦懒初始化未补, 初始焦点落浮层本身。
				子.确保初始化()
				如果 子.可聚焦 则
					如果 焦点收集表 == 空 或 焦点收集数 >= 取数组长度(焦点收集表) 则
						变量 新容量 : 整数 = 64
						如果 焦点收集表 != 空 则
							新容量 = 取数组长度(焦点收集表) * 2
						结束 如果
						变量 新表 : 组件基类[新容量]
						变量 旧表 : 组件基类[] = 焦点收集表
						变量 k : 整数 = 0
						循环(k < 焦点收集数)
							新表[k] = 旧表[k]
							k = k + 1
						结束 循环
						焦点收集表 = 新表
					结束 如果
					变量 表 : 组件基类[] = 焦点收集表
					表[焦点收集数] = 子
					焦点收集数 = 焦点收集数 + 1
				结束 如果
				收集可聚焦(子)
			结束 如果
			i = i + 1
		结束 循环
	结束 方法

	方法 首个可聚焦(浮层 : 组件基类) : 组件基类
		焦点收集数 = 0
		收集可聚焦(浮层)
		如果 焦点收集数 > 0 则
			变量 表 : 组件基类[] = 焦点收集表
			返回 表[0]
		结束 如果
		返回 空
	结束 方法

	// Tab 焦点循环: 模态栈顶时只在浮层内循环 (陷阱,
	// 无可聚焦子组件焦点留在浮层本身); 否则在根树内
	// 循环。Shift+Tab 无修饰键通道 (宿主按键只传键码/
	// 码点, 原生同), 登记偏差, 只支持 Tab 正向。
	方法 循环焦点() : 逻辑型
		变量 顶 : 组件基类 = 取浮层()
		如果 顶 != 空 且 顶.是否模态浮层() 则
			焦点收集数 = 0
			收集可聚焦(顶)
			如果 焦点收集数 <= 0 则
				如果 焦点组件 != 顶 则
					设置焦点(顶)
				结束 如果
				返回 真
			结束 如果
		否则
			如果 根组件 == 空 则
				返回 假
			结束 如果
			焦点收集数 = 0
			收集可聚焦(根组件)
			如果 焦点收集数 <= 0 则
				返回 假
			结束 如果
		结束 如果
		变量 当前索引 : 整数 = -1
		变量 表 : 组件基类[] = 焦点收集表
		变量 i : 整数 = 0
		循环(i < 焦点收集数)
			如果 表[i] == 焦点组件 则
				当前索引 = i
			结束 如果
			i = i + 1
		结束 循环
		变量 下一 : 整数 = 当前索引 + 1
		如果 下一 >= 焦点收集数 则
			下一 = 0
		结束 如果
		设置焦点(表[下一])
		返回 真
	结束 方法

	// 按键路由 (B4): 返回键关栈顶 (对话框触发取消、
	// 菜单/弹出层/抽屉触发关闭, 经 处理浮层返回; 其余
	// 只弹栈不触发业务事件); Tab 焦点循环 (模态陷阱);
	// 其余先栈顶浮层 (选项浮层方向键/菜单键盘/对话框
	// 回车确认 ESC 取消), 再焦点组件 (浮层内输入框等,
	// 对话框回车在输入聚焦时让行, 见对话框 处理按键)。
	方法 处理按键坐标(键码 : 整数, 码点 : 整数) : 逻辑型
		组件基类.标记活动窗口(本对象)
		如果 焦点组件 != 空 则
			焦点组件.设置焦点环可见(真)
		结束 如果
		变量 顶 : 组件基类 = 取浮层()
		如果 键码 == 4 且 顶 != 空 则
			如果 顶.处理浮层返回() == 假 则
				关闭指定浮层(顶)
			结束 如果
			请求刷新显示()
			返回 真
		结束 如果
		如果 键码 == 61 则
			如果 循环焦点() 则
				请求刷新显示()
				返回 真
			结束 如果
		结束 如果
		如果 顶 != 空 且 顶.处理按键(键码, 码点) 则
			请求刷新显示()
			返回 真
		结束 如果
		如果 焦点组件 != 空 且 焦点组件 != 顶 且 焦点组件.处理按键(键码, 码点) 则
			请求刷新显示()
			返回 真
		结束 如果
		返回 假
	结束 方法

	方法 处理输入文本(文本内容 : 文本, 是否组字 : 逻辑型)
		如果 焦点组件 != 空 则
			焦点组件.处理输入文本(文本内容, 是否组字)
		结束 如果
		请求刷新显示()
	结束 方法

	方法 处理结束组字()
		如果 焦点组件 != 空 则
			焦点组件.结束组字()
		结束 如果
		请求刷新显示()
	结束 方法

	变量 原生帧待绘 : 逻辑型 = 假
	// 原生刷新合并到 vsync 帧回调（AChoreographer）：
	// 旧路每次触摸/属性变化同步整帧重绘，输入排在旧帧
	// 后面，真机滚动严重卡顿（2026-12-21 用户视频）。
	方法 请求刷新显示()
		刷新请求数 = 刷新请求数 + 1
		如果 原生表面是否启用() 则
			原生帧待绘 = 真
			原生请求帧()
		否则
			HUI安卓宿主.刷新当前()
		结束 如果
	结束 方法

	方法 原生帧()
		如果 原生帧待绘 == 假 则
			返回()
		结束 如果
		原生帧待绘 = 假
		变量 间隔 : 整数 = 原生帧间隔()
		如果 间隔 < 4 则
			间隔 = 4
		结束 如果
		如果 间隔 > 50 则
			间隔 = 50
		结束 如果
		组件基类.帧间隔毫秒 = 间隔
		HUI动画时钟.帧推进(间隔 * 1.0)
		绘制原生帧()
		如果 HUI动画时钟.需要帧() 则
			请求刷新显示()
		结束 如果
	结束 方法

	方法 是否原生载体() : 逻辑型
		返回 原生表面是否启用()
	结束 方法

	方法 取密度() : 小数
		如果 原生表面是否启用() 则
			返回 原生表面密度()
		结束 如果
		返回 像素操作.DP到PX(100) / 100.0
	结束 方法

	// 双载体共享：整树测量+排布+绘制（背景填充由调用方
	// 按表面形态先做）。宽/高为内容区 dp。
	方法 绘制根布局(画布 : HUI画布, 宽 : 小数, 高 : 小数)
		绘制根主体(画布, 宽, 高)
		绘制浮层(画布, 宽, 高)
	结束 方法

	方法 绘制根主体(画布 : HUI画布, 宽 : 小数, 高 : 小数)
		HUI安卓宿主.标记时刻(0)
		排布根主体(宽, 高)
		本帧布局微秒 = 本帧布局微秒 + HUI安卓宿主.取耗时微秒(0)
		HUI安卓宿主.标记时刻(1)
		绘制已排布根(画布)
		本帧绘制微秒 = 本帧绘制微秒 + HUI安卓宿主.取耗时微秒(1)
	结束 方法

	// 键盘避让判定日志（B2 复判）：device80 虚拟屏无
	// 键盘像素、聚焦后 dump 不可用，避让是否发生无
	// 直证。排布后打一行旧高/新高/焦点上下/已滚动，
	// 双载体同口径（同 fontScale/density 日志先例）。
	// 必须静态纯 @code（混合段静默占位教训）。
	@静态
	方法 记录键盘避让(旧高 : 小数, 新高 : 小数, 焦点上 : 小数, 焦点下 : 小数, 已滚动 : 逻辑型)
		@code
		android.util.Log.i("HUI", "hui kb avoid oldH=" + #旧高
			+ " newH=" + #新高 + " focusTop=" + #焦点上
			+ " focusBottom=" + #焦点下
			+ " scrolled=" + #已滚动);
		@end
	结束 方法

	// 测量+排布与绘制分离: 原生帧先排布 (惯性步进在
	// 排布期标滚动脏), 再按代次选帧路由, 最后只绘制。
	方法 排布根主体(宽 : 小数, 高 : 小数)
		如果 根组件 == 空 则
			返回()
		结束 如果
		内容宽dp缓存 = 宽
		内容高dp缓存 = 高
		组件基类.滚动容器数 = 0
		组件基类.滚动容器登记 = 空
		变量 已进入主题1 : 逻辑型 = 主题.进入子树(根组件)
		根组件.测量(宽, 高)
		主题.退出子树(根组件, 已进入主题1)
		根组件.排布(0.0, 0.0, 宽, 高)
		// 键盘避让（B2）：内容高收缩（键盘弹出）或
		// 焦点刚切到输入框时，把焦点沿祖先链滚入各
		// 滚动容器视口，改了偏移重排布一次。
		变量 旧内容高 : 小数 = 上次内容高
		变量 键盘弹出 : 逻辑型 = 上次内容高 > 0.0 且 高 < 上次内容高 - 1.0
		上次内容高 = 高
		如果 (键盘弹出 或 焦点待滚入) 且 焦点组件 != 空 且 焦点组件.需要输入法() 则
			焦点待滚入 = 假
			变量 已滚动 : 逻辑型 = 假
			变量 祖先 : 组件基类 = 焦点组件.父组件
			循环(祖先 != 空)
				如果 祖先.确保子组件可见(焦点组件) 则
					已滚动 = 真
				结束 如果
				祖先 = 祖先.父组件
			结束 循环
			如果 已滚动 则
				变量 已进入主题2 : 逻辑型 = 主题.进入子树(根组件)
				根组件.测量(宽, 高)
				主题.退出子树(根组件, 已进入主题2)
				根组件.排布(0.0, 0.0, 宽, 高)
			结束 如果
			记录键盘避让(旧内容高, 高, 焦点组件.上,
				焦点组件.上 + 焦点组件.实际高度, 已滚动)
		结束 如果
	结束 方法

	方法 绘制已排布根(画布 : HUI画布)
		如果 根组件 == 空 则
			返回()
		结束 如果
		变量 已进入主题3 : 逻辑型 = 主题.进入子树(根组件)
		根组件.绘制呈现(画布)
		主题.退出子树(根组件, 已进入主题3)
	结束 方法

	// 只绘栈顶浮层 (下层不绘制), 提示框被动层绘在
	// 浮层之上 (不被模态遮罩压暗, 照上游 Toast 独立)。
	方法 绘制浮层(画布 : HUI画布, 宽 : 小数, 高 : 小数)
		内容宽dp缓存 = 宽
		内容高dp缓存 = 高
		变量 顶 : 组件基类 = 取浮层()
		如果 顶 != 空 且 顶.可见 则
			HUI安卓宿主.标记时刻(0)
			变量 已进入主题4 : 逻辑型 = 主题.进入子树(顶)
			顶.测量(宽, 高)
			主题.退出子树(顶, 已进入主题4)
			顶.排布(0.0, 0.0, 宽, 高)
			本帧布局微秒 = 本帧布局微秒 + HUI安卓宿主.取耗时微秒(0)
			HUI安卓宿主.标记时刻(1)
			变量 已进入主题5 : 逻辑型 = 主题.进入子树(顶)
			顶.绘制呈现(画布)
			主题.退出子树(顶, 已进入主题5)
			本帧绘制微秒 = 本帧绘制微秒 + HUI安卓宿主.取耗时微秒(1)
		结束 如果
		HUI提示.绘制全部(画布, 宽, 高)
		绘制工具提示(画布, 宽, 高)
	结束 方法

	// 原生帧路由的浮层呈现判定: 栈顶浮层或提示框在场
	// 都走底帧快照+浮层层绘制 (快照只存根像素, 提示框
	// 出现/消失恢复底图重绘, 不留残影)。
	方法 有浮层呈现() : 逻辑型
		返回 取浮层() != 空 或 HUI提示.取数量() > 0 或 HUI文本.是否为空(工具提示文本) == 假
	结束 方法

	// 当前毫秒: 双载体统一 SystemClock uptime。
	// 原生触摸时间是上次触摸事件时刻, 无触摸时冻结
	// (device107b 原生 sleep 步永不到期); 手势按下/
	// 抬起在触摸分发内调用, uptime 与事件时间同钟。
	方法 取当前毫秒() : 整数
		返回 HUI安卓宿主.取当前毫秒()
	结束 方法

	方法 取手势识别器() : HUI手势识别器
		如果 手势识别 == 空 则
			手势识别 = 创建 HUI手势识别器
		结束 如果
		返回 手势识别
	结束 方法

	// 长按计时到时 (种类 3): 代次核对防旧任务, 识别
	// 器判仍按下/未拖动/位移容差内才触发被长按,
	// 触发后抑制抬起激活。
	方法 手势长按到时(代次 : 整数)
		如果 代次 != 长按代次 或 按下捕获 == 空 或 已转移滚动 则
			返回()
		结束 如果
		变量 识别器 : HUI手势识别器 = 取手势识别器()
		如果 识别器.长按到时(识别器.按下时间 + HUI手势.长按毫秒) 则
			抑制激活 = 真
			按下捕获.更新手势坐标(识别器.当前横, 识别器.当前纵, 识别器.位移横(), 识别器.位移纵())
			// 长按仲裁 (阶段 E): 启用长按走组件处理面
			// (事件/选词), 否则有工具提示则弹提示。
			如果 按下捕获.启用长按 则
				按下捕获.处理长按()
			否则 HUI文本.是否为空(按下捕获.工具提示) == 假
				显示工具提示(按下捕获.工具提示, 按下捕获.左 + 按下捕获.实际宽度 / 2.0, 按下捕获.上)
			结束 如果
			请求刷新显示()
		结束 如果
	结束 方法

	// 双载体共享触摸分发 (B5 仲裁): 按下命中捕获,
	// 点按归子组件; 拖动超 8dp 沿父链找可滚动祖先
	// 转移捕获 (子收取消不激活, 启用拖动/独占拖动
	// 子组件胜出), 嵌套滚动内层到界外层接力; 按下
	// 停祖先惯性时本次点按不激活; 长按/连点/拖动
	// 事件经核心识别器。坐标 dp。
	方法 处理触摸坐标(动作 : 整数, 横 : 小数, 纵 : 小数)
		组件基类.标记活动窗口(本对象)
		如果 根组件 == 空 则
			返回()
		结束 如果
		变量 识别器 : HUI手势识别器 = 取手势识别器()
		如果 动作 == HUI触摸.按下 则
			触摸捕获 = 空
			按下捕获 = 空
			按下焦点组件 = 焦点组件
			抑制激活 = 假
			已转移滚动 = 假
			按下横 = 横
			按下纵 = 纵
			上次横 = 横
			上次纵 = 纵
			变量 顶 : 组件基类 = 取浮层()
			如果 顶 != 空 且 顶.可见 则
				触摸捕获 = 顶.命中呈现(横, 纵)
				// 模态栈顶未命中捕获栈顶本身 (外点关闭
				// 由浮层自身处理), 不穿透根布局; 非模态
				// (提示条) 未命中穿透。提示框不命中。
				如果 触摸捕获 == 空 且 顶.是否模态浮层() 则
					触摸捕获 = 顶
				结束 如果
			结束 如果
			如果 触摸捕获 == 空 则
				触摸捕获 = 根组件.命中呈现(横, 纵)
			结束 如果
			按下捕获 = 触摸捕获
			识别器.按下(横, 纵, 取当前毫秒())
			如果 上次点按组件 != 触摸捕获 则
				识别器.清点按序列()
			结束 如果
			如果 触摸捕获 != 空 则
				// 停惯性点按不激活: 先停祖先惯性 (含
				// 自身虚拟列表), 本次抬起不触发。
				变量 停了惯性 : 逻辑型 = 触摸捕获.停止祖先惯性()
				如果 停了惯性 则
					抑制激活 = 真
				结束 如果
				变量 自身可滚动 : 逻辑型 = 触摸捕获.可否滚动方向(0, 1) 或 触摸捕获.可否滚动方向(0, -1) 或 触摸捕获.可否滚动方向(1, 1) 或 触摸捕获.可否滚动方向(1, -1)
				// 抑制且非滚动组件本身: 不下发按下
				// (不移光标/不获焦/不弹键盘), 拖动仍
				// 可仲裁滚动。
				如果 抑制激活 == 假 或 自身可滚动 则
					触摸获焦待定 = 真
					// 先让组件处理按下：组合框据点按区域定
					// 需要输入法 并请求焦点 (device52/53)。
					// 坐标逆呈现变换到布局空间 (阶段 F)。
					触摸捕获.处理触摸(动作, 触摸捕获.变换触摸横(横, 纵), 触摸捕获.变换触摸纵(横, 纵))
					如果 抑制激活 == 假 且 触摸捕获.可聚焦 且 焦点组件 != 触摸捕获 则
						设置焦点(触摸捕获)
					结束 如果
					如果 焦点组件 == 触摸捕获 则
						触摸捕获.设置焦点环可见(假)
					结束 如果
					触摸获焦待定 = 假
				结束 如果
				如果 (触摸捕获.启用长按 或 HUI文本.是否为空(触摸捕获.工具提示) == 假) 且 抑制激活 == 假 则
					长按代次 = 长按代次 + 1
					排呈现计时(3, 长按代次, HUI手势.长按毫秒)
				结束 如果
			结束 如果
		否则 动作 == HUI触摸.移动
			变量 结果 : 整数 = 识别器.移动(横, 纵)
			如果 触摸捕获 != 空 且 按下捕获 != 空 且 (已转移滚动 或 按下捕获.启用拖动 == 假) 则
				变量 横移 : 小数 = 横 - 按下横
				变量 纵移 : 小数 = 纵 - 按下纵
				变量 横绝对 : 小数 = 横移
				变量 纵绝对 : 小数 = 纵移
				如果 横绝对 < 0.0 则
					横绝对 = 0.0 - 横绝对
				结束 如果
				如果 纵绝对 < 0.0 则
					纵绝对 = 0.0 - 纵绝对
				结束 如果
				变量 轴 : 整数 = 0
				变量 主位移 : 小数 = 纵绝对
				如果 横绝对 > 纵绝对 则
					轴 = 1
					主位移 = 横绝对
				结束 如果
				如果 主位移 > HUI手势.滚动仲裁阈值 且 触摸捕获.是否独占拖动(轴) == 假 则
					变量 方向 : 整数 = 1
					如果 轴 == 0 且 纵移 > 0.0 则
						方向 = -1
					结束 如果
					如果 轴 == 1 且 横移 > 0.0 则
						方向 = -1
					结束 如果
					// 当前捕获自身能朝该方向滚动则不转
					// (含嵌套内层未到界); 不能才找祖先
					// 接力 (子组件/内层到界)。
					如果 触摸捕获.可否滚动方向(轴, 方向) == 假 则
						变量 祖先 : 组件基类 = 触摸捕获.寻找可滚动祖先(轴, 方向, 假)
						如果 祖先 != 空 则
							触摸捕获.处理触摸(HUI触摸.取消, 触摸捕获.变换触摸横(横, 纵), 触摸捕获.变换触摸纵(横, 纵))
							触摸捕获 = 祖先
							已转移滚动 = 真
							抑制激活 = 假
							长按代次 = 长按代次 + 1
							识别器.清点按序列()
							// 按下点补发+当前移动, 滚动量
							// 含仲裁阈值内位移不跳变。
							触摸捕获.处理触摸(HUI触摸.按下, 触摸捕获.变换触摸横(按下横, 按下纵), 触摸捕获.变换触摸纵(按下横, 按下纵))
						结束 如果
					结束 如果
				结束 如果
			结束 如果
			如果 触摸捕获 != 空 则
				触摸捕获.处理触摸(动作, 触摸捕获.变换触摸横(横, 纵), 触摸捕获.变换触摸纵(横, 纵))
			结束 如果
			// 拖动事件: 未转移且启用拖动才报。
			如果 已转移滚动 == 假 且 按下捕获 != 空 且 按下捕获.启用拖动 且 结果 != 0 则
				按下捕获.更新手势坐标(横, 纵, 识别器.位移横(), 识别器.位移纵())
				如果 (结果 & HUI手势.结果拖动开始) != 0 则
					按下捕获.触发拖动开始()
				结束 如果
				如果 (结果 & HUI手势.结果拖动改变) != 0 则
					按下捕获.触发拖动改变()
				结束 如果
			结束 如果
			上次横 = 横
			上次纵 = 纵
		否则
			// 抬起/取消
			长按代次 = 长按代次 + 1
			变量 结果 : 整数 = 0
			如果 动作 == HUI触摸.抬起 则
				结果 = 识别器.抬起(横, 纵, 取当前毫秒())
			否则
				结果 = 识别器.取消()
			结束 如果
			如果 触摸捕获 != 空 则
				如果 动作 == HUI触摸.抬起 且 抑制激活 且 已转移滚动 == 假 则
					// 停惯性/长按后抬起不激活。
					触摸捕获.处理触摸(HUI触摸.取消, 触摸捕获.变换触摸横(横, 纵), 触摸捕获.变换触摸纵(横, 纵))
				否则
					触摸捕获.处理触摸(动作, 触摸捕获.变换触摸横(横, 纵), 触摸捕获.变换触摸纵(横, 纵))
				结束 如果
			结束 如果
			// 点非输入区收键盘: 只认点按 (拖动滚动/长按
			// 结果无点按位不收), 命中点击已先处理完
			// 不吞语义; 空命中 (点空白) 同路。守卫在
			// 核心, 焦点已转移/点输入框不收; 按下点位
			// 供祖先守卫分辨点输入框/点容器空白。
			如果 动作 == HUI触摸.抬起 且 抑制激活 == 假 且 已转移滚动 == 假 且 (结果 & HUI手势.结果点按) != 0 则
				组件基类.点非输入区收键盘(本对象, 按下捕获, 按下焦点组件, 焦点组件, 按下横, 按下纵)
			结束 如果
			如果 已转移滚动 == 假 且 按下捕获 != 空 则
				如果 按下捕获.启用拖动 且 (结果 & HUI手势.结果拖动结束) != 0 则
					按下捕获.更新手势坐标(横, 纵, 识别器.位移横(), 识别器.位移纵())
					按下捕获.触发拖动结束()
				结束 如果
				如果 动作 == HUI触摸.抬起 且 抑制激活 == 假 且 (结果 & HUI手势.结果点按) != 0 则
					如果 按下捕获.启用连点 且 (结果 & HUI手势.结果连点) != 0 则
						按下捕获.更新手势坐标(横, 纵, 识别器.位移横(), 识别器.位移纵())
						按下捕获.触发被连点()
					结束 如果
					上次点按组件 = 按下捕获
				否则
					上次点按组件 = 空
				结束 如果
			否则
				上次点按组件 = 空
			结束 如果
			触摸捕获 = 空
			按下捕获 = 空
			按下焦点组件 = 空
			抑制激活 = 假
			已转移滚动 = 假
		结束 如果
		请求刷新显示()
	结束 方法

	// 有效内容区：content rect 未到/无效时按整表面。
	方法 有效内容左() : 整数
		如果 内容右 > 内容左 且 内容下 > 内容上 则
			返回 内容左
		结束 如果
		返回 0
	结束 方法
	方法 有效内容上() : 整数
		变量 上 : 整数 = 0
		如果 内容右 > 内容左 且 内容下 > 内容上 则
			上 = 内容上
		结束 如果
		// 状态栏避让 (阶段 C): edge-to-edge content
		// rect 顶为 0, 取状态偏移大者不双扣。
		变量 状态偏移 : 整数 = HUI原生输入法宿主.取状态栏偏移px()
		如果 状态偏移 > 上 则
			上 = 状态偏移
		结束 如果
		返回 上
	结束 方法
	方法 有效内容右() : 整数
		如果 内容右 > 内容左 且 内容下 > 内容上 则
			返回 内容右
		结束 如果
		返回 表面宽
	结束 方法
	方法 有效内容下() : 整数
		如果 内容右 > 内容左 且 内容下 > 内容上 则
			返回 内容下
		结束 如果
		返回 表面高
	结束 方法

	// 原生表面回调（运行时经 原生表面登记 的方法符号调用）：
	// 宽/高 px，内容矩形 px；宽或高 0 表示表面销毁。
	方法 原生表面变化(宽 : 整数, 高 : 整数, 左 : 整数, 上 : 整数, 右 : 整数, 下 : 整数)
		表面宽 = 宽
		表面高 = 高
		内容左 = 左
		内容上 = 上
		内容右 = 右
		内容下 = 下
		如果 宽 <= 0 或 高 <= 0 则
			表面有效 = 假
			返回()
		结束 如果
		表面有效 = 真
		原生密度 = 原生表面密度()
		如果 原生密度 <= 0.0 则
			原生密度 = 1.0
		结束 如果
		如果 光栅 != 空 则
			光栅.设置表面(宽, 高, 原生密度, 有效内容左(), 有效内容上())
		结束 如果
		绘制原生帧()
	结束 方法

	// 码点输入为运行时 AKeyEvent_getUnicodeChar 结果：
	// 原生载体软键盘上屏文本以按键事件到达（中文候选
	// 上屏同路），有码点优先用码点，无码点按键码映射。
	方法 原生按键(键码 : 整数, 码点输入 : 整数) : 逻辑型
		变量 码点 : 整数 = 码点输入
		如果 码点 > 0 则
			返回 处理按键坐标(键码, 码点)
		结束 如果
		如果 键码 >= 29 且 键码 <= 54 则
			码点 = 97 + 键码 - 29
		否则 键码 >= 7 且 键码 <= 16
			码点 = 48 + 键码 - 7
		否则 键码 == 62
			码点 = 32
		结束 如果
		返回 处理按键坐标(键码, 码点)
	结束 方法

	方法 原生触摸(动作 : 整数, 横 : 小数, 纵 : 小数)
		变量 密度 : 小数 = 原生密度
		如果 密度 <= 0.0 则
			密度 = 1.0
		结束 如果
		处理触摸坐标(动作, (横 - 有效内容左()) / 密度, (纵 - 有效内容上()) / 密度)
	结束 方法

	方法 原生配置变化()
		原生密度 = 原生表面密度()
		如果 原生密度 <= 0.0 则
			原生密度 = 1.0
		结束 如果
		如果 表面有效 且 光栅 != 空 则
			光栅.设置表面(表面宽, 表面高, 原生密度, 有效内容左(), 有效内容上())
		结束 如果
		主题.设置系统深色(原生表面深色())
		主题.设置字体缩放千分(HUI原生输入法宿主.取字体缩放千分())
		HUI原生输入法宿主.记录配置变化(主题.系统深色)
		HUI原生输入法宿主.请求边距刷新()
		组件基类.标记主题变化()
		绘制原生帧()
	结束 方法

	方法 底图代次对齐() : 逻辑型
		返回 光栅 != 空 且 光栅.底图可用() 且 底图全绘代次 == 组件基类.全绘代次 且 底图滚动代次 == 组件基类.滚动代次 且 底图子滚动代次 == 组件基类.子滚动代次
	结束 方法

	方法 记录底图代次()
		底图全绘代次 = 组件基类.全绘代次
		底图滚动代次 = 组件基类.滚动代次
		底图子滚动代次 = 组件基类.子滚动代次
	结束 方法

	方法 绘制原生帧()
		如果 表面有效 == 假 或 光栅 == 空 或 根组件 == 空 则
			返回()
		结束 如果
		变量 密度 : 小数 = 原生密度
		如果 密度 <= 0.0 则
			密度 = 1.0
		结束 如果
		光栅.设置内容偏移(有效内容左(), 有效内容上())
		变量 内容宽dp : 小数 = (有效内容右() - 有效内容左()) / 密度
		// 键盘避让 (device81): 内容高扣 IME inset,
		// 收缩触发排布根主体滚入焦点; 表面像素仍全高
		// 提交, 键盘区由键盘盖住。收起恢复全高。
		变量 内容高dp : 小数 = (有效内容下() - 有效内容上()) / 密度 - HUI原生输入法宿主.取键盘高px() / 密度
		如果 内容高dp < 0.0 则
			内容高dp = 0.0
		结束 如果
		如果 上帧内容高dp >= 0.0 且 (内容高dp > 上帧内容高dp + 0.5 或 内容高dp < 上帧内容高dp - 0.5) 则
			组件基类.全绘代次 = 组件基类.全绘代次 + 1
		结束 如果
		上帧内容高dp = 内容高dp
		本帧布局微秒 = 0
		本帧绘制微秒 = 0
		HUI安卓宿主.标记时刻(0)
		排布根主体(内容宽dp, 内容高dp)
		本帧布局微秒 = HUI安卓宿主.取耗时微秒(0)
		变量 帧路由 : 整数 = 1
		HUI安卓宿主.标记时刻(1)
		变量 区域提交 : 逻辑型 = 假
		变量 区域左px : 整数 = 0
		变量 区域上px : 整数 = 0
		变量 区域右px : 整数 = 0
		变量 区域下px : 整数 = 0
		// 浮层快照帧：根代次未变时打开/内脏恢复底图
		// 只绘浮层，关闭恢复底图直接呈现。遮罩不重复
		// 叠加（每帧从底图起绘），根真变化代次不等
		// 自动回全量帧并刷新快照。根小脏区不做局部
		// 重绘（device62 亲测严重残影，已回退该路）。
		如果 有浮层呈现() 且 底图代次对齐() 则
			帧路由 = 3
			光栅.恢复底图()
			绘制浮层(光栅, 内容宽dp, 内容高dp)
		否则 有浮层呈现() 且 光栅.保留帧可用() 且 上帧滚动代次 == 组件基类.滚动代次 且 光栅.保存底图()
			帧路由 = 3
			记录底图代次()
			绘制浮层(光栅, 内容宽dp, 内容高dp)
		否则 有浮层呈现() == 假 且 浮层帧已绘 且 底图代次对齐() 且 光栅.恢复底图()
			帧路由 = 4
			// 关闭恢复帧：像素即浮层打开前根帧。
		否则 有浮层呈现() == 假 且 光栅.保留帧可用() 且 组件基类.全绘代次 == 上帧全绘代次 且 组件基类.子滚动代次 == 上帧子滚动代次 且 组件基类.滚动代次 != 上帧滚动代次 且 组件基类.滚动容器数 == 1 且 组件基类.滚动容器登记 != 空 且 组件基类.滚动视口宽 > 0.0 且 组件基类.滚动视口高 > 0.0 且 光栅.玻璃与矩形重叠(组件基类.滚动视口左, 组件基类.滚动视口上, 组件基类.滚动视口宽, 组件基类.滚动视口高) == 假
			// 滚动帧: 只裁剪绘制滚动视口 (平移+露出带+
			// 滚动条), 视口外保留像素不动。旧路填充跳过
			// 后整树重绘, alpha/抗锯齿在顶底栏等保留
			// 像素上逐帧叠加致残影; 全绘/子滚动代次变
			// 化一律回下面全量帧。
			// 只绘滚动容器子树: 祖先背景/兄弟组件不重绘,
			// 避免背景填充擦掉平移像素、alpha 逐帧叠加。
			帧路由 = 2
			光栅.保存状态()
			光栅.裁剪矩形(组件基类.滚动视口左, 组件基类.滚动视口上, 组件基类.滚动视口宽, 组件基类.滚动视口高)
			组件基类.滚动容器登记.绘制呈现(光栅)
			光栅.恢复状态()
			// 区域提交: 本帧只改视口行, 视口外顶/底栏
			// 像素与队列中每块缓冲逐值同 (代次守卫),
			// present 只拷视口行, 省整帧 13MB 拷贝的
			// 栏区部分; 区域提交答假回退整帧提交。
			区域左px = 有效内容左() + ((组件基类.滚动视口左 * 密度) : 整数)
			区域上px = 有效内容上() + ((组件基类.滚动视口上 * 密度) : 整数)
			区域右px = 有效内容左() + (((组件基类.滚动视口左 + 组件基类.滚动视口宽) * 密度 + 0.999) : 整数)
			区域下px = 有效内容上() + (((组件基类.滚动视口上 + 组件基类.滚动视口高) * 密度 + 0.999) : 整数)
			如果 区域左px < 0 则
				区域左px = 0
			结束 如果
			如果 区域上px < 0 则
				区域上px = 0
			结束 如果
			如果 区域右px > 表面宽 则
				区域右px = 表面宽
			结束 如果
			如果 区域下px > 表面高 则
				区域下px = 表面高
			结束 如果
			// 区域提交停用 (阶段 F, 用户亲测视频重影/
			// 空白): ANativeWindow_lock 脏矩形外内容
			// 未定义, 缓冲队列轮换使视口外栏区为旧帧
			// 像素, 驱动还可能清脏区外; 帧缓冲逻辑主机
			// 像素探针等价, 呈现层陈旧与视频多层叠影/
			// 整片空白形态一致。改整帧提交 (present
			// memcpy 约 3ms, device75/76 实测), 滚动帧
			// 只绘视口子树的绘制节省保留。
			区域提交 = 假
		否则
			// 全量帧清玻璃登记后重绘登记; 玻璃面压滚动
			// 视口时上面滚动帧条件已排除 (backdrop 须随
			// 内容滚动重模糊, 保留像素会冻结)。
			光栅.清玻璃矩形()
			光栅.填充(主题.背景色)
			绘制已排布根(光栅)
			如果 有浮层呈现() 且 光栅.保存底图() 则
				记录底图代次()
			结束 如果
			绘制浮层(光栅, 内容宽dp, 内容高dp)
		结束 如果
		本帧绘制微秒 = 本帧绘制微秒 + HUI安卓宿主.取耗时微秒(1)
		变量 已提交 : 逻辑型 = 假
		HUI安卓宿主.标记时刻(2)
		如果 区域提交 则
			已提交 = 原生表面提交区域(光栅.取像素(), 表面宽, 表面高, 区域左px, 区域上px, 区域右px, 区域下px)
		结束 如果
		如果 已提交 == 假 则
			已提交 = 原生表面提交(光栅.取像素(), 表面宽, 表面高)
		结束 如果
		如果 已提交 == 假 则
			// 表面销毁竞态/lock 失败：下一次表面通知重绘，
			// 不把失败当已呈现。
			返回()
		结束 如果
		变量 提交微秒 : 整数 = HUI安卓宿主.取耗时微秒(2)
		光栅.记录呈现帧(有浮层呈现())
		如果 光栅.玻璃绘制次数 > 0 则
			HUI安卓宿主.记录玻璃原生()
		结束 如果
		如果 光栅.透镜绘制次数 > 0 则
			HUI安卓宿主.记录透镜原生(光栅.透镜采样非空数)
		结束 如果
		HUI安卓宿主.标记时刻(3)
		同步无障碍(密度, 内容宽dp, 内容高dp, 有效内容左(), 有效内容上())
		HUI渲染统计.记录帧(取当前毫秒(), 本帧布局微秒, 本帧绘制微秒, 提交微秒, HUI安卓宿主.取耗时微秒(3), 帧路由)
		上帧滚动代次 = 组件基类.滚动代次
		上帧全绘代次 = 组件基类.全绘代次
		上帧子滚动代次 = 组件基类.子滚动代次
		浮层帧已绘 = 有浮层呈现()
	结束 方法
	// S2 语义动作执行器（进程内）：绑定本窗口场景
	// （根/浮层/触摸坐标分发/时钟），密度与内容尺寸
	// 由调用方按当前显示传入（与无障碍同步同口径）。
	方法 创建语义执行器(密度 : 小数, 宽dp : 小数, 高dp : 小数) : HUI语义执行器
		变量 场景 : HUI窗口语义场景 = 创建 HUI窗口语义场景
		场景.窗口 = 本对象
		场景.密度 = 密度
		场景.宽dp = 宽dp
		场景.高dp = 高dp
		// 内容偏移与无障碍同步同源 (device107c):
		// 原生有效内容左上 / 安卓状态栏偏移, 快照
		// bounds 报屏幕坐标与渲染/触摸一致。
		如果 原生表面是否启用() 则
			场景.偏移左px = 有效内容左()
			场景.偏移上px = 有效内容上()
		否则
			场景.偏移左px = 0
			场景.偏移上px = HUI安卓宿主.取状态栏偏移px()
		结束 如果
		变量 执行器 : HUI语义执行器 = 创建 HUI语义执行器
		执行器.场景 = 场景
		返回 执行器
	结束 方法
结束 类

// S2 窗口语义场景适配器：执行器触摸回退走窗口触摸
// 坐标分发（双载体同路，模态浮层陷阱/滚动仲裁与真
// 手指同口径）；长按触摸回退为同步按下/抬起——虚拟
// 长按已覆盖启用长按/工具提示，计时器长按不在同步
// 执行内等待（登记偏差，帧驱动续行后仍未做）。
类 HUI窗口语义场景 : HUI语义场景
	变量 窗口 : HUI窗口?

	方法 取根() : 组件基类
		如果 窗口 == 空 则
			返回 空
		结束 如果
		变量 窗口引用 : HUI窗口 = 窗口
		返回 窗口引用.取根布局()
	结束 方法

	方法 取浮层() : 组件基类
		如果 窗口 == 空 则
			返回 空
		结束 如果
		变量 窗口引用 : HUI窗口 = 窗口
		返回 窗口引用.取浮层()
	结束 方法

	方法 重排布()
		如果 窗口 == 空 或 宽dp <= 0.0 或 高dp <= 0.0 则
			返回()
		结束 如果
		变量 窗口引用 : HUI窗口 = 窗口
		变量 根 : 组件基类 = 窗口引用.取根布局()
		如果 根 != 空 则
			根.测量(宽dp, 高dp)
			根.排布(0.0, 0.0, 宽dp, 高dp)
		结束 如果
		变量 浮层 : 组件基类 = 窗口引用.取浮层()
		如果 浮层 != 空 则
			浮层.测量(宽dp, 高dp)
			浮层.排布(0.0, 0.0, 宽dp, 高dp)
		结束 如果
	结束 方法

	方法 合成点按(横 : 小数, 纵 : 小数, 长按 : 逻辑型) : 逻辑型
		如果 窗口 == 空 则
			返回 假
		结束 如果
		变量 窗口引用 : HUI窗口 = 窗口
		窗口引用.处理触摸坐标(HUI触摸.按下, 横, 纵)
		窗口引用.处理触摸坐标(HUI触摸.抬起, 横, 纵)
		窗口引用.请求刷新显示()
		返回 真
	结束 方法

	方法 合成拖动(横 : 小数, 纵 : 小数, 纵移 : 小数) : 逻辑型
		如果 窗口 == 空 则
			返回 假
		结束 如果
		变量 窗口引用 : HUI窗口 = 窗口
		窗口引用.处理触摸坐标(HUI触摸.按下, 横, 纵)
		变量 步 : 整数 = 1
		循环(步 <= 4)
			窗口引用.处理触摸坐标(HUI触摸.移动, 横, 纵 + 纵移 * (步 : 小数) / 4.0)
			步 = 步 + 1
		结束 循环
		窗口引用.处理触摸坐标(HUI触摸.抬起, 横, 纵 + 纵移)
		窗口引用.请求刷新显示()
		返回 真
	结束 方法

	方法 现在毫秒() : 整数
		如果 窗口 == 空 则
			返回 0
		结束 如果
		变量 窗口引用 : HUI窗口 = 窗口
		返回 窗口引用.取当前毫秒()
	结束 方法

	方法 取载体名() : 文本
		如果 窗口 != 空 则
			变量 窗口引用 : HUI窗口 = 窗口
			如果 窗口引用.是否原生载体() 则
				返回 [[native]]
			结束 如果
		结束 如果
		返回 [[activity]]
	结束 方法

	方法 取无障碍节点数() : 整数
		如果 窗口 == 空 则
			返回 -1
		结束 如果
		变量 窗口引用 : HUI窗口 = 窗口
		返回 窗口引用.取无障碍节点数()
	结束 方法

	方法 取刷新请求数() : 整数
		如果 窗口 == 空 则
			返回 0
		结束 如果
		变量 窗口引用 : HUI窗口 = 窗口
		返回 窗口引用.刷新请求数
	结束 方法

	方法 显示工具提示(文本内容 : 文本, 横 : 小数, 纵 : 小数) : 逻辑型
		如果 窗口 == 空 则
			返回 假
		结束 如果
		变量 窗口引用 : HUI窗口 = 窗口
		窗口引用.显示工具提示(文本内容, 横, 纵)
		返回 真
	结束 方法

	// device104: 同步执行内等待须推进动画时钟, 否则
	// 对话框退出动画等帧回调永不前进, waitGone 轮询
	// 空转超时 (基类等待为空实现)。推进后重排布使
	// 浮层移除/终态落帧; 真实帧喂入随后照常 (时钟
	// 单调, 间隔钳制防跳变)。帧驱动路径 (桥传输逐
	// 帧续行) 不调本方法: wait/sleep 帧间让出, 动画
	// 由真实帧喂入前进, 本覆写只服务同步路径。
	方法 等待(毫秒 : 整数)
		如果 毫秒 <= 0 则
			返回()
		结束 如果
		HUI动画时钟.推进(毫秒 : 小数)
		重排布()
	结束 方法
结束 类

// 窗口就绪钩子（语义桥 S3）：设置根布局完成时通知
// 已登记处理器。常驻代码只留此中性钩子面（处理器
// 为空即空转）；调试桥处理器由 --debug-bridge 编译
// 旗标注入登记（桥传输.t），默认/正式包不生成桥
// 传输与执行器代码，字节断言见 check-hui-p1 S3 节。
类 HUI窗口就绪处理器
	@虚拟方法
	方法 窗口就绪(窗口 : HUI窗口)
	结束 方法
结束 类

@全局类
类 HUI窗口就绪钩子
	@静态
	变量 处理器 : HUI窗口就绪处理器?

	@静态
	方法 登记(新处理器 : HUI窗口就绪处理器)
		处理器 = 新处理器
	结束 方法

	@静态
	方法 通知(窗口 : HUI窗口)
		如果 处理器 != 空 则
			变量 当前 : HUI窗口就绪处理器 = 处理器
			当前.窗口就绪(窗口)
		结束 如果
	结束 方法
结束 类

// 原生载体输入法宿主：NativeContentView 是普通 View、
// onCheckIsTextEditor=false，IMM 只给 dummy
// InputConnection，百度键盘 commitText/setComposingText
// 全落 dummy，英文/中文候选都不上屏（2026-12-22 用户
// 亲测：键盘能弹、文字不上屏；此前「上屏靠按键 unicode
// 事件」假设对百度不成立）。上屏必须有真
// InputConnection，这在 Android 上只能由 View 子类
// onCreateInputConnection 提供——原生路穷尽后的最小
// Java 面：1x1 透明 IME 专用 View，只接输入法连接，
// 绘制/触摸/布局仍全走原生表面，不进 Java 通道。
// 懒安装：首次需要输入法时经画板 peer 的
// view.getContext() 回真载体 Activity（P0 实证路径），
// 加到 decor 覆盖层。分发经组件基类.当前窗口。
类 HUI原生输入法宿主
	@code
	public static android.view.View huiNativeImeView;
	public static android.view.View huiNativeA11yView;
	public static String huiNativeEditorText = "";
	public static int huiNativeEditorCursor = 0;
	public static int huiNativeImeGeneration = 0;
	// polish4: 同安卓窗口门控。HUIImeView 懒安装不抢
	// 焦点, 但恒真 onCheckIsTextEditor 在窗口焦点/
	// 配置变化时仍可被系统自动显 IME; 显示输入法
	// 显式置位前不自称文本编辑器 (device60 上屏路
	// 在置位后 restartInput 不变)。
	public static boolean huiNativeImeWanted = false;
	// IME inset (device81): 同安卓窗口, 已应用/待应用/
	// 去抖代次。只读键盘高喂原生内容高, 不扩绘制/触摸。
	public static int huiNativeImeInsetPx = 0;
	public static int huiNativeImePendingPx = 0;
	public static int huiNativeImeInsetGeneration = 0;
	// B7 inset tokens, same口径 as activity host; kinds
	// match HUI平台 边距_*. Read-only via minimal IME
	// view, drawing/touch stay on native surface.
	public static int[] huiNativeInsetLast = new int[12];
	public static int huiNativeStatusOffsetPx = 0;
	public static float huiNativeDensity(android.view.View v) {
		android.view.Display display = v.getDisplay();
		if (display != null) {
			android.util.DisplayMetrics metrics =
				new android.util.DisplayMetrics();
			display.getRealMetrics(metrics);
			if (metrics.density > 0.0f) return metrics.density;
		}
		return v.getResources().getDisplayMetrics().density;
	}
	public static void huiNativePublishInsets(android.view.View v,
			android.view.WindowInsets insets) {
		int[] quad = new int[12];
		if (android.os.Build.VERSION.SDK_INT >= 30) {
			android.graphics.Insets s = insets.getInsets(
				android.view.WindowInsets.Type.statusBars());
			android.graphics.Insets n = insets.getInsets(
				android.view.WindowInsets.Type.navigationBars());
			android.graphics.Insets c = insets.getInsets(
				android.view.WindowInsets.Type.displayCutout());
			quad[0] = s.left; quad[1] = s.top;
			quad[2] = s.right; quad[3] = s.bottom;
			quad[4] = n.left; quad[5] = n.top;
			quad[6] = n.right; quad[7] = n.bottom;
			quad[8] = c.left; quad[9] = c.top;
			quad[10] = c.right; quad[11] = c.bottom;
		} else {
			quad[1] = insets.getSystemWindowInsetTop();
			quad[7] = insets.getSystemWindowInsetBottom();
		}
		if (android.os.Build.VERSION.SDK_INT >= 30) {
			int ignoring = insets.getInsetsIgnoringVisibility(
				android.view.WindowInsets.Type.statusBars()).top;
			if (ignoring > quad[1]) quad[1] = ignoring;
		}
		if (quad[1] <= 0) {
			int resId = v.getResources().getIdentifier(
				"status_bar_height", "dimen", "android");
			if (resId > 0) quad[1] = v.getResources()
				.getDimensionPixelSize(resId);
		}
		int[] loc = new int[2];
		v.getLocationOnScreen(loc);
		int offset = quad[1] - loc[1];
		if (offset < 0) offset = 0;
		if (offset > quad[1]) offset = quad[1];
		boolean changed = offset != huiNativeStatusOffsetPx;
		huiNativeStatusOffsetPx = offset;
		for (int i = 0; i < 12; i++)
			if (quad[i] != huiNativeInsetLast[i]) changed = true;
		if (!changed) return;
		huiNativeInsetLast = quad;
		float density = huiNativeDensity(v);
		for (int kind = 1; kind <= 3; kind++) {
			int o = (kind - 1) * 4;
			#mem<HUI平台.设置边距px>(kind, quad[o], quad[o + 1],
				quad[o + 2], quad[o + 3], density);
		}
		android.util.Log.i("HUI", "hui insets statusTop="
			+ quad[1] + " statusOffset="
			+ huiNativeStatusOffsetPx + " navBottom=" + quad[7]
			+ " cutoutTop=" + quad[9] + " carrier=native");
	}
	// 原生无障碍宿主 (device93 修复): 全屏透明 View
	// 挂虚拟节点 provider。旧形把 provider 挂 1x1
	// alpha0 的 HUIImeView, 该 View 不进无障碍树
	// (不可见子节点被跳过), uiautomator/TalkBack
	// 恒 dump 4 节点、虚拟子节点全缺席。本宿主
	// MATCH_PARENT + VISIBLE + alpha1 + 无背景 +
	// willNotDraw, 与安卓窗口全屏宿主同可见口径;
	// 不可聚焦/不可点/触摸不消费, 且在 decor 最底层
	// 内容之下, 不抢焦点不挡触摸; 绘制/触摸/布局
	// 仍全走原生表面, Java 面只扩 a11y host。IME
	// View 几何不动 (device60 亲测收口不冒险)。
	public static class HUIA11yView extends android.view.View {
		public HUIA11yView(android.content.Context c) {
			super(c);
			setFocusable(false);
			setFocusableInTouchMode(false);
			setClickable(false);
			setLongClickable(false);
			setVisibility(android.view.View.VISIBLE);
			setImportantForAccessibility(android.view.View.IMPORTANT_FOR_ACCESSIBILITY_YES);
			setWillNotDraw(true);
		}
		@Override public boolean onTouchEvent(android.view.MotionEvent e) {
			return false;
		}
		// 无障碍虚拟节点 (B8/S4): 与安卓窗口同表同
		// provider, 只接节点/动作, 绘制/触摸仍原生表面。
		@Override public android.view.accessibility.AccessibilityNodeProvider getAccessibilityNodeProvider() {
			return HUI无障碍表.huiProvider(this);
		}
	}
	public static class HUIImeView extends android.view.View {
		public HUIImeView(android.content.Context c) {
			super(c);
			setFocusable(true);
			setFocusableInTouchMode(true);
			setVisibility(android.view.View.VISIBLE);
			// 只接输入法, 不进无障碍树 (device93:
			// 虚拟节点改挂全屏 HUIA11yView)。
			setImportantForAccessibility(android.view.View.IMPORTANT_FOR_ACCESSIBILITY_NO);
			setAlpha(0f);
		}
		@Override public boolean onCheckIsTextEditor() { return huiNativeImeWanted; }
		@Override public android.view.inputmethod.InputConnection onCreateInputConnection(android.view.inputmethod.EditorInfo outAttrs) {
			outAttrs.inputType = android.text.InputType.TYPE_CLASS_TEXT;
			outAttrs.imeOptions = android.view.inputmethod.EditorInfo.IME_ACTION_DONE
				| android.view.inputmethod.EditorInfo.IME_FLAG_NO_EXTRACT_UI;
			outAttrs.initialSelStart = Math.max(0, Math.min(huiNativeEditorCursor, huiNativeEditorText.length()));
			outAttrs.initialSelEnd = outAttrs.initialSelStart;
			android.view.inputmethod.BaseInputConnection conn =
				new android.view.inputmethod.BaseInputConnection(this, true) {
				@Override public boolean commitText(CharSequence text, int newCursorPosition) {
					super.commitText(text, newCursorPosition);
					#mem<HUI原生输入法宿主.静态上屏>(text.toString(), false);
					return true;
				}
				@Override public boolean setComposingText(CharSequence text, int newCursorPosition) {
					super.setComposingText(text, newCursorPosition);
					#mem<HUI原生输入法宿主.静态上屏>(text.toString(), true);
					return true;
				}
				@Override public boolean finishComposingText() {
					super.finishComposingText();
					#mem<HUI原生输入法宿主.静态结束组字>();
					return true;
				}
				@Override public boolean deleteSurroundingText(int beforeLength, int afterLength) {
					super.deleteSurroundingText(beforeLength, afterLength);
					for (int i = 0; i < beforeLength; i++)
						#mem<HUI原生输入法宿主.静态按键>(67, 0);
					for (int i = 0; i < afterLength; i++)
						#mem<HUI原生输入法宿主.静态按键>(112, 0);
					return true;
				}
				@Override public boolean performEditorAction(int actionCode) {
					if (actionCode != android.view.inputmethod.EditorInfo.IME_ACTION_NONE)
						#mem<HUI原生输入法宿主.静态按键>(66, 0);
					return true;
				}
				@Override public boolean sendKeyEvent(android.view.KeyEvent e) {
					if (e.getAction() == android.view.KeyEvent.ACTION_DOWN)
						return #mem<HUI原生输入法宿主.静态按键>(e.getKeyCode(), e.getUnicodeChar());
					return true;
				}
			};
			android.text.Editable editable = conn.getEditable();
			if (editable != null) {
				editable.replace(0, editable.length(), huiNativeEditorText);
				int cursor = Math.max(0, Math.min(huiNativeEditorCursor, editable.length()));
				android.text.Selection.setSelection(editable, cursor);
			}
			return conn;
		}
	}
	@end

	@静态
	变量 已安装 : 逻辑型 = 假

	@静态
	方法 同步编辑器(文本内容 : 文本, 光标 : 整数)
		@code
		huiNativeEditorText = #文本内容 == null ? "" : #文本内容;
		huiNativeEditorCursor = #光标;
		@end
	结束 方法

	@静态
	方法 安装宿主视图(组件 : 可视化组件)
		@code
		if (huiNativeImeView != null) return;
		android.view.View v = #组件.getView();
		if (v == null || !(v.getContext() instanceof android.app.Activity)) {
			android.util.Log.i("HUI", "native ime install skipped: no activity context");
			return;
		}
		android.app.Activity act = (android.app.Activity) v.getContext();
		// 键盘避让（B2/device81）：adjustResize 旧系统
		// 兜底；edge-to-edge 下 content rect 不收缩，
		// 键盘高经本 View IME inset 监听扣内容高。
		act.getWindow().setSoftInputMode(
			android.view.WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE
			| android.view.WindowManager.LayoutParams.SOFT_INPUT_STATE_HIDDEN);
		HUIImeView imeView = new HUIImeView(act);
		android.view.ViewGroup decor = (android.view.ViewGroup) act.getWindow().getDecorView();
		android.widget.FrameLayout.LayoutParams params =
			new android.widget.FrameLayout.LayoutParams(1, 1);
		params.gravity = android.view.Gravity.TOP | android.view.Gravity.START;
		// 插 decor 首位 (device81): insets 分发按子序,
		// 内容子树若先消费, 本 View 收不到 IME inset;
		// 1x1 透明在内容之下不挡触摸/绘制, 焦点不受
		// z 序影响。监听返回 insets 不消费, 内容照常收。
		decor.addView(imeView, 0, params);
		huiNativeImeView = imeView;
		// 无障碍宿主 (device93): 全屏透明插 decor 最
		// 底层 (内容与 IME View 之下), 触摸先到内容,
		// 本 View 不消费不聚焦; insets 分发不消费
		// (无监听默认原样返回), IME View 照常收。
		HUIA11yView a11yView = new HUIA11yView(act);
		android.widget.FrameLayout.LayoutParams a11yParams =
			new android.widget.FrameLayout.LayoutParams(
				android.widget.FrameLayout.LayoutParams.MATCH_PARENT,
				android.widget.FrameLayout.LayoutParams.MATCH_PARENT);
		decor.addView(a11yView, 0, a11yParams);
		huiNativeA11yView = a11yView;
		android.util.Log.i("HUI", "native a11y host installed attached="
			+ a11yView.isAttachedToWindow());
		// 监听形同安卓窗口 (TieDirect 先例); 稳定值
		// 去抖 80ms, 收起回 0 立即恢复; API<30 inset
		// 恒 0, 旧 adjustResize 收缩不双扣。
		android.view.View.OnApplyWindowInsetsListener insetsListener =
			new android.view.View.OnApplyWindowInsetsListener() {
			public android.view.WindowInsets onApplyWindowInsets(
					android.view.View v,
					android.view.WindowInsets insets) {
				int bottom = 0;
				if (android.os.Build.VERSION.SDK_INT >= 30)
					bottom = insets.getInsets(
						android.view.WindowInsets.Type.ime()).bottom;
				huiNativePublishInsets(v, insets);
				huiNativeImePendingPx = bottom;
				huiNativeImeInsetGeneration =
					huiNativeImeInsetGeneration + 1;
				if (bottom == 0) {
					if (huiNativeImeInsetPx != 0) {
						huiNativeImeInsetPx = 0;
						android.util.Log.i("HUI",
							"hui ime inset px=0 carrier=native");
						#mem<HUI平台.设置边距px>(4, 0, 0, 0, 0,
							huiNativeDensity(v));
						#mem<HUI窗口.静态键盘避让刷新>();
					}
				} else {
					#mem<HUI原生输入法宿主.延迟应用键盘高>(
						huiNativeImeInsetGeneration);
				}
				return insets;
			}
		};
		imeView.setOnApplyWindowInsetsListener(insetsListener);
		imeView.requestApplyInsets();
		android.util.Log.i("HUI", "native ime view installed attached=" + imeView.isAttachedToWindow());
		@end
	结束 方法

	// 系统字体缩放千分（B1）：AConfiguration 无 fontScale
	// 字段，只读 Configuration（不扩绘制/触摸 Java 面）。
	// device77 未实证根因：旧实现只借最小 IME View 上下文，
	// 而预安装在设置根布局时画板 peer 上下文还不是 Activity、
	// 安装被跳过，无输入组件的页面（如文本探针）永远装不上，
	// 静默回 1000，用户调大系统字体原生不跟随。改：IME View
	// 已装用其上下文，未装走 Application 上下文兜底（与安卓
	// 窗口同步系统深色同源，ActivityThread.currentApplication），
	// 两路都无才回 1000；日志带 source 供判定实证走的哪路。
	@静态
	方法 取字体缩放千分() : 整数
		@code
		android.content.Context 上下文 = null;
		String 来源 = "none";
		if (huiNativeImeView != null) {
			上下文 = huiNativeImeView.getContext();
			来源 = "ime";
		} else {
			上下文 = #mem<安卓应用.取安卓应用>();
			if (上下文 != null) 来源 = "app";
		}
		if (上下文 == null) {
			android.util.Log.i("HUI", "hui fontScale=1.0 source=none");
			return 1000;
		}
		float 字体缩放 = 上下文.getResources()
			.getConfiguration().fontScale;
		android.util.Log.i("HUI", "hui fontScale=" + 字体缩放
			+ " source=" + 来源);
		return (int) (字体缩放 * 1000.0f);
		@end
	结束 方法

	// 剪贴板（B2）：上下文同 fontScale 两路
	// （IME View 已装用其上下文，未装 Application
	// 兜底），不扩绘制/触摸 Java 面。
	@静态
	方法 写剪贴板(文本内容 : 文本)
		@code
		android.content.Context 上下文 = huiNativeImeView != null
			? huiNativeImeView.getContext()
			: #mem<安卓应用.取安卓应用>();
		if (上下文 == null) return;
		android.content.ClipboardManager cm =
			(android.content.ClipboardManager) 上下文
				.getSystemService(android.content.Context.CLIPBOARD_SERVICE);
		if (cm == null) return;
		cm.setPrimaryClip(android.content.ClipData.newPlainText(
			"hui", #文本内容 == null ? "" : #文本内容));
		@end
	结束 方法

	@静态
	方法 读剪贴板() : 文本
		@code
		android.content.Context 上下文 = huiNativeImeView != null
			? huiNativeImeView.getContext()
			: #mem<安卓应用.取安卓应用>();
		if (上下文 == null) return "";
		android.content.ClipboardManager cm =
			(android.content.ClipboardManager) 上下文
				.getSystemService(android.content.Context.CLIPBOARD_SERVICE);
		if (cm == null || !cm.hasPrimaryClip()) return "";
		android.content.ClipData clip = cm.getPrimaryClip();
		if (clip == null || clip.getItemCount() == 0) return "";
		CharSequence text = clip.getItemAt(0).coerceToText(上下文);
		return text == null ? "" : text.toString();
		@end
	结束 方法

	@静态
	方法 延迟闪烁(代次 : 整数, 毫秒 : 整数)
		@code
		if (huiNativeImeView == null) return;
		final int generation = #代次;
		huiNativeImeView.postDelayed(new Runnable() {
			@Override public void run() {
				#mem<HUI窗口.静态闪烁到时>(generation);
			}
		}, #毫秒);
		@end
	结束 方法

	@静态
	方法 延迟长按(代次 : 整数)
		@code
		if (huiNativeImeView == null) return;
		final int generation = #代次;
		huiNativeImeView.postDelayed(new Runnable() {
			@Override public void run() {
				#mem<HUI窗口.静态长按到时>(generation);
			}
		}, 500);
		@end
	结束 方法

	// 已应用的键盘高 (px, device81 IME inset 稳定值)。
	// 呈现计时 (B4): 同安卓宿主, 借最小 IME View 的
	// postDelayed (设置根布局已预安装, 视图恒在; 绘制/
	// 触摸仍原生表面, 不扩 Java 面)。
	@静态
	方法 延迟呈现(种类 : 整数, 代次 : 整数, 毫秒 : 整数)
		@code
		if (huiNativeImeView == null) return;
		final int kind = #种类;
		final int generation = #代次;
		android.util.Log.i("HUI", (kind == 1
			? "hui toast timer ms=" : kind == 2
			? "hui snackbar timer ms=" : "hui gesture timer ms=")
			+ #毫秒);
		huiNativeImeView.postDelayed(new Runnable() {
			@Override public void run() {
				#mem<HUI窗口.静态呈现到时>(kind, generation);
			}
		}, #毫秒);
		@end
	结束 方法

	@静态
	方法 取键盘高px() : 整数
		@code
		return huiNativeImeInsetPx;
		@end
	结束 方法

	@静态
	方法 取状态栏偏移px() : 整数
		@code
		return huiNativeStatusOffsetPx;
		@end
	结束 方法

	// IME inset 稳定值应用 (device81): 同安卓窗口,
	// 监听转交此处延迟 80ms 一层匿名形。
	@静态
	方法 延迟应用键盘高(代次 : 整数)
		@code
		if (huiNativeImeView == null) return;
		final int generation = #代次;
		huiNativeImeView.postDelayed(new Runnable() {
			@Override public void run() {
				if (generation != huiNativeImeInsetGeneration)
					return;
				if (huiNativeImePendingPx == huiNativeImeInsetPx)
					return;
				huiNativeImeInsetPx = huiNativeImePendingPx;
				android.util.Log.i("HUI", "hui ime inset px="
					+ huiNativeImeInsetPx + " carrier=native");
				if (huiNativeImeView != null)
					#mem<HUI平台.设置边距px>(4, 0, 0, 0,
						huiNativeImeInsetPx,
						huiNativeDensity(huiNativeImeView));
				#mem<HUI窗口.静态键盘避让刷新>();
			}
		}, 80);
		@end
	结束 方法

	@静态
	方法 安装状态() : 整数
		@code
		return huiNativeImeView == null ? 0 : 1;
		@end
	结束 方法

	@静态
	方法 记录配置变化(深色 : 逻辑型)
		@code
		android.util.Log.i("HUI", "hui config changed dark="
			+ #深色 + " carrier=native");
		@end
	结束 方法

	// 配置变化后重发 insets (B7): 状态栏/挖孔可能随
	// 方向/深色变化, 监听同值空转不标脏。
	@静态
	方法 请求边距刷新()
		@code
		if (huiNativeImeView != null)
			huiNativeImeView.requestApplyInsets();
		@end
	结束 方法

	@静态
	方法 预安装()
		如果 已安装 == 假 则
			变量 探针画板 : 画板 = 创建 画板
			HUI原生输入法宿主.安装宿主视图(探针画板)
			已安装 = HUI原生输入法宿主.安装状态() != 0
		结束 如果
	结束 方法

	// 显示/隐藏必须拆成纯 @code 静态方法：旧实现把 .t
	// 懒安装序与 @code 显隐段混在同一方法，混合段未降级
	// 成 DEX 叶子、静默占位，requestFocus/restartInput/
	// showSoftInput 在 device59 原生 DEX/.so 中根本不存在，
	// 键盘从不弹（2026-12-22 用户亲测回归）。安卓宿主
	// 显示输入法是纯 @code 故正常降级。延迟强制显示无条件
	// 执行（同安卓宿主 device52/53 教训，不以可见高度跳过）。
	@静态
	方法 执行显示输入法(显示 : 逻辑型)
		@code
		if (huiNativeImeView == null) {
			android.util.Log.i("HUI", "native ime show skipped: view null");
			return;
		}
		final android.view.inputmethod.InputMethodManager imm =
			(android.view.inputmethod.InputMethodManager) huiNativeImeView.getContext()
				.getSystemService(android.content.Context.INPUT_METHOD_SERVICE);
		if (imm == null) return;
		final int generation = ++huiNativeImeGeneration;
		android.util.Log.i("HUI", "hui ime wanted=" + #显示 + " carrier=native");
		if (#显示) {
			huiNativeImeWanted = true;
			boolean focused = huiNativeImeView.requestFocus();
			imm.restartInput(huiNativeImeView);
			boolean shown = imm.showSoftInput(huiNativeImeView, android.view.inputmethod.InputMethodManager.SHOW_IMPLICIT);
			android.util.Log.i("HUI", "native ime show focus=" + focused
				+ " shown=" + shown
				+ " attached=" + huiNativeImeView.isAttachedToWindow()
				+ " hasFocus=" + huiNativeImeView.hasFocus()
				+ " windowFocus=" + huiNativeImeView.hasWindowFocus());
			huiNativeImeView.postDelayed(new Runnable() {
				@Override public void run() {
					if (huiNativeImeView == null || generation != huiNativeImeGeneration || !huiNativeImeWanted) return;
					// 对齐安卓窗口宿主 (device132-135 安卓
					// reshown True/原生 False 双载体差异):
					// 延迟强制只 showSoftInput, 不再
					// requestFocus+restartInput——显示后
					// 350ms restartInput 拆编辑绑定可把
					// 刚弹起/待弹键盘打掉, 安卓路无此步。
					boolean shown = imm.showSoftInput(huiNativeImeView, android.view.inputmethod.InputMethodManager.SHOW_FORCED);
					android.util.Log.i("HUI", "native ime forced shown=" + shown
						+ " hasFocus=" + huiNativeImeView.hasFocus());
				}
			}, 350);
		} else {
			huiNativeImeWanted = false;
			imm.hideSoftInputFromWindow(huiNativeImeView.getWindowToken(), 0);
		}
		@end
	结束 方法

	@静态
	方法 显示输入法(显示 : 逻辑型)
		如果 显示 则
			HUI原生输入法宿主.预安装()
		结束 如果
		HUI原生输入法宿主.执行显示输入法(显示)
	结束 方法

	@静态
	方法 静态按键(键码 : 整数, 码点 : 整数) : 逻辑型
		变量 窗口 : HUI窗口 = 组件基类.当前窗口
		如果 窗口 == 空 则
			返回 假
		结束 如果
		如果 窗口.处理按键坐标(键码, 码点) 则
			返回 真
		结束 如果
		返回 假
	结束 方法

	@静态
	方法 静态上屏(文本内容 : 文本, 是否组字 : 逻辑型)
		变量 窗口 : HUI窗口 = 组件基类.当前窗口
		如果 窗口 != 空 则
			窗口.处理输入文本(文本内容, 是否组字)
		结束 如果
	结束 方法

	@静态
	方法 静态结束组字()
		变量 窗口 : HUI窗口 = 组件基类.当前窗口
		如果 窗口 != 空 则
			窗口.处理结束组字()
		结束 如果
	结束 方法
结束 类

