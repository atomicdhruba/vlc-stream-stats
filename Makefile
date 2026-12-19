# Cross-compile VLC 3.0.23 Win64 native sub-source plugin from Linux/WSL

CC      := x86_64-w64-mingw32-gcc
OBJDUMP := x86_64-w64-mingw32-objdump
SDK     ?= /tmp/vlc-sdk/vlc-3.0.23/sdk

TARGET  := libstream_stats_plugin.dll
SRC     := stream_stats.c

CFLAGS  := -O2 -Wall -Wextra -std=gnu11 \
           -I$(SDK)/include -I$(SDK)/include/vlc/plugins \
           -D__PLUGIN__ -D_FILE_OFFSET_BITS=64 -D_REENTRANT -D_THREAD_SAFE \
           -D__USE_MINGW_ANSI_STDIO=1 \
           -DMODULE_STRING=\"stream_stats\"

LDFLAGS := -shared -s -static-libgcc \
           -L$(SDK)/lib -lvlccore -lws2_32 -lm

.PHONY: all clean check

all: $(TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

check: $(TARGET)
	$(OBJDUMP) -p $(TARGET) | grep -E "DLL Name:|vlc_entry"

clean:
	rm -f $(TARGET)
