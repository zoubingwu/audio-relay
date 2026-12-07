audio-relay: play.c audio.c audio.h vendor/miniaudio.h capture.exe remote-command.h
	$(CC) -std=c11 -O2 -Wall -Wextra -D_DARWIN_C_SOURCE play.c audio.c -framework CoreAudio -framework AudioToolbox -framework CoreFoundation -Wl,-sectcreate,__DATA,__capture,capture.exe -o $@

remote-command.h: remote.ps1
	printf '"%s"\n' "$$(iconv -f UTF-8 -t UTF-16LE remote.ps1 | base64 | tr -d '\n')" > $@
