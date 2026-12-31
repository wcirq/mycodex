# Qt 授权与闭源发布核对

本项目目前只使用 Qt Core、Network、Sql、Widgets，采用动态链接方案，目标是在履行 LGPLv3 条件的前提下保留应用源码闭源。[Qt 官方说明](https://www.qt.io/development/open-source-lgpl-obligations)明确指出 LGPL 选项允许应用源码闭源，但须遵守许可证要求；[Qt 许可总览](https://doc.qt.io/qt-6/licensing.html)列有仅以 GPL 提供给开源用户的模块，未来加依赖时应逐项核对。[Qt SQL 许可页](https://doc.qt.io/qt-6/qtsql-index.html)列明该模块的 LGPLv3 选项。

正式分发前须核对所发 Qt 动态库、平台插件、SQL 驱动及其第三方依赖的具体版本与许可证；随包提供适用许可文本、版权声明、Qt 对应源码获取方式，并保证用户可替换或重新链接 LGPL 组件，不施加阻止调试该组件修改版本的限制。Qt 自身或所用 LGPL 组件若被修改，须履行对应源码义务。发布包还需在 Windows、deepin、Ubuntu 分别验证 Qt 插件加载与替换路径。

当前仓库未加入正式发行包、授权清单或法律审核结论。上述设计并不自动保证任意发布方式均可闭源；发布时应按实际依赖清单复核。
