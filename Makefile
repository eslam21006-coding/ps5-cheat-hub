# make            -> build/cheathub.elf   (needs PS5_PAYLOAD_SDK)
# make host       -> build/cheathub-host  (Linux, used by the tests)
# make test       -> unit and end-to-end tests
VERSION := 1.0.5
OUT     := build
SRC     := src/util.c src/cheatfile.c src/db.c src/games.c src/update.c src/engine.c src/http.c src/api.c src/main.c
TP      := third_party/cJSON.c third_party/miniz.c third_party/aes.c
HDR     := src/common.h $(wildcard third_party/*.h)
EMBED   := web/index.html assets/icon0.png assets/param.json
DEFS    := -DCH_VERSION='"$(VERSION)"' -DAES256=1 -DCBC=1 -DECB=0 -DCTR=0 -DMINIZ_NO_TIME
WARN    := -std=gnu11 -Wall -Wextra -Wshadow -Wformat=2 -Wno-format-nonliteral -Werror=implicit-function-declaration

HOSTCC  ?= cc
SAN     ?= -fsanitize=address,undefined -fno-omit-frame-pointer
PCC     := $(PS5_PAYLOAD_SDK)/bin/prospero-clang
PLIBS   := -lkernel_sys -lSceSystemService -lSceUserService -lSceAppInstUtil -lSceHttp -lSceSsl -lSceNet -lpthread

all: $(OUT)/cheathub.elf

$(OUT)/cheathub.elf: $(SRC) src/plat_ps5.c $(TP) $(HDR) $(EMBED) Makefile
	@mkdir -p $(OUT)
	@test -n "$(PS5_PAYLOAD_SDK)" || { echo "PS5_PAYLOAD_SDK is not set"; exit 1; }
	$(PCC) $(WARN) $(DEFS) -O2 -fPIE -ffunction-sections -fdata-sections -Wl,--gc-sections -o $@ $(SRC) src/plat_ps5.c -w $(TP) $(PLIBS)

host: $(OUT)/cheathub-host $(OUT)/fakegame $(OUT)/unit

$(OUT)/cheathub-host: $(SRC) src/plat_host.c $(TP) $(HDR) $(EMBED) Makefile
	@mkdir -p $(OUT)
	$(HOSTCC) $(WARN) $(DEFS) -D_GNU_SOURCE -g -O1 $(SAN) -o $@ $(SRC) src/plat_host.c $(TP) -lpthread -lm

$(OUT)/fakegame: tests/fakegame.c
	@mkdir -p $(OUT)
	$(HOSTCC) -Wall -O1 -o $@ $<

$(OUT)/unit: tests/unit.c src/util.c src/cheatfile.c $(TP) $(HDR)
	@mkdir -p $(OUT)
	$(HOSTCC) $(WARN) $(DEFS) -D_GNU_SOURCE -g -O1 $(SAN) -o $@ tests/unit.c src/util.c src/cheatfile.c $(TP) -lpthread -lm

test: host
	$(OUT)/unit $(CORPUS)
	python3 -I tests/e2e.py $(OUT)

clean:
	rm -rf $(OUT)

.PHONY: all host test clean
