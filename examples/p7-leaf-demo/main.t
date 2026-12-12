// P7b 单行 code 叶子降解演示：叶子真降解为 peer 类 DEX 方法体，
// native 侧经 JNI 胶水调用，屏显只认真值。
//   颜色工具（静态叶子）：取红/取绿/取蓝/合成颜色/文本长度，
//     颜色 0xFF112233 的分量为 17/34/51，合成回 -15654349，
//     文本 [[Aster]] 长度 5。
//   计数器（实例叶子 + .t 方法转发 + Java 字段）：
//     设置Java值/Java值加 是单行叶子（读写 @code 字段 javaValue），
//     增加/取值 是 .t 方法经 peer native 转发。
// 创建完毕事件先跑 运行Peer自检（peer 按需生成：两类都含降解
// 叶子，无需 --peer-class），再直接调用静态叶子核对真值；
// 全部吻合才显示 TD-P7B PASS 行。自检 score=416 口径：
// 颜色工具 create+5 叶子+release=7 checks，计数器
// create+accessor+Java 字段+2 转发+2 叶子+release+dead=9
// checks，转发返回值和 sum=4（增加(2)=2、取值=2；accessor
// 往返 set 40/get 40 后恢复原值 0，探针不污染字段——首轮真机
// 未恢复，转发返回 42/42、score=8416 而 FAIL），
// score=sum*100+checks=416。FAIL 时屏显与 test-log 都带实际值。
包名 示例.P7叶子演示

@附加清单([[<meta-data android:name="aster.p7.leaf-demo" android:value="true"/>]])
类 颜色工具
    @静态
    方法 取红(颜色 : 整数) : 整数
        code return android.graphics.Color.red(#颜色);
    结束 方法

    @静态
    方法 取绿(颜色 : 整数) : 整数
        code return android.graphics.Color.green(#颜色);
    结束 方法

    @静态
    方法 取蓝(颜色 : 整数) : 整数
        code return android.graphics.Color.blue(#颜色);
    结束 方法

    @静态
    方法 合成颜色(红 : 整数, 绿 : 整数, 蓝 : 整数) : 整数
        code return android.graphics.Color.rgb(#红, #绿, #蓝);
    结束 方法

    @静态
    方法 文本长度(内容 : 文本) : 整数
        code return #内容.length();
    结束 方法
结束 类

类 计数器
    变量 值 : 整数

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

    方法 设置Java值(新值 : 整数)
        code javaValue = #新值;
    结束 方法

    方法 Java值加(增量 : 整数) : 整数
        code return javaValue + #增量;
    结束 方法
结束 类

类 主窗口
    @组件配置({内容="P7b 叶子演示", 宽度=-1, 高度=-2}, 父布局=根布局)
    变量 状态框 : 文本框

    事件 主窗口:创建完毕()
        变量 分数 : 整数 = 运行Peer自检()
        变量 红 : 整数 = 颜色工具.取红(-15654349)
        变量 绿 : 整数 = 颜色工具.取绿(-15654349)
        变量 蓝 : 整数 = 颜色工具.取蓝(-15654349)
        变量 合成 : 整数 = 颜色工具.合成颜色(17, 34, 51)
        变量 长 : 整数 = 颜色工具.文本长度([[Aster]])
        如果 分数 == 416 且 红 == 17 且 绿 == 34 且 蓝 == 51 且 合成 == -15654349 且 长 == 5 则
            显示问候([[TD-P7B PASS score=416 red=17 green=34 blue=51 len=5]])
        否则
            显示问候([[TD-P7B FAIL score=]] + 整数到文本(分数) + [[ red=]] + 整数到文本(红) + [[ green=]] + 整数到文本(绿) + [[ blue=]] + 整数到文本(蓝) + [[ rgb=]] + 整数到文本(合成) + [[ len=]] + 整数到文本(长))
        结束 如果
    结束 事件
结束 类
