# ClipDock 剪贴坞

面向 Windows 7 SP1 x64 的便携剪贴板工具。作者：Don。

单个 EXE，无需安装。默认在内存中记录剪贴板历史，支持将图片条目拖出为 PNG，也可选择把历史保存在本机磁盘。详见 [使用说明](README.txt)。

## 下载

从 GitHub Actions 的成功构建下载 `ClipDock-win7-x64` 产物，解压其中的 `ClipDock-<版本>-win7-x64.zip` 后运行 `ClipDock.exe`。产物含 EXE、便携 ZIP 及其 SHA-256 校验表。Actions 产物保留 14 天，下载可能要求登录 GitHub；它不是正式 Release。

## 从源码构建

使用 Linux x86-64、Bash、GNU Make、curl、tar/xz、zip 和 unzip：

```sh
scripts/fetch-toolchain.sh
make -j2
scripts/check-pe.sh
scripts/package.sh
```

编译器固定为 llvm-mingw 20261202 的 MSVCRT 版，下载时校验 SHA-256。目标是 x86-64 Windows，编译使用 `_WIN32_WINNT=0x0601` 和 `-static`，目标 EXE 不需要另装 C++ 运行库。也可用 `make MW=/path/to/llvm-mingw` 指定同版本编译器。

`v<版本>` 标签触发相同构建并校验版本号，生成可用于 Release 的 ZIP，不会自动发布。CI 的 PE 和依赖检查不等于真实 Win7 测试。
