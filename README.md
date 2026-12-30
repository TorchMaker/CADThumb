# DxfDwgThumb — Windows 资源管理器 DXF/DWG/STL/STEP 缩略图扩展

在文件夹里直接看到 `.dxf` / `.dwg` / `.stl` / `.step` / `.stp` 的内容缩略图（类似 SolidWorks 显示模型预览），不需要打开 CAD/切片/建模软件，也不是独立查看器。

- 形态：单个原生 x64 COM DLL（`dist\DxfDwgThumb.dll`，5,405,184 字节≈5.15 MB，静态链接 C/C++ 运行库，不依赖 VC 运行库）。
- 语言：C++17，GDI+ 抗锯齿渲染；[libdxfrw](third_party/libdxfrw) 解析 DXF/DWG，内置 STL/STEP 解析器。
- 已安装：本机当前用户已安装并生效，注册在 `HKCU`（无需管理员权限、无需常驻进程，只在资源管理器请求缩略图时由系统 `prevhost.exe` 载入）。

## 使用

1. 打开含 DXF/DWG/STL/STEP 的文件夹，资源管理器「查看」选 **大图标** 或 **超大图标**（中图标也可）。
2. 首次加载会渲染并写入缓存；之后命中缓存直接读取。
3. 新装了扩展后已打开的窗口按 `F5` 刷新；仍不显示时关闭窗口重开，或运行 `dist\install.bat`（会自动结束 `prevhost.exe` 让新 DLL 生效）。

> 详细信息/列表视图只显示系统图标，这是 Windows 的资源管理器行为；缩略图只在大图标、中图标、超大图标视图显示。

## 安装 / 卸载 / 拷到别的电脑

