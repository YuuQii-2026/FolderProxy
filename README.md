# FolderProxy

Windows 10/11 x64 原生 C++17 设置窗口与后台服务（MSVC 2022 `/MT` 静态编译），配合 **Mihomo v1.19.34** 与 **Wintun 0.14.1** 实现**按目录（进程路径正则）与域名精准分流 + WFP 严格防泄漏保护**。控制程序不依赖 Electron、WebView、Python 或 .NET 运行时。

> 注意：配置生成与 Mihomo 校验已通过本地自测；尚未在完整提升权限环境下完成所有场景的 WFP 安装、内核崩溃及重启阶段外部抓包验收，使用前请按下方验收步骤先准备离线恢复方案。

## 核心特性

- **按目录自动代理**：目录规则编译为大小写不敏感的 `PROCESS-PATH-REGEX`，匹配完整目录边界及所有子目录，无需轮询枚举进程，目录内新增程序自动生效。
- **可排序的策略表**：每条配置可选代理、直连或拦截；文件夹、域名及子域名、域名关键词、IP/网段/端口放在同一条件表中，任一条件命中即可。配置从上到下匹配，首条命中后执行，支持拖动排序与上移/下移。直连白名单放在最上方即可优先于其他配置。
- **每条代理配置的专属节点**：各配置可分别选择不同节点，排序后节点跟随配置；节点失效不会回退直连或换到其他节点。默认节点用于旧配置和通用 DNS。
- **多个订阅和本地节点文件**：来源管理支持多个 HTTPS Clash/Mihomo 订阅及 YAML/JSON 节点文件，统一提供节点选择。来源与节点分开标识，同名节点不会混淆；文件内容以加密快照保存，运行和开机不依赖原文件可用。
- **WFP 持久 + 启动期防泄漏保护**：后台 Windows 服务（`LocalSystem`）以 Job Object 托管 `mihomo.exe`，并通过 Windows Filtering Platform (WFP) 持久/启动期策略将应用外网出口约束到本程序 TUN 接口，避免代理异常时静默退回物理直连。
- **本地 DPAPI 加密与最小权限 ACL**：订阅链接、节点缓存与设置均以 Windows DPAPI 加密保存，不写入源码；安装后数据目录（`%ProgramData%\FolderProxy`）ACL 仅限 SYSTEM 与管理员读写。
- **轻量原生 Win32 界面与托盘常驻**：支持系统高 DPI 缩放、关闭隐藏至系统托盘（绿/红状态指示灯）、一键重启服务与安全卸载恢复联网。

## 使用说明

1. 通过下方脚本构建完成后，保留 `dist/` 内所有文件（`FolderProxy.exe`、`mihomo.exe`、`wintun.dll`、`licenses/`）在同一目录，以管理员权限打开 `dist/FolderProxy.exe`。打开设置窗口本身不会安装服务或更改网络规则。
2. 点击“管理来源”，填写来源名称，选择 HTTPS 订阅或节点文件；可用“选择文件”直接导入。点击“读取并新增”可逐个添加多个来源；选中原来源后可“读取并更新选中来源”。支持含内联 `proxies:` 的 Clash/Mihomo YAML 或 JSON 文件。
3. 选择默认节点，新增配置，设定动作及专属节点。在同一条件表中添加文件夹、域名及子域名、域名关键词或“IP / 网段 / 端口”（输入区可每行一个批量添加，双击条件可修改）。拖动配置调整优先级，点击“保存并应用”完成校验并更新服务。
4. 若本机同时运行了 Clash Verge / `verge-mihomo` 或其他 Clash/Mihomo 客户端，请先关闭其 TUN 与开机自启并退出代理内核，避免两套 TUN 同时争抢路由；本程序检测到其他常见内核时会拒绝安装。
5. 点击“安装并启用”，阅读弹窗提示后确认。程序会安装自动启动的 `FolderProxy` Windows 服务并注册持久/启动期 WFP 过滤规则（服务位于 `%ProgramFiles%\FolderProxy`，配置与日志位于 `%ProgramData%\FolderProxy`，安装前暂存目录为 `%LocalAppData%\FolderProxy\staging`）。
6. 后续修改配置或来源均需点击“保存并应用”。“刷新全部”会重新下载所有订阅、重新读取所有节点文件并应用；任一来源读取或校验失败，已保存配置会保留。关闭窗口会收进系统托盘，右键菜单可重启服务、恢复联网并卸载服务，或仅退出界面（退出界面不影响后台服务）。

