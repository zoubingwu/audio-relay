audio-relay: play.c audio.c audio.h vendor/miniaudio.h
	$(CC) -std=c11 -O2 -Wall -Wextra -D_DARWIN_C_SOURCE play.c audio.c -framework CoreAudio -framework AudioToolbox -framework CoreFoundation -o $@
