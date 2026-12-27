包名 结绳.安卓

/*
设备信息类，提供手机设备的信息访问
*/
@导入Java("android.os.Build")
类 设备信息
	@静态
	常量 安卓版本号: 整数? = code Build.VERSION.SDK_INT

	@静态
	常量 主板信息: 文本? = code Build.BOARD

	@静态
	常量 系统启动程序版本号: 文本? = code Build.BOOTLOADER

	@静态
	常量 品牌: 文本? = code Build.BRAND

	@静态
	常量 CPU指令集: 文本? = code Build.CPU_ABI

	@静态
	常量 CPU指令集2: 文本? = code Build.CPU_ABI2

	@静态
	常量 设备参数: 文本? = code Build.DEVICE

	@静态
	变量 显示屏参数: 文本? = code Build.DISPLAY

	@静态
	常量 唯一识别码: 文本? = code Build.FINGERPRINT

	@静态
	常量 硬件名称: 文本? = code Build.HARDWARE

	@静态
	常量 硬件制造商: 文本? = code Build.MANUFACTURER

	@静态
	常量 硬件序列号: 文本? = code Build.SERIAL

	@静态
	常量 用户可见名称: 文本? = code Build.MODEL

	@静态
	常量 产品名称: 文本? = code Build.PRODUCT

	@静态
	常量 无线电固件版本: 文本? = code Build.RADIO

结束 类