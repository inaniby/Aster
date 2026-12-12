// P7d 类级成员注入 + 匿名类演示：类级 @code 成员片段真注入
// peer 类（字段存储/初始化器/clinit/构造链/嵌套类/接口/enum/
// 字段隐藏），匿名类与 lambda 脱糖为内部类真跑，屏显只认真值。
//   成员盒：
//     staticBase = 5，static 块 += 2          -> clinit 后 7
//     seed = 3，实例初始化块 doubled = seed*2 -> 6
//     构造器 成员盒() -> this(10)：
//       total = 10 + seed(3) + doubled(6) + staticBase(7) = 26
//     computeAll()：
//       匿名 Callable 捕获 captured(4) + total(26) = 30
//       lambda IntSupplier captured(4) + seed(3)   = 7
//       非静态内部类 Inner(5).value() = 5 + seed(3) = 8
//       enum Kind.B.weight                          = 4
//       匿名 Greeter（嵌套接口实现）.greet()        = 9
//       合计 30 + 7 + 8 + 4 + 9 = 58（连算两次不变，探针不污染）
//   基盒/子盒字段隐藏：
//     基盒.value = 10，子盒.value = 32（独立槽）
//     子盒.childValue() = this.value + super.value = 42
//     子盒.baseValue()  = 基盒槽 = 10
// 创建完毕事件先跑 运行Peer自检，再经 .t 叶子方法核对真值；
// 全部吻合才显示 TD-P7D PASS 行（带实际 score）。FAIL 带实际值。
包名 示例.P7成员演示

@附加清单([[<meta-data android:name="aster.p7.member-demo" android:value="true"/>]])
类 成员盒
    @code
    private static int staticBase = 5;
    static {
        staticBase += 2;
    }
    private int seed = 3;
    private int doubled;
    {
        doubled = seed * 2;
    }
    private int total;
    public #cls<成员盒>(int start) {
        total = start + seed + doubled + staticBase;
    }
    public #cls<成员盒>() {
        this(10);
    }
    public int getTotal() {
        return total;
    }
    class Inner {
        private int base;
        Inner(int base) {
            this.base = base;
        }
        int value() {
            return base + seed;
        }
    }
    interface Greeter {
        int greet();
    }
    enum Kind {
        A(3), B(4);
        final int weight;
        Kind(int weight) {
            this.weight = weight;
        }
    }
    public int computeAll() {
        final int captured = 4;
        java.util.concurrent.Callable<Integer> anon =
            new java.util.concurrent.Callable<Integer>() {
                public Integer call() {
                    return captured + total;
                }
            };
        java.util.function.IntSupplier lambda =
            () -> captured + seed;
        Inner inner = new Inner(5);
        Kind kind = Kind.B;
        Greeter greeter = new Greeter() {
            public int greet() {
                return 9;
            }
        };
        try {
            return anon.call() + lambda.getAsInt() + inner.value()
                + kind.weight + greeter.greet();
        } catch (Exception e) {
            return -1;
        }
    }
    @end

    方法 总计() : 整数
        code return getTotal();
    结束 方法

    方法 计算() : 整数
        code return computeAll();
    结束 方法

    @静态
    方法 静态基() : 整数
        code return staticBase;
    结束 方法
结束 类

类 基盒
    @code
    protected int value = 10;
    public int baseValue() {
        return value;
    }
    @end

    方法 基值() : 整数
        code return baseValue();
    结束 方法
结束 类

类 子盒 : 基盒
    @code
    private int value = 32;
    public int childValue() {
        return value + super.value;
    }
    @end

    方法 子值() : 整数
        code return childValue();
    结束 方法
结束 类

类 主窗口
    @组件配置({内容="P7d 成员演示", 宽度=-1, 高度=-2}, 父布局=根布局)
    变量 状态框 : 文本框

    事件 主窗口:创建完毕()
        变量 分数 : 整数 = 运行Peer自检()
        变量 盒 : 成员盒 = 创建 成员盒()
        变量 总计值 : 整数 = 盒.总计()
        变量 计算值 : 整数 = 盒.计算()
        变量 计算值二 : 整数 = 盒.计算()
        变量 静态值 : 整数 = 成员盒.静态基()
        变量 子 : 子盒 = 创建 子盒()
        变量 子值结果 : 整数 = 子.子值()
        变量 基值结果 : 整数 = 子.基值()
        如果 分数 > 0 且 总计值 == 26 且 计算值 == 58 且 计算值二 == 58 且 静态值 == 7 且 子值结果 == 42 且 基值结果 == 10 则
            变量 通过行 : 文本 = [[TD-P7D PASS score=]] + 整数到文本(分数)
            通过行 = 通过行 + [[ total=26 compute=58 static=7 child=42 base=10]]
            显示问候(通过行)
        否则
            变量 失败行 : 文本 = [[TD-P7D FAIL score=]] + 整数到文本(分数)
            失败行 = 失败行 + [[ total=]] + 整数到文本(总计值)
            失败行 = 失败行 + [[ compute=]] + 整数到文本(计算值)
            失败行 = 失败行 + [[ compute2=]] + 整数到文本(计算值二)
            失败行 = 失败行 + [[ static=]] + 整数到文本(静态值)
            失败行 = 失败行 + [[ child=]] + 整数到文本(子值结果)
            失败行 = 失败行 + [[ base=]] + 整数到文本(基值结果)
            显示问候(失败行)
        结束 如果
    结束 事件
结束 类
