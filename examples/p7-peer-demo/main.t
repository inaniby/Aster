// P7a peer 骨架演示：两个代表类生成 DEX peer 类。
//   计数器：无 Java 父类（peer extends Object），.t 字段 值 +
//     @code Java 字段 javaValue + .t 方法 增加/取值 经 peer
//     native 方法转发回 .t 方法体。
//   消息处理器：@后缀代码 extends android.os.Handler（真父类），
//     .t 字段 已处理 + 方法 处理。
// 创建完毕事件调用 运行Peer自检 原语：native 侧创建 peer、
// accessor 往返（set 40/get 40 后恢复原值 0，探针不污染字段；
// P7b 真机修复前未恢复、score 口径含 40）、Java 字段 JNI 往返
// （set 7 后恢复）、经 peer 调用 .t 方法（参数 2：增加 0+2=2、
// 取值 2、处理 0+2=2，sum=6）、Handler 可赋值检查、显式
// release 后句柄读回 0 且转发 accessor 返回 0。checks=13，
// score = 6*100+13 = 613。屏幕判据只认这个真值；FAIL 带实际值。
包名 示例.P7Peer演示

@附加清单([[<meta-data android:name="aster.p7.peer-demo" android:value="true"/>]])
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
结束 类

@后缀代码("extends android.os.Handler")
类 消息处理器
    变量 已处理 : 整数

    方法 处理(增量 : 整数) : 整数
        已处理 = 已处理 + 增量
        返回 已处理
    结束 方法
结束 类

类 主窗口
    @组件配置({内容="P7a peer 演示", 宽度=-1, 高度=-2}, 父布局=根布局)
    变量 状态框 : 文本框

    事件 主窗口:创建完毕()
        变量 分数 : 整数 = 运行Peer自检()
        如果 分数 == 613 则
            显示问候([[TD-P7A PASS score=613 peer=2+2+2 checks=13]])
        否则
            显示问候([[TD-P7A FAIL score=]] + 整数到文本(分数))
        结束 如果
    结束 事件
结束 类
