# DxfDwgThumb — Windows 资源管理器 DXF/DWG 缩略图扩展

在文件夹里直接看到 `.dxf` / `.dwg` 的图纸内容缩略图（类似 SolidWorks 显示模型预览），不需要打开 CAD，也不是独立查看器。

- 形态：单个原生 x64 COM DLL（`dist\DxfDwgThumb.dll`，约 9.8 MB，静态链接 C/C++ 运行库，不依赖 VC 运行库）。
- 语言：C++17，GDI+ 抗锯齿渲染，[libdxfrw](third_party/libdxfrw) 解析 DXF/DWG。
- 已安装：本机当前用户已安装并生效，注册在 `HKCU`（无需管理员权限、无需常驻进程，只在资源管理器请求缩略图时由系统 `prevhost.exe` 载入）。

## 使用

1. 打开含 DXF/DWG 的文件夹，资源管理器「查看」选 **大图标** 或 **超大图标**（中图标也可）。
2. 首次加载会渲染并写入缓存；之后命中缓存直接读取。
3. 新装了扩展后已打开的窗口按 `F5` 刷新；仍不显示时关闭窗口重开，或运行 `dist\install.bat`（会自动结束 `prevhost.exe` 让新 DLL 生效）。

> 详细信息/列表视图只显示系统图标，这是 Windows 的资源管理器行为；缩略图只在大图标、中图标、超大图标视图显示。

## 安装 / 卸载 / 拷到别的电脑

- 安装：双击 `dist\install.bat`（复制 DLL 到 `%LOCALAPPDATA%\DxfDwgThumb\`，注册 `HKCU\Software\Classes` 下 `.dxf` / `.dwg` 的缩略图处理器并通知 Shell 刷新）。支持 `--quiet` 跳过按任意键。
- 卸载：双击 `dist\uninstall.bat`，移除注册表项和 `%LOCALAPPDATA%\DxfDwgThumb`。
- 迁移到另一台电脑：复制整个 `dist` 文件夹（至少 `DxfDwgThumb.dll`、`install.bat`、`uninstall.bat`、`licenses`），运行 `install.bat` 即可，无需管理员权限。
- 卸载后资源管理器可能因系统缩略图缓存短暂仍显示旧图，刷新文件夹或重启资源管理器后恢复原图标。

## 验证结果

- 用户目录 `...\钣金\dxf\铝合金单色CoreXY单色\3MM` 下 10 个真实 DXF（`$ACADVER AC1015`，`ANSI_936`）在资源管理器大图标视图中全部显示图纸缩略图。
- libdxfrw 内置 DWG 样本（AC1012 / AC1015 / AC1021 / AC1027 / AC1032 等）在资源管理器中同样显示缩略图。
- 损坏或不含可渲染几何的文件由 Shell 优雅返回失败，资源管理器回退为文件图标，不崩溃。
- 实测（本机）：单文件解析通常几毫秒；256px 渲染约 10–50 ms；进程内首次调用因 GDI+ 初始化约 150–290 ms；直接 COM 冷渲染（含进程启动）约 60 ms，缓存命中约 30 ms；Shell 调用含系统开销约 125–250 ms/次。22 个缓存 PNG 合计约 0.13 MB。

## 支持范围

- 解析：DXF（ASCII，支持 ANSI_936、UTF-8、UHC 等编码；实测 AC1015 图纸）与 DWG（实测 AC1012 / AC1014 / AC1015 / AC1018 / AC1021 / AC1027 / AC1032 样本）；上游 libdxfrw 面向 R12–2018 版本。
- 图元：直线、圆、圆弧、椭圆、LWPOLYLINE / POLYLINE（含 bulge）、SPLINE、SOLID / TRACE / 3DFACE、TEXT / MTEXT、INSERT（块、阵列、嵌套）、LEADER、HATCH、标注匿名块。
- 样式：图层开关/冻结、ACI 颜色与真彩色、线型（含点划线）、线宽、ByLayer / ByBlock；图面取模型空间，模型空间为空时回退图纸空间。
- 渲染：离线自包含，不调用 AutoCAD；暖白图纸背景 + 抗锯齿深色墨线，输出 32bpp DIB（`WTSAT_RGB`），支持 Shell 请求的 16–1024 px。

## 已知限制

- 文字使用系统字体（Microsoft YaHei UI → Arial）近似排版，不解析 CAD 的 SHX 字体文件，字宽/字高与 AutoCAD 不会逐像素一致。
- 三维实体（ACIS）、外部参照（XREF）、光栅图像、代理对象等不参与渲染；只显示可解析的二维几何。
- 仅含 `MPOLYGON` 的极罕见 DWG 目前可能无输出并回退系统图标。
- 旧代码页 Big5 的部分文本样本可能乱码（简体中文 ANSI_936 与 UTF-8/韩文 UHC 已验证正常）。
- 单文件上限 128 MB；极大或极复杂的图纸首次渲染会变慢，超量几何会按上限截断（最多约 14 万条线段 / 2.4 万个填充）。

## 缓存

- 位置：`%LOCALAPPDATA%\DxfDwgThumb\cache\<key>.png`，可随时删除，下次访问自动重建。
- key 含版本、请求像素尺寸、规范化路径、文件大小与修改时间（无路径时用内容哈希），文件改动后自动失效。
- 自动维护：超过 4000 个时保留最新 3000 个；超过 75 天未访问的删除。
- 写入采用临时文件 + 原子替换，多进程并发读取安全。

## 目录结构

```
dist/                     可直接使用的成品
  DxfDwgThumb.dll         已编译的 x64 扩展
  install.bat             当前用户安装
  uninstall.bat           当前用户卸载
  licenses/               GPL-2.0 与 Unicode-3.0 许可证文本
