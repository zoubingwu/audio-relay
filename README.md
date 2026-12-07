# audio-relay

把 Mac 当作 Windows 电脑 的扬声器。只需在 Mac 上运行一个命令，程序就会通过 SSH 启动指定主机上的采集进程，并通过 Mac 的默认音频设备播放。

```text
Windows 默认播放设备 → WASAPI 回环采集 → SSH → Core Audio → Mac 扬声器或耳机
```

## 日常使用

在 Mac 上运行 `audio-relay <ssh-host>`，参数可以是 SSH 别名、主机名或 `用户名@地址`。例如，连接 SSH 别名为 `desktop` 的 Windows 电脑：

```sh
audio-relay desktop
```

启动日志里的 `Capture` 是 Windows 采集的设备，`Playback` 是 Mac 播放的设备。按 `Ctrl-C` 即可停止播放，同时结束远端采集。断线后重新运行同一个命令即可。

如果希望关闭终端后继续播放，可以用 tmux：

| 操作 | Mac 终端命令 |
| --- | --- |
| 后台启动 | `tmux new-session -d -s audio-relay 'exec audio-relay desktop'` |
| 查看设备和连接状态 | `tmux capture-pane -pt audio-relay` |
| 停止后台转发 | `tmux send-keys -t audio-relay C-c` |

## 首次安装

### 1. 配置 Mac 到 Windows 的 SSH 连接

Windows 需要运行 OpenSSH Server。要使用示例中的 SSH 别名 `desktop`，在 `~/.ssh/config` 中加入以下内容，将示例主机名和用户名换成实际值：

```sshconfig
Host desktop
    HostName desktop.example
    User windows-user
```

先用 `ssh desktop hostname` 确认主机身份。配置好 SSH 密钥或 ssh-agent 后，再运行下面的命令。能直接打印 Windows 主机名，就说明播放器也能连接。

```sh
ssh -o BatchMode=yes desktop hostname
```

### 2. 在 Windows 上编译并安装采集端

在安装了 Visual Studio C++ Build Tools（含 x64 工具链和 Windows SDK）的 Windows 机器上，用 PowerShell 进入源码目录并运行：

```powershell
.\build.cmd
```

如果在目标电脑上用 SSH 登录账户编译，接着执行：

```powershell
$dest = Join-Path $env:USERPROFILE 'audio-relay'
New-Item -ItemType Directory -Force $dest | Out-Null
Copy-Item .\capture.exe $dest
```

如果在另一台 Windows 机器上编译，把生成的 `capture.exe` 复制到 Windows 的 `%USERPROFILE%\audio-relay\capture.exe`。这里的用户目录属于 SSH 登录账户。Mac 每次连接时会自动启动它。

### 3. 在 Mac 上编译并安装播放端

在装有 Xcode Command Line Tools 的 Mac 上，进入源码目录并运行：

```sh
make
mkdir -p ~/.local/bin
install -m 755 audio-relay ~/.local/bin/audio-relay
~/.local/bin/audio-relay --help
```

如果终端找不到 `audio-relay`，可用完整路径运行，或把 `export PATH="$HOME/.local/bin:$PATH"` 加入 `~/.zshrc` 并重新打开终端。

## 排查声音问题

| 现象 | 检查方法 |
| --- | --- |
| SSH 连接失败 | 在 Mac 上运行 `ssh -o BatchMode=yes desktop hostname`，检查别名、网络和密钥。 |
| SSH 正常，但采集端启动失败 | 确认 `capture.exe` 位于 SSH 用户目录的 `audio-relay` 下，并检查 Windows 是否有可用的默认播放设备。 |
| 已连接，但某个应用没有声音 | 对照启动日志里的 `Capture`，检查 Windows 音量混合器中该应用的输出设备。指定到其他设备的应用需要切回默认输出。 |
| Mac 上听不到声音 | 检查 `Playback` 对应设备的音量和静音状态。播放一段已知有声的音频后按 `Ctrl-C`，末行的 `peak` 大于 0 表示 Mac 播放回调收到过非静音样本。 |

两端均用 C 编写。音频格式为 48 kHz、16 位、双声道 PCM，有声时的音频数据约为 1.54 Mbit/s。传输复用 SSH 连接。音频库随源码一起编译，许可证位于 [miniaudio.h](vendor/miniaudio.h) 末尾。
