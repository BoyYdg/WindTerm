# WindTerm OSC 3008 显示修复工具

## 原因与修复方式

WindTerm 主程序和终端仿真器并未包含在上游的部分开源仓库中，但安装目录中的
`terminal/terms/*.term` 以声明式正则描述终端输入序列。现有 OSC 分支没有
`3008`，导致 systemd 258+ 发送的 OSC Context 序列正文被当作普通文本显示。

本工具在**每个已有 OSC 解析段的 .term 文件**中加入以下无动作规则：

```text
| (?:3008;.*?) # OSC3008 systemd context, Ignored
```

该规则与后面的 `ST`（`ESC \`）或 `BEL` 终止符共同匹配完整序列；没有命名动作，
因此 WindTerm 会忽略它。只处理 OSC 3008，不改变 OSC 0/2/7/8/133 等已有功能。

工具不会复制或再分发专有的 .term 文件，也不会修改 WindTerm.exe 或 SSH 数据。

## 使用

直接运行：

```bat
WindTermOsc3008Fix.exe
```

自动查找本机 WindTerm 2.7.0，备份并修补配置。若 Windows 提示安装目录拒绝访问，
请用管理员身份运行。也可以指定安装目录：

```bat
WindTermOsc3008Fix.exe --dir "D:\Program Files (x86)\WindTerm_2.7.0"
WindTermOsc3008Fix.exe --check --dir "D:\Program Files (x86)\WindTerm_2.7.0"
WindTermOsc3008Fix.exe --restore --dir "D:\Program Files (x86)\WindTerm_2.7.0"
```

修补或恢复后，**完全退出并重新启动 WindTerm，再新建会话**。

- 默认：应用修复；重复执行不会重复插入规则。
- `--check`：只检查；有待修复文件时退出码为 2。
- `--restore`：从 `.osc3008-backup` 备份恢复原文件。
- `--self-test`：在临时目录测试插入、幂等、备份及恢复，不接触安装目录。
- 输出使用 `/MT` 静态链接，单个 exe 不依赖 MSVC 运行库 DLL。

## 构建

在安装了 MSVC x64 工具的 Windows 上运行：

```bat
build.bat
```

从本目录运行时，产物位于 `../../dist/WindTermOsc3008Fix.exe`（仓库根目录的 `dist`）。

## 范围

这是通过 WindTerm 自带的声明式终端定义完成的本地显示修复，不是对未公开的终端
仿真器 C++ 源码的重构，也不是一个伪造的 WindTerm 主程序。上游若以后原生支持
OSC 3008，可用 `--restore` 恢复备份后再升级。
