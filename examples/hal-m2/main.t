// P5c M2 平台自检（.t 最小形态）：创建完毕显示文本，并经
// 运行平台自检 原语启动 M2 线程（td_hal_m2_start，立即返回）。
// 结果只认一行日志：TD-M2 PASS <target_id>（logcat + test-log.txt），
// 失败为 TD-M2 FAIL <step> <code> + query 快照。
包名 示例.平台自检

@附加清单([[<meta-data android:name="aster.p5c.hal-m2" android:value="true"/>]])
类 主窗口
    @组件配置({内容="HAL M2 自检中", 宽度=-1, 高度=-2}, 父布局=根布局)
    变量 状态框: 文本框

    事件 主窗口:创建完毕()
        显示问候("HAL M2 自检中")
        运行平台自检()
    结束 事件
结束 类
