# make host     PC test program (needs OpenSSL): build/steamyamiga-cli
# make test     unit tests for the core (protobuf, inflate) on the PC
# make nettest  downloads Steam's default profile picture and decodes it (needs the network)
# make amiga    the A1200 program (needs m68k-amigaos-gcc and the AmiSSL SDK): build/SteamyAmiga

CORE = src/pb.c src/util.c src/json.c src/net.c src/steam.c src/avatar.c src/store.c third_party/qrcodegen/qrcodegen.c
CFLAGS_COMMON = -std=gnu99 -Wall -Wextra -Wno-unused-parameter

HOSTCC ?= gcc
AMIGACC ?= m68k-amigaos-gcc
AMISSL_SDK ?= ../ClaudeWorkspace/amiga/AmiSSL-SDK/AmiSSL
# A1200: 68EC020, no FPU
AMIGAFLAGS = -m68020 -msoft-float -Os -noixemul -fomit-frame-pointer

all: host

build:
	mkdir -p build

host: build
	$(HOSTCC) $(CFLAGS_COMMON) -O2 -g -o build/steamyamiga-cli $(CORE) host/plat_posix.c host/cli.c -lssl -lcrypto -lm

test: build
	$(HOSTCC) $(CFLAGS_COMMON) -O1 -g -fsanitize=address,undefined -o build/core_test src/pb.c src/util.c src/json.c tests/core_test.c tests/plat_stub.c
	$(HOSTCC) $(CFLAGS_COMMON) -O1 -g -fsanitize=address,undefined -o build/hostile_test $(CORE) tests/hostile_test.c tests/plat_fake.c -lm
	python3 tests/run_core_test.py build/core_test build/hostile_test

nettest: build
	$(HOSTCC) $(CFLAGS_COMMON) -O1 -g -fsanitize=address,undefined -o build/avatar_test src/pb.c src/avatar.c host/plat_posix.c tests/avatar_test.c -lssl -lcrypto -lm
	build/avatar_test

amiga: build
	$(AMIGACC) $(CFLAGS_COMMON) $(AMIGAFLAGS) -I$(AMISSL_SDK)/Developer/include -o build/SteamyAmiga \
		$(CORE) amiga/plat_amiga.c amiga/pics.c amiga/gui.c amiga/views.c amiga/store_ui.c -lm
	$(AMIGACC) $(AMIGAFLAGS) -o build/assign amiga/tools/assign.c

# Runs it on an emulated A1200 (FS-UAE): KICKSTART=... WORK=... [AMISSL_OS3=...] make emu
# VIEWS_DEMO=1: test build that opens the profile and games windows with made-up data, no sign-in
# (2: also sorted by name and searched; 3: the real store's front page and a game's page instead)
# CRASH_TRAP=1: on a crash, write the exception and program counter to SYS:crash.txt
ifdef VIEWS_DEMO
AMIGAFLAGS += -DVIEWS_DEMO=$(VIEWS_DEMO)
endif
ifdef CRASH_TRAP
AMIGAFLAGS += -DCRASH_TRAP
endif

emu: amiga
	bash amiga/tools/run_fsuae.sh

clean:
	rm -rf build

.PHONY: all host test nettest amiga emu clean
