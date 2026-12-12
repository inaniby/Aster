包名 示例.嵌入成对块
// P6 第五段 AN-2 语句块成对型：开块/中间/闭块三方法
// （基本库 结绳_快捷嵌入式代码 容错处理/俘获所有异常/
// 结束容错、JVM_多线程 同步锁获取/释放同形）。
// 登记保留配对：open/middle/context/close 同一 pair id，
// 取俘获异常 的裸上下文变量 e 登记 form=caller-context
// context=bare:e 并挂同一 pair。占位 trap 纪律同表达式型。
类 嵌入成对检查
    @静态
    @嵌入式代码
    方法 开始容错()
        code try {
    结束 方法

    @静态
    @嵌入式代码
    方法 俘获异常()
        code } catch (Exception e) {
    结束 方法

    @静态
    @嵌入式代码
    方法 取俘获异常() : 对象
        code e
    结束 方法

    @静态
    @嵌入式代码
    方法 结束容错()
        code }
    结束 方法
结束 类
