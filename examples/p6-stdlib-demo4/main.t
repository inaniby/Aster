// P6 第四段演示：62 文件程序（第 0/1 批 12 + 第 2 批进程序
// 30 + 第 3 批进程序 20；16 文件卡 AN-2/AN-9、1 文件卡
// 等待非任务调用未进程序）与
// 本文件双载体构建。屏幕判据全是纯 .t 真值：
//   total=42 变量长数组 整数[6*7] 长度头读回（第三段）；
//   field=42 @code 成员字段真存储（第三段）；
//   const=34 跨文件常量 17+8+9（第一段）；
//   b3=13 第 3 批常量 可扩展文本.包括开始和结束(1) +
//   可扩展文本.包括结束(4) + 可扩展文本.不包括开始和结束(8)
//   （UI样式/安卓_文本样式.t）。
// 程序内 @code 叶子（含成员方法体）仍是占位 trap（P7），
// 演示不调用它们，屏幕文本如实标注 placeholder=@code-leaves。
包名 示例.P6标准库演示四

@附加清单([[<meta-data android:name="aster.p6.stdlib-demo4" android:value="true"/>]])
类 主窗口四
    @组件配置({内容="P6 标准库演示四", 宽度=-1, 高度=-2}, 父布局=根布局)
    变量 状态框 : 文本框

    @code
    private static int counter;
    private int value;
    public static int javaTwice(int x) {
        return x * 2;
    }
    @end

    事件 主窗口四:创建完毕()
        变量 宽 : 整数 = 6
        变量 高 : 整数 = 7
        变量 像素 : 整数[宽 * 高]
        像素[41] = 42
        变量 合计 : 整数 = 像素.长度 + 像素[41] - 42
        counter = 40
        value = 2
        变量 字段和 : 整数 = counter + value
        变量 常量和 : 整数 = 对齐方式.居中 + 组件可视状态.隐藏 + 触摸手势.双击
        变量 三批和 : 整数 = 可扩展文本.包括开始和结束 + 可扩展文本.包括结束 + 可扩展文本.不包括开始和结束
        如果 合计 == 42 则
            如果 字段和 == 42 则
                如果 常量和 == 34 则
                    如果 三批和 == 13 则
                        显示问候("TD-P6B4 PASS total=42 field=42 const=34 b3=13 placeholder=@code-leaves")
                    否则
                        显示问候("TD-P6B4 FAIL b3")
                    结束 如果
                否则
                    显示问候("TD-P6B4 FAIL const")
                结束 如果
            否则
                显示问候("TD-P6B4 FAIL field")
            结束 如果
        否则
            显示问候("TD-P6B4 FAIL total")
        结束 如果
    结束 事件
结束 类
