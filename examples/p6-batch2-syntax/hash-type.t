包名 示例.哈希类型
类 集合<模板类型1>
    方法 试(成员 : 模板类型1[]) : 集合<模板类型1>
        @code
        #ncls<集合<模板类型1>> list = new #ncls<集合<模板类型1>>();
        java.util.Vector<#ncls<模板类型1>> v = new java.util.Vector<>(#成员.length);
        for (#ncls<模板类型1> el : #成员) {
            list = list;
        }
        return list;
        @end
    结束 方法
    方法 建() : 对象
        code return new #ncls<集合<模板类型1>>();
    结束 方法
    方法 转() : 对象
        code return (#cls<集合<模板类型1>>) #this;
    结束 方法
    方法 新建(类型 : 变体型) : 对象
        code return new #类型();
    结束 方法
结束 类