- 安装：双击 `dist\install.bat`（复制 DLL 到 `%LOCALAPPDATA%\DxfDwgThumb\`，注册 `HKCU\Software\Classes` 下 `.dxf` / `.dwg` / `.stl` / `.step` / `.stp` 的缩略图处理器并通知 Shell 刷新）。支持 `--quiet` 跳过按任意键。
- 卸载：双击 `dist\uninstall.bat`，移除注册表项和 `%LOCALAPPDATA%\DxfDwgThumb`。
- 迁移到另一台电脑：复制整个 `dist` 文件夹（至少 `DxfDwgThumb.dll`、`install.bat`、`uninstall.bat`、`licenses`），运行 `install.bat` 即可，无需管理员权限。
- 卸载后资源管理器可能因系统缩略图缓存短暂仍显示旧图，刷新文件夹或重启资源管理器后恢复原图标。

## 验证结果

- 用户目录 `...\钣金\dxf\铝合金单色CoreXY单色\3MM` 下 10 个真实 DXF（`$ACADVER AC1015`，`ANSI_936`）在资源管理器大图标视图中全部显示图纸缩略图，修复后的连线正常。
- libdxfrw 内置 DWG 样本（AC1012 / AC1015 / AC1021 / AC1027 / AC1032 等）在资源管理器中同样显示缩略图。
- 真实 STL：`...\40线轨版\STL` 19 个与 `...\CNC` 2 个，共 21 个 `.STL`（二进制，1,680–24,236 三角面）全部渲染成功；资源管理器 `打印件` 文件夹大图标视图中 STL 均显示蓝灰色着色立体图。
- 真实 STEP/STP：`...\40线轨版\CNC` 4 个 STEP、`...\尺寸\F1000\CNC` 9 个 STEP（含 3,017,956 字节的 `打印头固定CNC一版.STEP`）全部渲染为与 STL 相同的蓝灰色着色实体；批量测试 `SY-800` 目录下全部 208 个 STEP/STP，206 个有效文件全部成功三角化并渲染（0 个回退线框），2 个 131/134 字节的占位文件按预期返回失败；另抽样 ERCF `5mm_Split_Coupler.step` 及 `...\客户\骰子\空白` 8 个 `.STP` 均成功。
- 上述 13 个 CNC STEP、206 个有效 STEP 以及 COM/Shell 回归测试的 STL、DXF 均成功，0 失败。
- ASCII STL 合成样本（4 三角面）解析渲染正常。
- 256px 实测：13 个 CNC STEP 解析 3–15 ms（3 MB 大文件约 0.4–0.5 s），渲染 20–84 ms；大文件 256px 渲染约 80–120 ms；STL 解析 0.2–1.8 ms、渲染约 13–135 ms。直接 COM 与 Shell API 调用 STEP/磁铁/钢珠/STL/DXF 均返回 `S_OK`、256×256 着色缩略图（单文件首次含解析渲染约 30–550 ms，缓存命中约 30 ms）；已清理系统缩略图缓存并重启资源管理器使新缩略图生效。
- 损坏、空文件或不含可渲染几何的文件由 Shell 优雅返回失败，资源管理器回退为文件图标，不崩溃。

## 支持范围

### DXF / DWG

- 解析：DXF（ASCII，支持 ANSI_936、UTF-8、UHC 等编码；实测 AC1015 图纸）与 DWG（实测 AC1012 / AC1014 / AC1015 / AC1018 / AC1021 / AC1027 / AC1032 样本）；上游 libdxfrw 面向 R12–2018 版本。
- 图元：直线、圆、圆弧、椭圆、LWPOLYLINE / POLYLINE（含 bulge）、SPLINE、SOLID / TRACE / 3DFACE、TEXT / MTEXT、INSERT（块、阵列、嵌套）、LEADER、HATCH、标注匿名块。
- 样式：图层开关/冻结、ACI 颜色与真彩色、线型（含点划线）、线宽、ByLayer / ByBlock；图面取模型空间，模型空间为空时回退图纸空间。
- 渲染：离线自包含，不调用 AutoCAD；暖白图纸背景 + 抗锯齿深色墨线，输出 32bpp DIB（`WTSAT_RGB`），支持 Shell 请求的 16–1024 px。

### STL

- 格式：二进制 STL 与 ASCII STL 自动识别。
- 解析：最多保留 250,000 个有效三角面；超出时按均匀步长抽样并标记截断，过滤零面积/非有限坐标三角面。
- 渲染：软件 z-buffer 正交等轴测着色（2× 超采样），钢蓝色材质、双光源与高光、双面法线；暖白纸背景与边框和 DXF 缩略图一致。

### STEP / STP

- 格式：ISO-10303-21（AP203/AP214/AP242 等）DATA 段通用解析，不依赖特定 CAD 厂商。
- 几何：读取 `ADVANCED_FACE` / `FACE_OUTER_BOUND` / `FACE_BOUND` / `EDGE_LOOP` / `ORIENTED_EDGE` / `EDGE_CURVE`，把 B-rep 面三角化为实体网格：`PLANE` 面按带孔多边形（耳切法）三角化；`CYLINDRICAL_SURFACE` / `CONICAL_SURFACE` 按参数域网格细分；只含 `VERTEX_LOOP` 的完整 `SPHERICAL_SURFACE` 按经纬球生成网格。平面环会按面尺寸自适应简化（阈值约为面最大尺寸的 0.05%，仅剔除亚像素冗余点），大型多孔板（如 363 个孔的底板）仍保持快速。
- 边曲线：提取每条 `EDGE_CURVE` 并采样为三维折线作为回退线框；支持 `LINE`、`CIRCLE`、`ELLIPSE`、`POLYLINE`、`TRIMMED_CURVE`、`SURFACE_CURVE` / `SEAM_CURVE` 包装曲线、`BEZIER_CURVE`、`B_SPLINE_CURVE_WITH_KNOTS`，以及 complex 实体中的 `B_SPLINE_CURVE` + `B_SPLINE_CURVE_WITH_KNOTS` + `RATIONAL_B_SPLINE_CURVE`；支持 `AXIS2_PLACEMENT_3D`、`VERTEX_POINT`、`CARTESIAN_POINT`、`DIRECTION`、`VECTOR` 引用。
- 上限：30,000 条曲线 / 1,500,000 个采样点 / 300,000 个三角面；超出部分截断。
- 渲染：与 STL 共用软件 z-buffer 正交等轴测实体着色（钢蓝色材质、双光源、双面法线、2× 超采样）；仅当整份模型没有任何成功三角化的面时，才回退为旧版 GDI+ 线框。

## 已知限制

- 文字使用系统字体（Microsoft YaHei UI → Arial）近似排版，不解析 CAD 的 SHX 字体文件，字宽/字高与 AutoCAD 不会逐像素一致。
- DXF/DWG 三维实体（ACIS）、外部参照（XREF）、光栅图像、代理对象等不参与渲染；只显示可解析的二维几何。
- 仅含 `MPOLYGON` 的极罕见 DWG 目前可能无输出并回退系统图标。
- 旧代码页 Big5 的部分文本样本可能乱码（简体中文 ANSI_936 与 UTF-8/韩文 UHC 已验证正常）。
- STEP 目前实体化支持平面、圆柱面、圆锥面与完整球面；B 样条曲面、环面等未支持曲面会被跳过（可能在该处留下空洞），若整份文件只有未支持曲面则回退为线框预览；不解析装配级变换（`MAPPED_ITEM` / `ITEM_DEFINED_TRANSFORMATION`），带装配位移的 STEP 可能各零件在原位重叠。带螺旋/螺纹的 B 样条曲面文件（如 ERCF `5mm_Split_Coupler`）螺纹区域细节不完整。
- 单文件上限 128 MB；极大或极复杂的图纸/模型首次渲染会变慢，超量几何会按上限截断（DXF/DWG 最多约 14 万条线段 / 2.4 万个填充，STL 25 万三角面，STEP 3 万条曲线 / 30 万三角面）。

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
  model_document.h        STL/STEP 模型数据结构（三角面 / 3D 曲线）
  model_parser.cpp        STL（二进制+ASCII）与 STEP（ISO-10303-21 DATA、B-rep 面三角化）解析器
  model_render.h / .cpp   STL/STEP 着色 z-buffer 渲染、STEP 线框回退渲染
  DxfDwgThumb.def         MSVC 链接导出表（DllGetClassObject 等 4 个入口）
  com_provider.cpp        IThumbnailProvider (+ IInitializeWithStream/File/Item)、
                          工厂、HKCU 注册/备份/恢复、PNG 缓存、DllMain 与导出
tests/                    开发验证用命令行工具
  test_render.cpp         解析 DXF/DWG/STL/STEP 并渲染为 PNG，打印耗时
  test_model.cpp          轻量 STL/STEP 解析渲染测试工具（不链接 libdxfrw）
  test_shell.cpp          经 Shell IShellItemImageFactory 或直接 COM 取缩略图
  probe_dwg.cpp           打印 libdxfrw 诊断信息
third_party/libdxfrw/     libdxfrw master 源码（GPL-2.0-or-later）及许可证
scripts/build.ps1         从源码重建 dist\DxfDwgThumb.dll
```