src/DxfDwgThumb/          扩展源码（GPL-2.0-or-later）
  cad_document.h          图元与文档数据结构
  cad_parser.cpp          libdxfrw 解析适配（DXF/DWG → 文档）
  cad_render.h / .cpp     几何展开、自动取景、GDI+ 渲染、PNG 缓存读写
  com_provider.cpp        IThumbnailProvider (+ IInitializeWithStream/File/Item)、
                          工厂、HKCU 注册/备份/恢复、PNG 缓存、DllMain 与导出
tests/                    开发验证用命令行工具
  test_render.cpp         直接渲染为 PNG，打印 parse/render 耗时
  test_shell.cpp          经 Shell IShellItemImageFactory 或直接 COM 取缩略图
  probe_dwg.cpp           打印 libdxfrw 诊断信息
third_party/libdxfrw/     libdxfrw master 源码（GPL-2.0-or-later）及许可证
scripts/build.ps1         从源码重建 dist\DxfDwgThumb.dll
```

## 从源码重建

需要 64 位 MinGW-w64 GCC 工具链（`g++`、`ar`、`strip`；本成品使用 w64devkit x64 / GCC 16.2.0 构建）。在 PowerShell 7 中运行：

```powershell
# 先把 g++ 所在目录加入 PATH，或显式指定：
.\scripts\build.ps1 -GxxPath 'C:\w64devkit\bin\g++.exe'
```

脚本会先按 `third_party/libdxfrw/libdxfrw_sources.cmake` 编译 `libdxfrw_master.a` 到 `build\`（已有归档则跳过），再编译 3 个应用源文件并静态链接生成 `dist\DxfDwgThumb.dll`，最后 `strip --strip-all`。

第三方源码中有一处 MinGW 兼容补丁：`third_party/libdxfrw/src/intern/dxfnumber.h` 把 MSVC 专有的 `_strtoll_l` 改为等价的 `static_cast<long long>(_strtoi64_l(text, end, 10, m_locale))`。

测试程序重建（可选）：

```powershell
g++ -std=c++17 -O2 -municode -DNOMINMAX -DWIN32_LEAN_AND_MEAN -DUNICODE -D_UNICODE `
  -I third_party\libdxfrw\src -I third_party\libdxfrw\src\intern -I src\DxfDwgThumb `
  tests\test_shell.cpp -o build\test_shell.exe -static `
  -lole32 -luuid -lshell32 -luser32 -lgdi32 -lcomctl32
```

## 注册表与兼容性

- CLSID：`{5DA52D20-C3B3-4BB5-8B04-AFF5C17FE315}`（ThreadingModel = Apartment）
- 缩略图处理器 GUID：`{E357FCCD-A995-4576-B01F-234630154E96}`
- 注册位置：`HKCU\Software\Classes\CLSID\{5DA52D20-...}\InprocServer32`、`HKCU\Software\Classes\.dxf\ShellEx\{E357FCCD-...}`、`HKCU\Software\Classes\.dwg\ShellEx\{E357FCCD-...}`
- 安装前已有的默认缩略图处理器备份到 `HKCU\Software\DxfDwgThumb\Backup`，卸载时恢复。

## 许可证

- 本项目源码：GPL-2.0-or-later（各源文件头部带 SPDX 标识），许可证全文见 `dist\licenses\GPL-2.0.txt`。
- libdxfrw：GPL-2.0-or-later，源码见 `third_party/libdxfrw`；其 Unicode 数据文件附带 Unicode License V3（`dist\licenses\Unicode-3.0.txt`）。
- 向他人分发 DLL 时，请同时提供本目录的完整源码。