## 规则行为

- 文件夹必须是本地磁盘完整路径，不能带逗号；若联网子进程位于目录之外，需额外添加其目录。
- 域名后缀（如 `example.com`）自动包含子域名；支持 ASCII 与 Punycode，不要输入协议头、端口或 `*`。
- IP 条件支持 IPv4、IPv6、CIDR 网段及指定端口，例如 `203.0.113.10`、`203.0.113.0/24`、`2001:db8::/32`、`203.0.113.10:8443`、`[2001:db8::1]:443`。不填端口匹配该 IP/网段的全部端口；填写端口只匹配该目标端口。
- IP 条件也可粘贴 `http://203.0.113.10:8443/` 这样的完整链接，匹配 IP 与端口，路径和查询参数不参与匹配；HTTP/HTTPS 未指定端口时分别按 80/443。该输入要求链接的主机是 IP；普通域名请使用域名条件。要让指定服务优先直连，可建立直连配置，添加 `203.0.113.10:8443`，并放到相关代理配置上方；代理或拦截同样通过配置动作选择。
- 配置内多个条件按“或”组合：添加文件夹与域名表示其中任一个命中即执行该动作，并不要求同时满足。未命中任何配置时由内核直连。
- 旧版配置会迁移为一条代理配置并沿用默认节点。旧订阅来源保留节点标识；来源重命名不改变已选节点。删除来源或刷新后节点消失时，保存会报错并要求重选，不会静默改选。
- “直连”白名单只在内核运行时生效；内核停止、崩溃或开机未就绪期间仍按原约定阻断整机外网。
- 强制代理组仅包含选定节点（无 `DIRECT`），每条代理规则后紧跟相同条件的 `REJECT`，防止 UDP 不支持时回落直连。
- 通用 DNS 使用经代理的 DoH（`1.1.1.1`），节点主机名引导解析使用固定 IP DoH。
- 订阅仅提取内联 `proxies` 节点，不导入第三方分流规则、监听器或外部 `proxy-providers`（不支持纯链接/Base64 订阅）。

> 域名识别依赖 TUN DNS 映射与 HTTP/TLS/QUIC 嗅探；对于硬编码 IP、ECH 或自建加密 DNS 的客户端，建议优先使用**文件夹规则**。

## 严格保护机制与恢复联网

- 运行期 WFP 规则限制应用外网连接仅能经本程序 TUN，仅安装目录中的 `mihomo.exe` 与系统 DHCP 请求允许经物理接口出网，本机回环保留。
- 服务停止或内核异常重启期间仍保留外网阻断；**只有显式执行“恢复联网并卸载服务”才会删除本程序注册的 WFP 过滤对象并恢复普通直连**。
- 若设置窗口无法打开，可通过管理员命令行执行恢复（不会删除其他软件防火墙规则）：

```powershell
& "$env:ProgramFiles\FolderProxy\FolderProxy.exe" --recover
```

只读诊断（查看服务状态、TUN LUID 及 8 个 WFP 过滤对象）：

```powershell
& "$env:ProgramFiles\FolderProxy\FolderProxy.exe" --diagnose "$env:ProgramData\FolderProxy\diagnostics.txt"
```

## 从源码构建

> 环境要求：Windows 10/11 x64、Visual Studio 2022（C++ 桌面开发工具链与 Windows SDK 10.0+）。

```powershell
# 1. 下载并校验固定 SHA-256 版本的第三方依赖（Mihomo v1.19.34、yaml-cpp 0.8.0、Wintun 0.14.1）
.\scripts\fetch-deps.ps1

# 2. 使用 MSVC 2022 静态编译 dist\FolderProxy.exe
.\scripts\build.ps1

# 3. 运行离线配置与规则自测（不更改系统网络）
$test = Start-Process .\dist\FolderProxy.exe -ArgumentList '--self-test', '.\build\self-test.txt' -WindowStyle Hidden -Wait -PassThru
$test.ExitCode
Get-Content .\build\self-test.txt
```

界面预览模式（仅检查布局，不更改网络或安装服务）：

```powershell
.\dist\FolderProxy.exe --preview .\build\ui-preview
```

## 开源许可与第三方声明

- `FolderProxy` 自身 C++ 源码采用 [MIT License](LICENSE) 开源。
- 随附/调用的第三方组件（Mihomo `GPL-3.0`、yaml-cpp `MIT`、Wintun）许可详见 [dist/THIRD_PARTY.md](dist/THIRD_PARTY.md) 与 `dist/licenses/`。
