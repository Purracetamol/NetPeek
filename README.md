# NetPeek

*AI生成项目*

一款面向 Windows 11 的极简、纯原生、超低后台占用网络监控托盘小工具（C++20 / Win32 / Direct2D / DWM Acrylic）。

## 核心特性

- **极低后台占用**：无主窗口、静态托盘图标、不轮询实时网速与波形图；平时仅以 30 秒低频读取内核 64 位流量计数器，弹窗关闭即释放绘图缓冲，无需管理员权限。
- **Win11 原生毛玻璃弹窗（Flyout）**：左键点击托盘图标原地弹出，圆角 + 亚克力材质，自动跟随系统深浅色；失焦或按 `Esc` 自动收起。
- **物理网卡链路详情（自动穿透 VPN/TUN）**：直接显示与 Windows「高级网络设置」一致的收发链接速度（Mbps/Gbps）、Wi-Fi 名称/世代/频段/信号强度（或有线状态）、物理网卡名称、IPv4/IPv6、默认网关与 DNS，点击任意条目一键复制。
- **一屏直出历史统计**：同屏展示今日 / 本周（周一至今）/ 本月（1 号至今）的下载、上传与总流量，自动汇总所有真实物理网卡并过滤虚拟网卡防重复计算。
- **纯绿色便携**：单文件 `NetPeek.exe`（静态链接 CRT，零外部依赖），所有每日统计记录原子写入程序同目录的 `netpeek_usage.tsv`（一年仅约 12 KB）。

## 项目结构

```text
NetPeek/
├── CMakeLists.txt
├── resources/
│   ├── app.manifest          # PerMonitorV2 DPI 感知与系统兼容性清单
│   └── NetPeek.rc            # 版本信息与清单嵌入
├── src/
│   ├── format_utils.h/.cpp   # 流量/链接速度格式化、虚拟网卡识别、本地日期工具
│   ├── net_info.h/.cpp       # IP Helper + 动态 WlanApi 物理网卡与链路详情读取
│   ├── traffic_store.h/.cpp  # 64 位增量累加、便携式 TSV 原子持久化、日/周/月聚合
│   ├── theme.h/.cpp          # Win11 深浅色感知与 Fluent 配色板
│   ├── flyout_window.h/.cpp  # Win11 圆角亚克力弹层 + Direct2D/DirectWrite 绘制
│   ├── tray_app.h/.cpp       # 托盘宿主、低频采样调度、右键菜单与开机自启
│   └── main.cpp              # WinMain 入口与单实例唤醒
└── tests/
    └── core_tests.cpp        # 核心算法与存储逻辑单元测试
```

## 本地构建与测试

需要安装 Visual Studio 2022（含 C++ 工具集与 Windows 10/11 SDK）以及 CMake 3.20+：

```powershell
# 在 Developer Command Prompt for VS 2022 中执行，或先调用 vcvars64.bat
cmake -S . -B build -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

构建完成后，单文件可执行程序位于 `build\NetPeek.exe`，直接复制到任意目录运行即可。

## 交互说明

- **左键点击托盘图标**：展开/收起统计小窗（点击外部或按 `Esc` 自动收起）。
- **点击弹窗内条目**：一键复制对应链接速度、IP、网关或 DNS。
- **右键点击托盘图标**：切换「开机自启」、打开程序目录、重置历史统计、退出。

## License

MIT
