# FolderProxy · Android 0.2.0 预览版

Android 10+，ARM64，免 Root。原生 Java / XML，系统 VpnService，JNI 内嵌 Mihomo v1.19.34。没有 WebView、本地控制面板或外部应用框架。Windows 客户端和安卓端各自构建。

**从 0.1.0 升级**：直接覆盖安装同签名预览包，不要先卸载。安装时系统会结束旧 VPN，安装完成后重新连接。原订阅和策略继续使用；旧版未保存服务器的流量响应头，请在「订阅」点来源右侧的刷新图标。

## 只让指定应用走代理

1. 在「首页 → 默认出口」选「直连」，在「策略」仅为需要代理的应用选节点。规则按从上往下的顺序匹配；已有的域名、IP、端口规则仍可能让其他应用走代理。
2. 打开「日志 → 记录连接」，切换到要排查的应用并发起**新连接**。回到「日志」点「代理」，点记录看应用、目标、时间、TCP / UDP、命中条件、实际选择的节点。也能按应用名、包名、目标、规则、节点搜索，或筛选直连、拦截和拨号失败。相同的连续失败在间隔不超过 3 秒时合并计数，失败不代表流量已成功通过该出口。
3. 确认某应用不应走代理后，点记录中的「将应用设为直连」并确认。它会把该应用的直连规则放到第一位，**优先于已有的拦截和代理规则**。首页点「应用更改」确认切换，或下次重新连接生效。应用更改保持 VPN 网卡，重置原有网络连接，通话或下载可能短暂中断。仅改用量不需应用。
4. 排查结束后关闭「记录连接」，即停止采集并清空记录；「清空」只清除现有记录，保留记录开关。日志默认关闭，开关会记住。开启时仅在 VPN 进程内存保留最近 240 条分流决策，不保存请求正文、完整 URL、原始错误或订阅凭据。关闭应用界面仍能记录；VPN 进程被回收后历史消失。没有把日志上传或写成文件的功能。

## 订阅用量

- 每个订阅独立展示剩余、已用、总量、余量条和到期时间，点用量区看上传、下载及更新时间。只有一个订阅或默认出口使用某订阅时，首页也显示该来源的可用摘要。数值是服务商快照，不用本机网速或所有 VPN 流量反推。
- 点右侧刷新图标**只刷新用量**，不替换节点，不修改路由，不在后台定时下载。点来源标题 →「更新节点和用量」才会同时更新节点。更新会移除被引用节点时保留原配置。
- 优先读取 `Subscription-Userinfo`，其次识别文件头注释与「剩余流量」「套餐到期」等信息节点。已用 = 上传 + 下载，剩余 = 总量 − 已用（最低 0）；缺失值不推算成 0。未提供时标明未知，刷新失败或只返回不完整计数时保留上次有效余额和时间。本地文件没有在线刷新按钮。

## 后台常驻 · 一加 / ColorOS

连接后 VPN 由独立的 `:vpn` 前台服务承载。划掉最近任务只关闭界面，不会主动停止 VPN；从桌面或通知重新打开会读取正在运行的服务。若系统仍会清理，在「设置 → 后台常驻」操作：

1. 点「应用信息」，在「耗电管理」允许后台活动。一加可以在系统设置搜索「应用耗电管理」及「自启动」，仅对 FolderProxy 放行；不同版本文案可能是「允许完全后台行为」。建议允许通知，便于查看服务状态。
2. 点「VPN 设置」，打开 FolderProxy 旁的齿轮，按需开启「始终开启 VPN」。这时由系统管理开关，修改策略可用首页「应用更改」，无需先关闭始终开启。只需要常驻时**不用**开启「阻止未使用 VPN 的连接」；那是额外的断网保护。
3. 若厂商的一键清理仍会中断连接，可以在最近任务菜单锁定应用卡片。强行停止、撤销授权、系统清理整个应用或启用其他 VPN 与普通划掉界面不同，不能保证不断线。

