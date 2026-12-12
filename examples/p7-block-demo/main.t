// P7c @code 方法级块降解演示：整块 @code（多语句/局部变量/
// for/增强 for/while/switch/try-catch-finally）真降解为 peer 类
// DEX 方法体，native 侧经 JNI 胶水调用，屏显只认真值。
//   块工具（静态块叶子）：
//     阶乘(20) = 2432902008176640000（BigInteger 循环乘法）
//     正则计数([[a1b22c333]]) = 3（Pattern/Matcher while）
//     摘要首字节([[Aster]]) = 131（SHA-256 首字节，try/catch）
//     开关值(2) = 23（switch 穿透累加：case2 加 20、case3 加 3）
//     异常路径(0) = 7（caught! 长）、异常路径(1) = 3（ok! 长）
//     数组求和() = 42（增强 for + 经典 for）
//   计数盒（实例属性块叶子 + .t 方法转发 + Java 字段）：
//     属性写 Java值(40) 后属性读 Java值 = 42（写块循环累加、
//     读块 try/while 累加 javaValue + 2）
// 创建完毕事件先跑 运行Peer自检（peer 按需生成：两类都含降解
// 块叶子，无需 --peer-class），再直接调用块叶子核对真值；全部
// 吻合才显示 TD-P7C PASS 行。FAIL 时屏显与 test-log 都带实际值。
包名 示例.P7块演示

@附加清单([[<meta-data android:name="aster.p7.block-demo" android:value="true"/>]])
类 块工具
    @静态
    方法 阶乘(数 : 整数) : 长整数
        @code
        java.math.BigInteger result = java.math.BigInteger.ONE;
        for (int i = 2; i <= #数; i++) {
            result = result.multiply(java.math.BigInteger.valueOf(i));
        }
        return result.longValue();
        @end
    结束 方法

    @静态
    方法 正则计数(内容 : 文本) : 整数
        @code
        java.util.regex.Matcher m =
            java.util.regex.Pattern.compile("[0-9]+").matcher(#内容);
        int count = 0;
        while (m.find()) {
            count++;
        }
        return count;
        @end
    结束 方法

    @静态
    方法 摘要首字节(内容 : 文本) : 整数
        @code
        try {
            java.security.MessageDigest md =
                java.security.MessageDigest.getInstance("SHA-256");
            byte[] digest = md.digest(#内容.getBytes("UTF-8"));
            return digest[0] & 0xff;
        } catch (java.security.NoSuchAlgorithmException e) {
            return -1;
        } catch (java.io.UnsupportedEncodingException e) {
            return -2;
        }
        @end
    结束 方法

    @静态
    方法 开关值(模式 : 整数) : 整数
        @code
        int value = 0;
        switch (#模式) {
            case 1:
                value += 10;
                break;
            case 2:
                value += 20;
            case 3:
                value += 3;
                break;
            default:
                value = -1;
                break;
        }
        return value;
        @end
    结束 方法

    @静态
    方法 异常路径(模式 : 整数) : 整数
        @code
        StringBuilder sb = new StringBuilder();
        try {
            if (#模式 == 0) {
                throw new IllegalStateException("boom");
            }
            sb.append("ok");
        } catch (IllegalStateException e) {
            sb.append("caught");
        } finally {
            sb.append("!");
        }
        return sb.length();
        @end
    结束 方法

    @静态
    方法 数组求和() : 整数
        @code
        int[] values = new int[] { 10, 20, 12 };
        int total = 0;
        for (int v : values) {
            total += v;
        }
        java.util.List<String> names =
            java.util.Arrays.asList("a", "bb", "ccc");
        for (String name : names) {
            total += name.length() - name.length();
        }
        return total;
        @end
    结束 方法
结束 类

类 计数盒
    变量 值 : 整数

    @静态
    变量 标记 : 文本 = [[block]]

    @静态
    方法 标记长度() : 整数
        @code
        try {
            return #标记.length();
        } catch (RuntimeException e) {
            return -1;
        }
        @end
    结束 方法

    @code
    private int javaValue;
    @end

    方法 增加(步长 : 整数) : 整数
        值 = 值 + 步长
        返回 值
    结束 方法

    方法 取值() : 整数
        返回 值
    结束 方法

    属性写 Java值(新值 : 整数)
        @code
        javaValue = 0;
        for (int i = 0; i < #新值; i++) {
            javaValue++;
        }
        @end
    结束 属性

    属性读 Java值() : 整数
        @code
        int result = javaValue;
        int steps = 0;
        try {
            synchronized (this) {
                while (steps < 2) {
                    result++;
                    steps++;
                }
            }
        } catch (RuntimeException e) {
            return -1;
        }
        return result;
        @end
    结束 属性
结束 类

类 主窗口
    @组件配置({内容="P7c 块演示", 宽度=-1, 高度=-2}, 父布局=根布局)
    变量 状态框 : 文本框

    事件 主窗口:创建完毕()
        变量 分数 : 整数 = 运行Peer自检()
        变量 阶乘值 : 长整数 = 块工具.阶乘(20)
        变量 正则值 : 整数 = 块工具.正则计数([[a1b22c333]])
        变量 摘要值 : 整数 = 块工具.摘要首字节([[Aster]])
        变量 开关 : 整数 = 块工具.开关值(2)
        变量 异常零 : 整数 = 块工具.异常路径(0)
        变量 异常一 : 整数 = 块工具.异常路径(1)
        变量 求和 : 整数 = 块工具.数组求和()
        变量 盒 : 计数盒 = 创建 计数盒()
        盒.Java值 = 40
        变量 属性值 : 整数 = 盒.Java值
        变量 标记长 : 整数 = 计数盒.标记长度()
        如果 分数 == 418 且 阶乘值 == 2432902008176640000 且 正则值 == 3 且 摘要值 == 131 且 开关 == 23 且 异常零 == 7 且 异常一 == 3 且 求和 == 42 且 属性值 == 42 且 标记长 == 5 则
            显示问候([[TD-P7C PASS score=418 fact=2432902008176640000 regex=3 digest=131 switch=23 exc=7/3 sum=42 prop=42 mark=5]])
        否则
            变量 失败行 : 文本 = [[TD-P7C FAIL score=]] + 整数到文本(分数)
            失败行 = 失败行 + [[ regex=]] + 整数到文本(正则值)
            失败行 = 失败行 + [[ digest=]] + 整数到文本(摘要值)
            失败行 = 失败行 + [[ switch=]] + 整数到文本(开关)
            失败行 = 失败行 + [[ exc=]] + 整数到文本(异常零)
            失败行 = 失败行 + [[/]] + 整数到文本(异常一)
            失败行 = 失败行 + [[ sum=]] + 整数到文本(求和)
            失败行 = 失败行 + [[ prop=]] + 整数到文本(属性值)
            失败行 = 失败行 + [[ mark=]] + 整数到文本(标记长)
            显示问候(失败行)
        结束 如果
    结束 事件
结束 类
