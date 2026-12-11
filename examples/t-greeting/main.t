// P4 问候程序（.t 最小形态）：创建完毕事件调用 P4 载体原语显示问候文本，
// 布局记录给出内容与宽高（.t 编码：-1 填满、-2 包内容），附加权限与
// 附加清单（不带节点，默认 application）由 manifest 模块消费。
包名 示例.问候

@附加权限("android.permission.INTERNET")
@附加清单("<meta-data android:name=\"aster.p4.greeting\" android:value=\"true\"/>")
类 主窗口
    @组件配置({内容="你好 TieDirect", 宽度=-1, 高度=-2}, 父布局=根布局)
    变量 问候框: 文本框

    事件 主窗口:创建完毕()
        显示问候("你好 TieDirect")
    结束 事件
结束 类