参考：[Android VPN 服务与始终开启](https://developer.android.com/develop/connectivity/vpn) · [一加后台活动设置示例](https://consumer.huawei.com/cn/support/content/zh-cn15848666/) · [系统停止前台服务](https://developer.android.com/develop/background-work/services/fgs/handle-user-stopping)。

## 首次使用

1. 安装预览 APK，打开「订阅」，填写 HTTPS 链接，或通过系统文件选择器导入 YAML / JSON。仅接受含内联 `proxies` 的文件，单个来源上限 4 MiB / 4096 个节点。订阅需直接返回 200，不跟随重定向。仅导入你信任的来源。
2. 在「首页 → 默认出口」选择节点，或将其留作「直连」，再在「策略 → ＋」单独指定某些应用的出口。也可使用域名后缀、域名关键词、IPv4 / CIDR、目标端口。点已有规则可更换出口、上下移动或删除。越靠前优先级越高。
3. 点击首页开关，确认系统 VPN 授权。「已连接」表示本地 VPN 与分流内核已启动，不代表远端节点可用。首次启动若没有任何规则、默认出口又是直连，会先提示。
4. 点来源标题可改名、手动更新、选默认节点或删除。来源名称仅用于显示；规则使用来源 ID 与节点原名，避免跨订阅重名。连接中更改配置后，首页点「应用更改」或重新连接生效。
5. 如需断开时阻断联网，在系统 VPN 设置中手动开启「始终开启 VPN」和「阻止未使用 VPN 的连接」。恢复普通联网时先关这两项再断开。一个用户空间同时只能有一个 VPN。

## 范围与边界

- 支持 ss、ssr、trojan、vmess、vless、hysteria、hysteria2、tuic、socks5、http、anytls 的常见内联节点。暂不支持 Base64 分享链接、代理链、外部证书文件、自定义规则集、定时更新或配置同步。导入只检查结构，选中节点的详细参数在启动前由内核检查。
- 配置、用量与节点快照通过 Android Keystore + AES-GCM 写入应用私有目录，不导出订阅链接。网速取自 Mihomo 会话，仅在首页可见时读取。日志面板只在可见时读取有变化的快照。
- 仅接管 IPv4，未配置的 IPv6 由 VpnService 阻断。DNS 使用 Fake-IP，独立直连 DoH（223.5.5.5、1.1.1.1），不跟随所选代理。自带加密 DNS 的应用可能无法命中域名规则。
- 应用列表只列出可启动的应用。系统无法归属连接、共享 UID 或包不可见时，应用条件可能不命中，将继续匹配后续规则。需要从严时把默认出口设为「拦截」。节点不支持 UDP 时相同条件紧随拦截规则；不自动回退直连。系统锁定不等于 Windows WFP，不能保证任何手机上都绝对无泄漏。

## Windows 构建

使用 JDK 17、Gradle 9.3.1、Android Gradle Plugin 9.1.0、SDK 36 / Build Tools 36.0.0、NDK 28.2.13676358、Go 1.25.5。设置 ANDROID_HOME、JAVA_HOME，确保 go 与 gradle 在 PATH 中。在本目录用 PowerShell 执行：

```powershell
./build.ps1
# build/outputs/apk/preview/FolderProxy-preview.apk
./build.ps1 -Abi x86_64   # 仅供模拟器，覆盖上面的构建产物
./build.ps1 -Variant Release   # 未签名，正式分发前需自行签名
```

Preview 使用本机调试证书签名并启用 R8 和资源裁剪，包名 dev.folderproxy.app.preview。构建脚本先编译单一 ABI 的本地库，不能用未构建内核的空壳 APK 替代。

主机测试在新的 PowerShell 窗口中执行：

```powershell
# 在 android 目录下执行
$out = New-Item -ItemType Directory -Force -Path ../.codex/tmp/usage-tests
javac -encoding UTF-8 -d $out.FullName src/main/java/dev/folderproxy/app/Usage.java src/test/java/dev/folderproxy/app/UsageTest.java
java -cp $out.FullName dev.folderproxy.app.UsageTest
gradle lintPreview
cd core
go test -tags 'cmfa,with_gvisor' -ldflags '-checklinkname=0' -v .
```

测试覆盖订阅额度、缺失和超额计数、内联节点提取、排序、同名来源、无效输入、UDP 回退拦截、日志脱敏与容量，以及真实本地 TCP 回环中的开关日志、代理/直连/拦截与切换策略。主机回环替代 Android UID 查询和 TUN，不代替真机验收。上线前请验证各机型上的授权、进程归属、划掉任务、断开重连、网络切换和锁定模式。

内核源码及许可：[MetaCubeX/mihomo v1.19.34](https://github.com/MetaCubeX/mihomo/tree/v1.19.34) · [GPLv3](https://github.com/MetaCubeX/mihomo/blob/v1.19.34/LICENSE)。具体依赖版本及替换见 core/go.mod、core/go.sum。
