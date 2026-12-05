# Claude Desktop 国内安装器

C++ 写的 Windows 安装器，管两件事：在国内把 Claude Desktop 装上，以及解决装完后 Claude Code 内核下载失败导致的 “Host Claude Code binary not available”。

## 用法

运行 `dist\ClaudeDesktopInstaller.exe`，UAC 点“是”。默认会：

- 从国内镜像下载最新 MSIX，校验 SHA-256 后安装；
- 解析 MSIX 里的 `app.asar`，按桌面锁定的版本预置 host 内核；
- 3P 模式（CC Switch 等）自动使用 `%LOCALAPPDATA%\Claude-3p`，并保持官方锁定版本，不强行替换成更新版；
- 可选桌面快捷方式、启动、代理。

命令行排障：

```bat
build\cli.exe --repair-agent
build\cli.exe --download-only --no-force-latest
```

## 构建

需要 TDM-GCC 4.9.2（或兼容的 MinGW-w64）。官方 Claude logo 不在仓库里，先从本机官方 MSIX 提取：

```powershell
powershell -File tools\extract-logo.ps1 -MsixPath .\Claude-win-x64.msix
build.bat
```

产物：`dist\ClaudeDesktopInstaller.exe`。

## 已知问题

- Cowork 的 VM 根盘约 1.35GB，仍要从 `downloads.claude.ai` 下载；国内没稳定镜像，Code/Chat 不受影响。
- 安装 Claude Desktop 需要管理员权限（MSIX 里有打包服务）。
- 3P 模式下不要强制套用 npm 最新内核；桌面 SDK 只认自己锁定的版本。
- Cowork 的 VM 根盘、3P 网关和 Hyper-V 都会影响能否启动，和安装器是两回事。

## 说明

不是 Anthropic 官方项目。仓库不含 Claude 二进制或官方 logo；构建时从你自己机器上的官方 MSIX 提取图标。Claude 及相关商标归 Anthropic。

## License

MIT，见 [LICENSE](LICENSE)。`src/vendor` 下的 miniz / picojson 使用各自许可证。
