# 一苇 macOS 品牌图标资产规范（唯一真源）

全仓严格仅维护 **2 类唯一图标资产**，禁止在代码中手绘替代图形：

1. **正式彩色品牌图标**：`Yiwei.icns`（Windows 对等资产 `shell/win/assets/yiwei_tray.ico`）
   - 用途：App Bundle 图标、Finder/Dock、所有窗口、弹窗与「关于一苇」页面。
   - 调用入口：必须经 `[YWMacIcon brandAppIconImage]` 加载（`isTemplate == NO`）。
2. **macOS 顶栏单色模板图标**：`ime_icon.pdf`（18×18 pt 透明底，由 `Yiwei.icns` 1024px 羽毛芦苇轮廓派生）
   - 用途：**仅限**状态栏按钮（`YWMacIcon statusBarImage...`）与构建期派生 `ime_icon.tiff`（18×18 @1x 72dpi + 36×36 @2x 144dpi 多分辨率透明单色模板，供 `Yiwei.app` `Info.plist` `tsInputMethodIconFileKey` 使用，避免 HIToolbox/TIS 将 `.pdf` 按 1x 栅格化发虚）。
   - 规范：无角标待机态设 `isTemplate = YES` 交系统自动浅/深反白；有角标态着纯黑/纯白实心轮廓叠色。

## 严禁混用红线

- 窗口 / 弹窗 / 关于页严禁调用 `[YWMacIcon statusBarImage...]` 或拉伸 `ime_icon.pdf`。
- 菜单栏待机态严禁使用非透明底实心图或彩色图标。
- `Yiwei.app` 打包须同时包含 `Yiwei.icns`、`ime_icon.pdf` 与构建期派生的 `ime_icon.tiff`；`YiweiTools.app` 打包须同时包含 `Yiwei.icns` 与 `ime_icon.pdf`。
