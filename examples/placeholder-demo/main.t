// 占位清 14 回归演示：每条机制一个真值，屏显只认全对。
//   跨片段 Java 局部 spill（manager/runnable/list 三形）、
//   嵌套匿名类再捕获（ipAddress/port 形）、多写回打包
//   （颜色加深 r/g/b 形 + 简单适配器写回加返回形）、
//   lambda 泛型推断 + 数组构造引用（分割文本 trim 形）、
//   显式接收者 .t 字段读写（ViewContainer 形）。
包名 示例.占位演示

类 计数盒
    变量 值 : 整数

    方法 读值() : 整数
        code return #值;
    结束 方法

    @静态
    方法 创建读值() : 整数
        @code
        #cls<计数盒> fw = new #cls<计数盒>();
        if (fw.#值 == 0) {
            fw.#值 = 42;
        }
        return fw.#值;
        @end
    结束 方法
结束 类

@全局类
类 占位工具
    // manager 形：Java 局部声明与使用分属两个 code 片段。
    @静态
    方法 跨片段文本() : 整数
        code StringBuilder sb = new StringBuilder();
        code sb.append([[ab]]);
        code sb.append([[cd]]);
        code return sb.length();
    结束 方法

    // runnable 形：声明片段 + 分支内使用片段。
    @静态
    方法 跨片段运行() : 整数
        变量 盒 : 计数盒 = 创建 计数盒()
        @code
        Runnable runnable = new Runnable() {
            @Override
            public void run() {
                #盒.#值 = 42;
            }
        };
        @end
        如果 真 则
            code runnable.run();
        否则
            code runnable.run();
        结束 如果
        返回 盒.值
    结束 方法

    // list 形：split try 前缀声明、循环内使用、后缀返回。
    @静态
    方法 跨片段列表() : 整数
        @code
        try {
        java.util.List<String> list = new java.util.ArrayList<>();
        @end
        变量 i : 整数
        循环(i,,3)
            code list.add([[x]]);
        结束 循环
        @code
        return list.size();
        } catch (Exception e) {
            return -1;
        }
        @end
    结束 方法

    // ipAddress/port 形：外层匿名捕获 port，内层再捕获。
    @静态
    方法 嵌套捕获() : 整数
        @code
        final int port = 40;
        final int[] box = new int[1];
        Runnable outer = new Runnable() {
            @Override
            public void run() {
                Runnable inner = new Runnable() {
                    @Override
                    public void run() {
                        box[0] = port + 2;
                    }
                };
                inner.run();
            }
        };
        outer.run();
        return box[0];
        @end
    结束 方法

    // 颜色加深形：三个写回捕获打包返回。
    @静态
    方法 打包三写回() : 整数
        变量 r : 整数 = 300
        变量 g : 整数 = -5
        变量 b : 整数 = 128
        @code
        #r = Math.max(0, Math.min(255, #r));
        #g = Math.max(0, Math.min(255, #g));
        #b = Math.max(0, Math.min(255, #b));
        @end
        返回 r + g + b
    结束 方法

    // 简单适配器形：一个写回捕获 + Java 返回值打包。
    @静态
    方法 打包写回返回() : 整数
        变量 x : 整数 = 1
        @code
        #x = 41;
        return #x + 1;
        @end
    结束 方法

    // 分割文本形：Stream<String> filter lambda 参数推断
    // 为 String（trim 可解析）+ String[]::new 数组构造引用。
    @静态
    方法 泛型过滤() : 整数
        @code
        return java.util.Arrays.stream([[ a, ,b ,c]].split([[,]]))
            .filter(s -> s != null && !s.trim().isEmpty())
            .toArray(String[]::new).length;
        @end
    结束 方法
结束 类

类 主窗口
    @组件配置({内容="占位演示", 宽度=-1, 高度=-2}, 父布局=根布局)
    变量 状态框 : 文本框

    事件 主窗口:创建完毕()
        变量 文本长 : 整数 = 占位工具.跨片段文本()
        变量 运行值 : 整数 = 占位工具.跨片段运行()
        变量 列表长 : 整数 = 占位工具.跨片段列表()
        变量 嵌套值 : 整数 = 占位工具.嵌套捕获()
        变量 打包值 : 整数 = 占位工具.打包三写回()
        变量 返回值 : 整数 = 占位工具.打包写回返回()
        变量 过滤值 : 整数 = 占位工具.泛型过滤()
        变量 接收者值 : 整数 = 计数盒.创建读值()
        如果 文本长 == 4 且 运行值 == 42 且 列表长 == 3 且 嵌套值 == 42 且 打包值 == 383 且 返回值 == 42 且 过滤值 == 3 且 接收者值 == 42 则
            显示问候([[TD-PLACEHOLDER PASS text=4 run=42 list=3 nested=42 pack=383 ret=42 filter=3 recv=42]])
        否则
            变量 失败信息 : 文本 = [[TD-PLACEHOLDER FAIL text=]] + 整数到文本(文本长)
            失败信息 = 失败信息 + [[ run=]] + 整数到文本(运行值)
            失败信息 = 失败信息 + [[ list=]] + 整数到文本(列表长)
            失败信息 = 失败信息 + [[ nested=]] + 整数到文本(嵌套值)
            失败信息 = 失败信息 + [[ pack=]] + 整数到文本(打包值)
            失败信息 = 失败信息 + [[ ret=]] + 整数到文本(返回值)
            失败信息 = 失败信息 + [[ filter=]] + 整数到文本(过滤值)
            失败信息 = 失败信息 + [[ recv=]] + 整数到文本(接收者值)
            显示问候(失败信息)
        结束 如果
    结束 事件
结束 类
