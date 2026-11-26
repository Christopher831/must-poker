# MUST Poker —— 澳门科技大学《网络程序设计》小组项目
#
#   make                编译五个程序到 bin/
#   make test           编译并运行白盒测试
#   make SAN=address    带 AddressSanitizer + UBSan 编译到 bin-address/
#   make SAN=thread     带 ThreadSanitizer 编译到 bin-thread/
#   make clean
#
# 用 gnu11 而不是 c11，是为了在 macOS / Linux / Cygwin 上都拿到默认的 POSIX 与 BSD 接口。

CC       ?= cc
CFLAGS   ?= -O1 -g
CFLAGS   += -std=gnu11 -Wall -Wextra -Wshadow -Wstrict-prototypes -Wpointer-arith
CPPFLAGS += -Isrc
LDLIBS   += -lpthread

ifeq ($(SAN),address)
  CFLAGS  += -fsanitize=address,undefined -fno-omit-frame-pointer
  LDFLAGS += -fsanitize=address,undefined
  SUFFIX  := -address
endif
ifeq ($(SAN),thread)
  CFLAGS  += -fsanitize=thread
  LDFLAGS += -fsanitize=thread
  SUFFIX  := -thread
endif

BUILD := build$(SUFFIX)
BIN   := bin$(SUFFIX)

COMMON_SRC := $(wildcard src/common/*.c)
GAME_SRC   := $(wildcard src/game/*.c)
SERVER_SRC := $(wildcard src/server/*.c)
SESSION_SRC := src/client/session.c
GATEWAY_SRC := $(wildcard src/gateway/*.c)

obj = $(patsubst %.c,$(BUILD)/%.o,$(1))

COMMON := $(call obj,$(COMMON_SRC))
GAME   := $(call obj,$(GAME_SRC))

PROGS := $(BIN)/server $(BIN)/client $(BIN)/spectator $(BIN)/bot $(BIN)/gateway
TESTS := $(BIN)/test_game $(BIN)/test_proto $(BIN)/test_web

.PHONY: all test clean
all: $(PROGS)

$(BIN)/server: $(call obj,$(SERVER_SRC)) $(COMMON) $(GAME)
$(BIN)/client: $(call obj,src/client/client.c $(SESSION_SRC)) $(COMMON) $(GAME)
$(BIN)/spectator: $(call obj,src/client/spectator.c) $(COMMON) $(GAME)
$(BIN)/bot: $(call obj,src/client/bot.c $(SESSION_SRC)) $(COMMON) $(GAME)
$(BIN)/gateway: $(call obj,$(GATEWAY_SRC) $(SESSION_SRC)) $(COMMON) $(GAME)
$(BIN)/test_web: $(call obj,tests/test_web.c src/gateway/ws.c src/gateway/http.c) $(COMMON) $(GAME)
$(BIN)/test_game: $(call obj,tests/test_game.c) $(COMMON) $(GAME)
$(BIN)/test_proto: $(call obj,tests/test_proto.c src/server/room.c) $(COMMON) $(GAME)

$(PROGS) $(TESTS):
	@mkdir -p $(dir $@)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c -o $@ $<

test: $(TESTS)
	@for t in $(TESTS); do echo "== $$t"; ./$$t || exit 1; done

clean:
	rm -rf build build-* bin bin-*

-include $(shell find build* -name '*.d' 2>/dev/null)
