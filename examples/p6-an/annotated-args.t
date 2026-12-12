包名 示例.嵌入带参
// P6 第五段 AN-2 带参型：@嵌入式代码(语句块标记=...,
// 下一条语句=..., 语句块类型=...) 异步调度开/闭对
// （基本库 JVM_基本类型 submitGlobal/submitMain 四处同形）。
// 登记 marker/next/block-type 原文，pair 以结束标记为键
// （开块取 下一条语句、闭块取 语句块标记，两端同 pair）。
// 未知具名参数 fail-closed，不静默丢弃。P7e：带参开/闭对
// 按体模式内联（submitGlobal/submitMain 真提交，演示与
// 77 文件计数覆盖）；本夹具体是裸 submit( 形，只验登记，
// 调用会具名失败（未识别提交目标），不静默冒充。
类 嵌入带参检查
    @静态
    @嵌入式代码(语句块标记 = [[submitStart]], 下一条语句 = [[submitEnd]], 语句块类型 = [[start]])
    方法 提交运行()
        @code
        submit(() -> {
        @end
    结束 方法

    @静态
    @嵌入式代码(语句块标记 = [[submitEnd]], 语句块类型 = [[end]])
    方法 结束提交()
        @code
        });
        @end
    结束 方法
结束 类
