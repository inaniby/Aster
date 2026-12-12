包名 示例.嵌入表达式
// P6 第五段 AN-2 表达式型：方法体是单行 code 表达式
// （基本库 JVM_大数字 大整数构造、JVM_正则 编译同形）。
// 透传登记占位：签名保留、binding:embedded-code
// form=expression 登记、code 叶子是 placeholder external
// （--placeholder-externals trap 返零，无开关 fail-closed）；
// 真内联语义进 P7。旧二进制 AN-2 拒绝 lowering。
类 嵌入表达式检查
    @静态
    @嵌入式代码
    方法 加倍(值 : 整数) : 整数
        code #值 * 2
    结束 方法

    @静态
    方法 断言() : 整数
        // 占位 trap 返回零值；不带开关构建 fail-closed。
        如果 加倍(21) != 0 则
            变量 空数组 : 整数[]? = 空
            返回 空数组[0]
        结束 如果
        返回 42
    结束 方法

    @静态
    变量 校验 : 整数 = 断言()
结束 类
