# audio-relay

Use your Mac as a speaker for your Windows PC. Your Mac uploads and starts a temporary capture program on Windows over SSH, then plays the stream through its default audio device.

```text
Windows default playback device → WASAPI loopback capture → SSH → Core Audio → Mac speakers or headphones
```

## Daily use

Run `audio-relay <ssh-host>` on your Mac. The argument can be an SSH alias, a hostname, or `username@address`. For a Windows PC with the SSH alias `desktop`, run the following command.

```sh
audio-relay desktop
```

In the startup log, `Capture` identifies the Windows device being recorded, and `Playback` identifies the Mac output device. Press `Ctrl-C` to stop capture and remove the files for that run from the Windows temporary directory. Forcibly ending the Windows session may interrupt cleanup. A later connection removes leftover capture files older than 15 minutes.

## First-time setup

### 1. Configure SSH access from Mac to Windows

Windows must be running OpenSSH Server. To use the `desktop` alias from the example, add the following entry to `~/.ssh/config` on your Mac and replace the example hostname and username with your own.

```sshconfig
Host desktop
    HostName desktop.example
    User windows-user
```

Run `ssh desktop hostname` to verify the host's identity. Set up SSH key authentication or ssh-agent, then run the command below. If it prints the Windows hostname without prompting for input, the player can connect.

```sh
ssh -o BatchMode=yes desktop hostname
```

### 2. Build the bundled capture program

On a Windows machine with Visual Studio C++ Build Tools, including the x64 toolchain and Windows SDK, open PowerShell in the source directory and run the following command.

```powershell
.\build.cmd
```

Copy the generated `capture.exe` to the source directory on your Mac, alongside `Makefile`. The Mac build embeds it in `audio-relay`. The target Windows PC needs PowerShell and the OpenSSH SFTP subsystem enabled.

### 3. Build and install the player on your Mac

On a Mac with Xcode Command Line Tools installed, open a terminal in the source directory and run the following commands.

```sh
make
mkdir -p ~/.local/bin
install -m 755 audio-relay ~/.local/bin/audio-relay
~/.local/bin/audio-relay --help
```

If your shell cannot find `audio-relay`, run it by its full path or add `export PATH="$HOME/.local/bin:$PATH"` to `~/.zshrc` and reopen your terminal.

## Troubleshooting audio

| Symptom | What to check |
| --- | --- |
| The SSH connection fails | Run `ssh -o BatchMode=yes desktop hostname` on your Mac and check the SSH alias, network connection, and SSH key. |
| SSH connects, but the capture program fails to start | Check the Windows default playback device and verify that the SSH user can run programs from their temporary directory. |
| The relay connects, but one app is silent | Compare the app's output device in the Windows Volume Mixer with the `Capture` device in the startup log. If the app uses a different device, switch it back to the default output. |
| There is no sound on the Mac | Check the volume and mute settings for the `Playback` device. Play audio you know is audible, then press `Ctrl-C`. A `peak` value greater than 0 on the last line means the Mac playback callback received non-silent samples. |

Both programs are written in C. The audio stream uses 48 kHz, 16-bit stereo PCM and carries about 1.54 Mbit/s of audio data during playback of non-silent audio. The stream uses the existing SSH connection. The audio library is compiled with the project, and its license is at the end of [miniaudio.h](vendor/miniaudio.h).