## 从源码重建

当前 `dist\DxfDwgThumb.dll` 使用 MSVC x64 构建（Visual Studio 18 Community，`cl` 19.51.36257，Windows SDK 10.0.26100.0；`/std:c++17 /O2 /MT /GL /Gy /Gw`，libdxfrw 全量静态归档后 `/LTCG /OPT:REF /OPT:ICF` 链接，导出由 `src\DxfDwgThumb\DxfDwgThumb.def` 控制），成品 5,405,184 字节。

`scripts\build.ps1` 是 64 位 MinGW-w64 GCC 构建路径（已补入 `model_parser.cpp`、`model_render.cpp`；本轮成品由 MSVC 编译，未用 MinGW 重新验证）。在 PowerShell 7 中运行：

```powershell
# 先把 g++ 所在目录加入 PATH，或显式指定：
.\scripts\build.ps1 -GxxPath 'C:\w64devkit\bin\g++.exe'
```

脚本会先按 `third_party/libdxfrw/libdxfrw_sources.cmake` 编译 `libdxfrw_master.a` 到 `build\`（已有归档则跳过），再编译 5 个应用源文件并静态链接生成 `dist\DxfDwgThumb.dll`，最后 `strip --strip-all`。

第三方源码中有一处 MinGW 兼容补丁：`third_party/libdxfrw/src/intern/dxfnumber.h` 把 MSVC 专有的 `_strtoll_l` 改为等价的 `static_cast<long long>(_strtoi64_l(text, end, 10, m_locale))`。

测试程序（可选）：`tests\test_model.cpp` 只依赖 `model_parser.cpp` 和 `model_render.cpp`，MSVC 下可直接编译成独立 exe（使用时需补 `cad::InitGraphics` 的 GDI+ 启动桩）；`tests\test_render.cpp` 链接 libdxfrw 归档后支持 5 种格式；`tests\test_shell.cpp` 用 `--direct` 走 COM 直调，不带参数走 Shell API。

## 注册表与兼容性

- CLSID：`{5DA52D20-C3B3-4BB5-8B04-AFF5C17FE315}`（ThreadingModel = Apartment）
- 缩略图处理器 GUID：`{E357FCCD-A995-4576-B01F-234630154E96}`
- 注册位置：`HKCU\Software\Classes\CLSID\{5DA52D20-...}\InprocServer32`、`HKCU\Software\Classes\{.dxf,.dwg,.stl,.step,.stp}\ShellEx\{E357FCCD-A995-4576-B01F-234630154E96}`
- 安装前已有的默认缩略图处理器按扩展名逐一备份到 `HKCU\Software\DxfDwgThumb\Backup`，卸载时恢复。

## 许可证

- 本项目源码：GPL-2.0-or-later（各源文件头部带 SPDX 标识），许可证全文见 `dist\licenses\GPL-2.0.txt`。
- libdxfrw：GPL-2.0-or-later，源码见 `third_party/libdxfrw`；其 Unicode 数据文件附带 Unicode License V3（`dist\licenses\Unicode-3.0.txt`）。
- 向他人分发 DLL 时，请同时提供本目录的完整源码。